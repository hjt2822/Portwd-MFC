#ifndef PF_MOCK_SSHD_H
#define PF_MOCK_SSHD_H

#include <stddef.h>

/*
 * Minimal in-process SSH server used by the tests. It speaks real SSH
 * (libssh server mode) on 127.0.0.1, accepts password authentication and
 * ignores everything else. It never touches the network beyond the loopback
 * listener the test created.
 */

typedef struct pf_mock_sshd pf_mock_sshd;

int pf_mock_sshd_start(pf_mock_sshd **out, const char *user,
                       const char *password, unsigned short *port_out);

void pf_mock_sshd_stop(pf_mock_sshd *s);

/* Writes "ssh-ed25519 <base64>" for this server's host key. 0 on success. */
int pf_mock_sshd_hostkey(pf_mock_sshd *s, char *dst, size_t dst_cb);

/* Number of accepted TCP connections; used to prove a reconnect happened. */
int pf_mock_sshd_connections(pf_mock_sshd *s);

/* Abruptly closes the currently connected client (if any). Returns 0 if a
   client was connected, -1 otherwise. The listener keeps running. */
int pf_mock_sshd_drop_client(pf_mock_sshd *s);
int pf_mock_sshd_shell_pty(pf_mock_sshd *s, unsigned *cols, unsigned *rows);

/* Hold the next SFTP READ response until resumed (bounded to 5 seconds).
   Set pause before requesting a download, wait for paused, cancel, then resume. */
void pf_mock_sshd_sftp_pause_reads(pf_mock_sshd *s, int pause);
int pf_mock_sshd_sftp_read_paused(pf_mock_sshd *s);

/* Actual permission fields received over the SFTP wire. */
typedef struct pf_mock_sftp_modes {
    volatile long open_mode, new_mode, existing_mode, setstat_count;
    volatile long write_before_setstat;
} pf_mock_sftp_modes;
void pf_mock_sshd_sftp_modes(pf_mock_sshd *s, pf_mock_sftp_modes *out);

#endif /* PF_MOCK_SSHD_H */