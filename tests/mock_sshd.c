#include "mock_sshd.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libssh/libssh.h>
#include <libssh/server.h>

/* The message-based server API is deprecated in favour of callbacks, but it
   is the simplest way to write a throwaway test server. */
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "mock_sftp.inc"

struct listen_forward {
    SOCKET fd;
    unsigned short port;
};

struct relay_conn {
    SOCKET fd;
    ssh_channel channel;
    unsigned short port;
    int opening;
    int channel_eof_sent;
    int socket_eof_sent;
    int socket_shutdown;
    int channel_eof_seen;
    char to_channel[16384];
    size_t to_channel_off, to_channel_len;
    char to_socket[16384];
    size_t to_socket_off, to_socket_len;
};

struct pf_mock_sshd {
    SOCKET listen_fd;
    HANDLE thread;
    ssh_bind bind;
    char user[64];
    char password[128];
    char hostkey_line[512];
    unsigned short port;
    volatile LONG stopping;
    volatile LONG connections;
    volatile LONG in_client;
    volatile LONG drop_client;
    volatile LONG shell_pty_seen;
    volatile LONG shell_cols;
    volatile LONG shell_rows;
    volatile LONG sftp_pause_read;
    volatile LONG sftp_read_paused;
    pf_mock_sftp_modes sftp_modes;
    struct listen_forward forwards[8];
    unsigned forward_count;
    struct relay_conn relays[16];
    unsigned relay_count;
};

static INIT_ONCE g_mock_init_once = INIT_ONCE_STATIC_INIT;
static int g_mock_init_rc = -1;

static BOOL CALLBACK mock_init(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    g_mock_init_rc = ssh_init();
    return TRUE;
}

static void relay_close(struct relay_conn *r)
{
    if (r->channel != NULL) {
        ssh_channel_send_eof(r->channel);
        ssh_channel_close(r->channel);
        ssh_channel_free(r->channel);
    }
    if (r->fd != INVALID_SOCKET)
        closesocket(r->fd);
    memset(r, 0, sizeof(*r));
    r->fd = INVALID_SOCKET;
}

static void forward_close(pf_mock_sshd *s, unsigned index)
{
    /* Keep the slot: index-based reuse above depends on a stable array. */
    if (s->forwards[index].fd != INVALID_SOCKET)
        closesocket(s->forwards[index].fd);
    s->forwards[index].fd = INVALID_SOCKET;
    s->forwards[index].port = 0;
    while (s->forward_count != 0 &&
           s->forwards[s->forward_count - 1].fd == INVALID_SOCKET)
        s->forward_count--;
}

static unsigned short forward_add(pf_mock_sshd *s, const char *address,
                                  unsigned short port)
{
    struct sockaddr_in addr;
    int len = sizeof(addr);
    u_long nonblocking = 1;
    SOCKET fd;

    (void)address;
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET)
        return 0;
    {
        BOOL on = TRUE;
        /* A real sshd sets reuseaddr; without it a rebind after the old
           listener's connections entered TIME_WAIT fails on Windows. */
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    /* The mock deliberately listens on loopback only, even for 0.0.0.0. */
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(fd, 4) != 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
        closesocket(fd);
        return 0;
    }
    ioctlsocket(fd, FIONBIO, &nonblocking);
    /* Reuse cancelled slots so repeated bind/cancel cycles cannot grow the
       table past its fixed capacity. */
    {
        unsigned slot = 8;
        for (unsigned i = 0; i < s->forward_count; i++) {
            if (s->forwards[i].fd == INVALID_SOCKET) {
                slot = i;
                break;
            }
        }
        if (slot == 8) {
            if (s->forward_count >= 8) {
                closesocket(fd);
                return 0;
            }
            slot = s->forward_count++;
        }
        s->forwards[slot].fd = fd;
        s->forwards[slot].port = ntohs(addr.sin_port);
        return ntohs(addr.sin_port);
    }
}

static void forward_cancel(pf_mock_sshd *s, unsigned short port)
{
    for (unsigned i = 0; i < s->forward_count; i++) {
        if (s->forwards[i].port == port) {
            forward_close(s, i);
            return;
        }
    }
}

