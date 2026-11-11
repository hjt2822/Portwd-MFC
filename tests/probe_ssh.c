/*
 * M0 probe: proves the static toolchain can do the three things the real
 * client depends on before any application code is written.
 *
 *   1. load an OpenSSH-format ed25519 private key (the format libssh2 cannot read)
 *   2. derive its public key and report the algorithm
 *   3. create a configured ssh_session without touching the network
 *
 * Exit code 0 means the dependency stack is usable.
 */
#include <libssh/libssh.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *rc_text(int rc)
{
    switch (rc) {
    case SSH_OK:        return "SSH_OK";
    case SSH_ERROR:     return "SSH_ERROR";
    case SSH_AGAIN:     return "SSH_AGAIN";
    case SSH_EOF:       return "SSH_EOF";
    default:            return "UNKNOWN";
    }
}

int main(int argc, char **argv)
{
    ssh_key priv = NULL, pub = NULL;
    ssh_session session;
    int rc;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <openssh-private-key> [host] [port]\n", argv[0]);
        return 2;
    }

    printf("[probe] libssh %s\n", ssh_version(0));

    rc = ssh_pki_import_privkey_file(argv[1], NULL, NULL, NULL, &priv);
    if (rc != SSH_OK) {
        fprintf(stderr, "[probe] FAIL import %s: %s\n", argv[1],
                ssh_get_error(NULL));
        return 1;
    }
    printf("[probe] loaded private key, type=%d (%s)\n",
           ssh_key_type(priv), ssh_key_type_to_char(ssh_key_type(priv)));

    rc = ssh_pki_export_privkey_to_pubkey(priv, &pub);
    if (rc != SSH_OK) {
        fprintf(stderr, "[probe] FAIL derive pubkey: %s\n", ssh_get_error(NULL));
        return 1;
    }

    {
        char *b64 = NULL;
        size_t b64len = 0;
        rc = ssh_pki_export_pubkey_base64(pub, &b64);
        if (rc != SSH_OK) {
            fprintf(stderr, "[probe] FAIL export base64: %s\n", ssh_get_error(NULL));
            return 1;
        }
        b64len = strlen(b64);
        printf("[probe] pubkey alg=%s base64_len=%zu prefix=%.*s\n",
               ssh_key_type_to_char(ssh_key_type(pub)), b64len, 16, b64);
        ssh_string_free_char(b64);
    }

    session = ssh_new();
    if (session == NULL) {
        fprintf(stderr, "[probe] FAIL ssh_new\n");
        return 1;
    }
    ssh_options_set(session, SSH_OPTIONS_HOST, (argc > 2) ? argv[2] : "127.0.0.1");
    if (argc > 3) {
        int port = atoi(argv[3]);
        ssh_options_set(session, SSH_OPTIONS_PORT, &port);
    }
    ssh_options_set(session, SSH_OPTIONS_USER, "root");
    printf("[probe] session configured (not connected): %s\n", rc_text(rc));

    ssh_key_free(pub);
    ssh_key_free(priv);
    ssh_free(session);

    printf("[probe] OK\n");
    return 0;
}