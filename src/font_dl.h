/* font_dl.h — 缺失的 OPPO Sans 由程序后台取回并缓存 */
#ifndef QISLAND_FONT_DL_H
#define QISLAND_FONT_DL_H

#include "common.h"

/* 返回 %LOCALAPPDATA%\Qisland\assets\OPPO Sans 4.0.ttf */
void font_dl_cache_path(WCHAR *out, size_t cap);
void font_dl_start(HWND hwnd);
void font_dl_shutdown(void);

/* WinINet 握手失败时的 WinHTTP 兜底，放在独立翻译单元避开头文件冲突 */
int  font_dl_wh_get(const WCHAR *url, const WCHAR *dst, DWORD *status,
                    volatile LONG *abort, DWORD tmo);

#endif /* QISLAND_FONT_DL_H */