static void relay_add_socket(pf_mock_sshd *s, SOCKET fd, unsigned short port)
{
    struct relay_conn *r;
    u_long nonblocking = 1;

    if (s->relay_count >= 16) {
        closesocket(fd);
        return;
    }
    ioctlsocket(fd, FIONBIO, &nonblocking);
    r = &s->relays[s->relay_count++];
    memset(r, 0, sizeof(*r));
    r->fd = fd;
    r->port = port;
}

/* direct-tcpip: connect to the requested target and relay it like a
   forwarded connection. Loopback-only, like every other mock listener. */
static void direct_open(pf_mock_sshd *s, ssh_message msg)
{
    const char *host = ssh_message_channel_request_open_destination(msg);
    int port = ssh_message_channel_request_open_destination_port(msg);
    struct sockaddr_in addr;
    struct relay_conn *r;
    ssh_channel ch;
    SOCKET fd;

    if (host == NULL || port <= 0 || port > 65535 || s->relay_count >= 16 ||
        (strcmp(host, "127.0.0.1") != 0 && strcmp(host, "localhost") != 0)) {
        ssh_message_reply_default(msg);
        return;
    }
    fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET) {
        ssh_message_reply_default(msg);
        return;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((unsigned short)port);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        closesocket(fd);
        ssh_message_reply_default(msg);
        return;
    }
    ch = ssh_message_channel_request_open_reply_accept(msg);
    if (ch == NULL) {
        closesocket(fd);
        return;
    }
    relay_add_socket(s, fd, (unsigned short)port);
    r = &s->relays[s->relay_count - 1];
    r->channel = ch;
    r->opening = 0;
}

static void pump_relays(pf_mock_sshd *s, ssh_session session)
{
    unsigned i = 0;

    while (i < s->relay_count) {
        struct relay_conn *r = &s->relays[i];
        int drop = 0;

        if (r->channel == NULL) {
            r->channel = ssh_channel_new(session);
            if (r->channel == NULL)
                goto next_i;
            r->opening = 1;
        }
        if (r->opening) {
            int rc = ssh_channel_open_reverse_forward(r->channel, "127.0.0.1",
                                                      r->port, "127.0.0.1", 0);
            if (rc == SSH_ERROR) {
                drop = 1;
                goto next_i;
            }
            if (rc == SSH_AGAIN)
                goto next_i;
            r->opening = 0;
        }
        /* Socket -> channel. */
        while (!drop && r->to_channel_off < r->to_channel_len) {
            int n = ssh_channel_write(r->channel, r->to_channel + r->to_channel_off,
                                      (uint32_t)(r->to_channel_len - r->to_channel_off));
            if (n == SSH_ERROR) {
                drop = 1;
            } else if (n > 0) {
                r->to_channel_off += (size_t)n;
            } else {
                break;
            }
        }
        if (!drop && r->to_channel_off == r->to_channel_len)
            r->to_channel_off = r->to_channel_len = 0;
        if (!drop && !r->socket_eof_sent && r->to_channel_len == 0) {
            int n = recv(r->fd, r->to_channel, (int)sizeof(r->to_channel), 0);
            if (n == 0) {
                r->socket_eof_sent = 1;
            } else if (n < 0) {
                if (WSAGetLastError() != WSAEWOULDBLOCK)
                    drop = 1;
            } else {
                r->to_channel_len = (size_t)n;
            }
        }
        if (!drop && r->socket_eof_sent && !r->channel_eof_sent) {
            int rc = ssh_channel_send_eof(r->channel);
            if (rc == SSH_OK)
                r->channel_eof_sent = 1;
            else if (rc == SSH_ERROR)
                drop = 1;
        }
        /* Channel -> socket. */
        while (!drop && r->to_socket_off < r->to_socket_len) {
            int n = send(r->fd, r->to_socket + r->to_socket_off,
                         (int)(r->to_socket_len - r->to_socket_off), 0);
            if (n <= 0) {
                if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
                    break;
                drop = 1;
            } else {
                r->to_socket_off += (size_t)n;
            }
        }
        if (!drop && r->to_socket_off == r->to_socket_len)
            r->to_socket_off = r->to_socket_len = 0;
        if (!drop && !r->channel_eof_seen && r->to_socket_len == 0 &&
            ssh_channel_poll(r->channel, 0) > 0) {
            int n = ssh_channel_read_nonblocking(r->channel, r->to_socket,
                                                 (uint32_t)sizeof(r->to_socket), 0);
            if (n == SSH_ERROR)
                drop = 1;
            else if (n > 0)
                r->to_socket_len = (size_t)n;
        }
        if (!drop && ssh_channel_is_eof(r->channel)) {
            r->channel_eof_seen = 1;
            if (!r->socket_shutdown && r->to_socket_len == 0) {
                shutdown(r->fd, SD_SEND);
                r->socket_shutdown = 1;
            }
        }
        if (!drop && r->socket_shutdown && r->socket_eof_sent &&
            r->to_socket_len == 0 && r->to_channel_len == 0 &&
            r->channel_eof_seen)
            drop = 1;
next_i:
        if (drop) {
            relay_close(r);
            s->relays[i] = s->relays[s->relay_count - 1];
            s->relay_count--;
        } else {
            i++;
        }
    }
}

