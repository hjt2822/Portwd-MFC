#ifndef PF_UI_SYNC_H
#define PF_UI_SYNC_H

#include <stddef.h>
#include <wchar.h>

/* 下拉选择地址后需要同步重绘的界面区域位掩码。 */
#define PF_UI_SYNC_RAIL 0x1u
#define PF_UI_SYNC_HERO 0x2u

/* 功能：按状态卡片格式输出 "host:port"，空主机默认 127.0.0.1，空端口默认 22。 */
void pf_ui_format_endpoint(const wchar_t *host, const wchar_t *port,
                           wchar_t *out, size_t out_cch);

/* 功能：返回选择下拉地址条目后需要同步重绘的区域掩码（配置栏与状态卡片）。 */
unsigned pf_ui_host_select_sync(void);

#endif
