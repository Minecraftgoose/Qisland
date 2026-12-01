/* font_dl.h — 缺失的 OPPO Sans 由统一下载引擎后台取回并缓存 */
#ifndef QISLAND_FONT_DL_H
#define QISLAND_FONT_DL_H

#include "common.h"

void font_dl_cache_path(WCHAR *out, size_t cap);
void font_dl_start(HWND hwnd);
void font_dl_shutdown(void);

#endif /* QISLAND_FONT_DL_H */