static void handle_client(pf_mock_sshd *s, socket_t fd)
{
    ssh_session session = ssh_new();
    int authed = 0;
    int kex_done = 0;
    DWORD deadline;
    ssh_channel channels[32] = {0};
    char shell_input[32][64] = {{0}};
    size_t shell_input_len[32] = {0};
    unsigned channel_count = 0;

    if (session == NULL) {
        closesocket((SOCKET)fd);
        return;
    }

    InterlockedIncrement(&s->connections);
    InterlockedExchange(&s->in_client, 1);
    InterlockedExchange(&s->drop_client, 0);
    ssh_set_blocking(session, 0);

    if (ssh_bind_accept_fd(s->bind, session, fd) != SSH_OK) {
        ssh_free(session);
        closesocket((SOCKET)fd);
        return;
    }

    deadline = GetTickCount() + 15000;

    while (s->stopping == 0 && s->drop_client == 0 &&
           (s->forward_count != 0 || s->relay_count != 0 ||
            (LONG)(GetTickCount() - deadline) < 0)) {
        ssh_message msg;

        for (unsigned i = 0; i < s->forward_count; i++) {
            for (int accepted = 0; accepted < 4; accepted++) {
                SOCKET c = accept(s->forwards[i].fd, NULL, NULL);
                if (c == INVALID_SOCKET)
                    break;
                relay_add_socket(s, c, s->forwards[i].port);
            }
        }
        pump_relays(s, session);
        for (unsigned ci = 0; ci < channel_count; ci++) {
            ssh_channel ch = channels[ci];
            if (ch == NULL || ssh_channel_is_eof(ch) ||
                ssh_channel_poll(ch, 0) <= 0)
                continue;
            char input[512];
            int n = ssh_channel_read_nonblocking(ch, input, sizeof(input), 0);
            if (n > 0) {
                size_t used = shell_input_len[ci];
                for (int bi = 0; bi < n; bi++) {
                    char byte = input[bi];
                    if (used < sizeof(shell_input[ci]))
                        shell_input[ci][used++] = byte;
                    if (byte == '\r' || byte == '\n' || byte == 0x1b) {
                        if (used == 4 && memcmp(shell_input[ci], "vim\r", 4) == 0) {
                            static const char vim_screen[] =
                                "\x1b[?1049h\x1b[2J\x1b[HMOCK-VIM-SCREEN\r\n"
                                "Press ESC to leave mock Vim";
                            ssh_channel_write(ch, vim_screen,
                                              (uint32_t)(sizeof(vim_screen) - 1));
                        } else if (used == 1 && byte == 0x1b) {
                            static const char leave[] = "\x1b[?1049lMOCK-VIM-EXIT\r\n";
                            ssh_channel_write(ch, leave,
                                              (uint32_t)(sizeof(leave) - 1));
                        } else {
                            ssh_channel_write(ch, shell_input[ci], (uint32_t)used);
                        }
                        used = 0;
                    }
                }
                shell_input_len[ci] = used;
            }
        }

        if (!kex_done) {
            int rc = ssh_handle_key_exchange(session);

            if (rc == SSH_OK) {
                kex_done = 1;
                ssh_set_auth_methods(session, SSH_AUTH_METHOD_PASSWORD);
                deadline = GetTickCount() + 30000;
            } else if (rc != SSH_AGAIN) {
                break;
            } else {
                Sleep(5);
            }
            continue;
        }

        msg = ssh_message_get(session);
        if (msg == NULL) {
            if (!ssh_is_connected(session))
                break;
            if (s->relay_count != 0)
                Sleep(0);
            else
                Sleep(2);
            continue;
        }

        if (ssh_message_type(msg) == SSH_REQUEST_AUTH) {
            int sub = ssh_message_subtype(msg);
            int user_ok = strcmp(ssh_message_auth_user(msg), s->user) == 0;

            if (user_ok && sub == SSH_AUTH_METHOD_PUBLICKEY) {
                /* Test server: accept any offered key. */
                if (ssh_message_auth_publickey_state(msg) ==
                    SSH_PUBLICKEY_STATE_NONE) {
                    ssh_message_auth_reply_pk_ok_simple(msg);
                } else {
                    ssh_message_auth_reply_success(msg, 0);
                    authed = 1;
                }
            } else if (user_ok && sub == SSH_AUTH_METHOD_PASSWORD) {
                const char *pw = ssh_message_auth_password(msg);

                if (pw != NULL && strcmp(pw, s->password) == 0) {
                    ssh_message_auth_reply_success(msg, 0);
                    authed = 1;
                } else {
                    ssh_message_auth_set_methods(msg,
                                                 SSH_AUTH_METHOD_PASSWORD);
                    ssh_message_reply_default(msg);
                }
            } else {
                ssh_message_auth_set_methods(
                    msg, SSH_AUTH_METHOD_PASSWORD | SSH_AUTH_METHOD_PUBLICKEY);
                ssh_message_reply_default(msg);
            }
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_GLOBAL) {
            int sub = ssh_message_subtype(msg);

            if (sub == SSH_GLOBAL_REQUEST_TCPIP_FORWARD) {
                const char *address = ssh_message_global_request_address(msg);
                int port = ssh_message_global_request_port(msg);
                unsigned short bound = 0;

                if (port >= 0 && port <= 65535)
                    bound = forward_add(s, address, (unsigned short)port);
                if (bound != 0)
                    ssh_message_global_request_reply_success(msg, bound);
                else
                    ssh_message_reply_default(msg);
            } else if (sub == SSH_GLOBAL_REQUEST_CANCEL_TCPIP_FORWARD) {
                unsigned short port =
                    (unsigned short)ssh_message_global_request_port(msg);
                forward_cancel(s, port);
                /* A listener without a reply is a rejection; a reply is the
                   only thing a client can wait for. */
                ssh_message_global_request_reply_success(msg, port);
            } else {
                ssh_message_reply_default(msg);
            }
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL_OPEN &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_SESSION &&
                   channel_count < 32) {
            ssh_channel ch = ssh_message_channel_request_open_reply_accept(msg);
            if (ch != NULL)
                channels[channel_count++] = ch;
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL_OPEN &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_DIRECT_TCPIP) {
            direct_open(s, msg);
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_REQUEST_PTY) {
            InterlockedExchange(&s->shell_cols,
                                ssh_message_channel_request_pty_width(msg));
            InterlockedExchange(&s->shell_rows,
                                ssh_message_channel_request_pty_height(msg));
            InterlockedExchange(&s->shell_pty_seen, 1);
            ssh_message_channel_request_reply_success(msg);
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_REQUEST_WINDOW_CHANGE) {
            ssh_message_channel_request_reply_success(msg);
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_REQUEST_SHELL) {
            ssh_message_channel_request_reply_success(msg);
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_REQUEST_SUBSYSTEM &&
                   strcmp(ssh_message_channel_request_subsystem(msg), "sftp") == 0) {
            ssh_channel ch = ssh_message_channel_request_channel(msg);
            ssh_message_channel_request_reply_success(msg);
            ssh_message_free(msg);
            mock_sftp(session, ch, &s->stopping,
                      &s->sftp_pause_read, &s->sftp_read_paused, &s->sftp_modes);
            break;
        } else if (authed && ssh_message_type(msg) == SSH_REQUEST_CHANNEL &&
                   ssh_message_subtype(msg) == SSH_CHANNEL_REQUEST_EXEC) {
            ssh_channel ch = ssh_message_channel_request_channel(msg);
            const char *command = ssh_message_channel_request_command(msg);
            ssh_message_channel_request_reply_success(msg);
            if (command != NULL && strcmp(command, "mock-short") == 0) {
                ssh_channel_write(ch, "ok\n", 3);
                ssh_channel_request_send_exit_status(ch, 7);
                ssh_channel_send_eof(ch);
            } else if (command != NULL && strcmp(command, "mock-stderr") == 0) {
                ssh_channel_write_stderr(ch, "diagnostic\n", 11);
                ssh_channel_write(ch, "out\n", 4);
                ssh_channel_request_send_exit_status(ch, 2);
                ssh_channel_send_eof(ch);
            } else if (command != NULL && strncmp(command, "ls", 2) == 0 &&
                       (command[2] == '\0' || command[2] == ' ')) {
                /* Fixed listing so UI checks can show multi-line stdout. */
                static const char listing[] =
                    "drwxr-xr-x 2 root root 4096 2026-11-09 10:20 backup\n"
                    "-rw-r--r-- 1 root root  535 2026-11-09 10:20 cfg.ini\n"
                    "drwxr-xr-x 3 root root 4096 2026-11-09 10:20 src\n"
                    "drwxr-xr-x 2 root root 4096 2026-11-09 10:20 tools\n"
                    "-rw-r--r-- 1 root root 1204 2026-11-09 10:20 DESIGN.md\n";
                ssh_channel_write(ch, listing, (uint32_t)(sizeof(listing) - 1));
                ssh_channel_request_send_exit_status(ch, 0);
                ssh_channel_send_eof(ch);
            } else if (command == NULL || strcmp(command, "mock-hang") != 0) {
                ssh_channel_request_send_exit_status(ch, 127);
                ssh_channel_send_eof(ch);
            }
        } else {
            ssh_message_reply_default(msg);
        }
        ssh_message_free(msg);
    }

    while (s->relay_count != 0)
        relay_close(&s->relays[--s->relay_count]);
    while (s->forward_count != 0)
        forward_close(s, --s->forward_count);
    for (unsigned i = 0; i < channel_count; i++)
        ssh_channel_free(channels[i]);
    ssh_disconnect(session);
    ssh_free(session); /* also closes fd */
    InterlockedExchange(&s->in_client, 0);
}

