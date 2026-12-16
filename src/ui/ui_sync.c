#include "ui_sync.h"

#include <stdio.h>

/* 功能：按状态卡片格式输出 "host:port"，空主机默认 127.0.0.1，空端口默认 22。 */
void pf_ui_format_endpoint(const wchar_t *host, const wchar_t *port,
                           wchar_t *out, size_t out_cch)
{
    if (out == NULL || out_cch == 0)
        return;
    _snwprintf(out, out_cch, L"%ls:%ls",
               (host != NULL && host[0] != L'\0') ? host : L"127.0.0.1",
               (port != NULL && port[0] != L'\0') ? port : L"22");
    out[out_cch - 1] = L'\0';
}

/* 功能：返回选择下拉地址条目后需要同步重绘的区域掩码（配置栏与状态卡片）。 */
unsigned pf_ui_host_select_sync(void)
{
    return PF_UI_SYNC_RAIL | PF_UI_SYNC_HERO;
}
