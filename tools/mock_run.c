/*
 * Stands up the loopback mock sshd for manual/automated UI checks of
 * ssh_test_gui.exe. Prints MOCK_PORT=<port> on stdout and then serves until
 * the process is terminated. Not part of any test suite or shipped app.
 */
#include <stdio.h>
#include <windows.h>

#include "mock_sshd.h"

/* 功能：启动回环 mock sshd，向 stdout 打印实际端口后持续运行，供界面测试连接使用。 */
int main(int argc, char **argv)
{
    pf_mock_sshd *server = NULL;
    unsigned short port = 0;

    (void)argc;
    (void)argv;
    if (pf_mock_sshd_start(&server, "root", "s3cret", &port) != 0) {
        fprintf(stderr, "mock sshd failed to start\n");
        return 1;
    }
    (void)server;
    printf("MOCK_PORT=%u\n", (unsigned)port);
    fflush(stdout);
    for (;;)
        Sleep(1000);
    return 0;
}