static unsigned __stdcall server_thread(void *arg)
{
    pf_mock_sshd *s = arg;

    while (s->stopping == 0) {
        fd_set set;
        struct timeval tv;
        SOCKET c;
        int rc;

        FD_ZERO(&set);
        FD_SET(s->listen_fd, &set);
        tv.tv_sec = 0;
        tv.tv_usec = 100000;

        rc = select((int)s->listen_fd + 1, &set, NULL, NULL, &tv);
        if (rc <= 0)
            continue;
        if (!FD_ISSET(s->listen_fd, &set))
            continue;

        c = accept(s->listen_fd, NULL, NULL);
        if (c == INVALID_SOCKET)
            continue;
        handle_client(s, (socket_t)c);
    }
    return 0;
}

int pf_mock_sshd_start(pf_mock_sshd **out, const char *user,
                       const char *password, unsigned short *port_out)
{
    pf_mock_sshd *s;
    ssh_key hostkey = NULL;
    struct sockaddr_in addr;
    int addr_len = sizeof(addr);
    char *b64 = NULL;
    BOOL on = TRUE;
    SOCKET lfd;

    if (out == NULL || user == NULL || password == NULL)
        return -1;
    *out = NULL;

    InitOnceExecuteOnce(&g_mock_init_once, mock_init, NULL, NULL);
    if (g_mock_init_rc != 0)
        return -1;
    timeBeginPeriod(1);

    s = calloc(1, sizeof(*s));
    if (s == NULL)
        return -1;
    snprintf(s->user, sizeof(s->user), "%s", user);
    snprintf(s->password, sizeof(s->password), "%s", password);

    lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd == INVALID_SOCKET)
        goto fail;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(lfd, (const struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(lfd, 4) != 0)
        goto fail;
    if (getsockname(lfd, (struct sockaddr *)&addr, &addr_len) != 0)
        goto fail;
    s->port = ntohs(addr.sin_port);
    s->listen_fd = lfd;

    s->bind = ssh_bind_new();
    if (s->bind == NULL)
        goto fail;

    if (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &hostkey) != SSH_OK)
        goto fail;
    if (ssh_pki_export_pubkey_base64(hostkey, &b64) != SSH_OK)
        goto fail;
    snprintf(s->hostkey_line, sizeof(s->hostkey_line), "ssh-ed25519 %s", b64);
    ssh_string_free_char(b64);
    b64 = NULL;

    if (ssh_bind_options_set(s->bind, SSH_BIND_OPTIONS_IMPORT_KEY, hostkey) !=
        0)
        goto fail;
    hostkey = NULL; /* owned by bind now */

    if (ssh_bind_options_set(s->bind, SSH_BIND_OPTIONS_BINDADDR,
                             "127.0.0.1") != 0)
        goto fail;

    s->thread = (HANDLE)_beginthreadex(NULL, 0, server_thread, s, 0, NULL);
    if (s->thread == NULL)
        goto fail;

    *out = s;
    if (port_out != NULL)
        *port_out = s->port;
    return 0;

fail:
    if (hostkey != NULL)
        ssh_key_free(hostkey);
    if (b64 != NULL)
        ssh_string_free_char(b64);
    if (s->bind != NULL)
        ssh_bind_free(s->bind);
    if (lfd != INVALID_SOCKET)
        closesocket(lfd);
    free(s);
    return -1;
}

void pf_mock_sshd_stop(pf_mock_sshd *s)
{
    if (s == NULL)
        return;
    InterlockedExchange(&s->stopping, 1);
    closesocket(s->listen_fd);
    WaitForSingleObject(s->thread, INFINITE);
    CloseHandle(s->thread);
    /* handle_client runs on the accept thread, so client channels and
       forward listeners are already drained here. */
    ssh_bind_free(s->bind);
    timeEndPeriod(1);
    free(s);
}

int pf_mock_sshd_hostkey(pf_mock_sshd *s, char *dst, size_t dst_cb)
{
    size_t n;

    if (s == NULL || dst == NULL || dst_cb == 0)
        return -1;
    n = strlen(s->hostkey_line);
    if (n >= dst_cb)
        return -1;
    memcpy(dst, s->hostkey_line, n + 1);
    return 0;
}

int pf_mock_sshd_shell_pty(pf_mock_sshd *s, unsigned *cols, unsigned *rows)
{
    if (s == NULL || cols == NULL || rows == NULL ||
        InterlockedCompareExchange(&s->shell_pty_seen, 0, 0) == 0)
        return -1;
    *cols = (unsigned)InterlockedCompareExchange(&s->shell_cols, 0, 0);
    *rows = (unsigned)InterlockedCompareExchange(&s->shell_rows, 0, 0);
    return 0;
}

void pf_mock_sshd_sftp_pause_reads(pf_mock_sshd *s, int pause)
{
    if (s != NULL)
        InterlockedExchange(&s->sftp_pause_read, pause != 0);
}

int pf_mock_sshd_sftp_read_paused(pf_mock_sshd *s)
{
    return s != NULL &&
        InterlockedCompareExchange(&s->sftp_read_paused, 0, 0) != 0;
}

void pf_mock_sshd_sftp_modes(pf_mock_sshd *s, pf_mock_sftp_modes *out)
{
    out->open_mode=InterlockedCompareExchange(&s->sftp_modes.open_mode,0,0);
    out->new_mode=InterlockedCompareExchange(&s->sftp_modes.new_mode,0,0);
    out->existing_mode=InterlockedCompareExchange(&s->sftp_modes.existing_mode,0,0);
    out->setstat_count=InterlockedCompareExchange(&s->sftp_modes.setstat_count,0,0);
    out->write_before_setstat=InterlockedCompareExchange(&s->sftp_modes.write_before_setstat,0,0);
}

int pf_mock_sshd_connections(pf_mock_sshd *s)
{
    return s != NULL ? (int)s->connections : 0;
}

int pf_mock_sshd_drop_client(pf_mock_sshd *s)
{
    if (s == NULL || s->in_client == 0)
        return -1;
    InterlockedExchange(&s->drop_client, 1);
    return 0;
}