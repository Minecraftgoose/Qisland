/* font_dl.c — 缺字体时由统一引擎从仓库 raw 取回 TTF，旧版安装目录直接复用 */
#include "font_dl.h"
#include "config.h"
#include "dl_engine.h"

#include <shlobj.h>
#include <stdio.h>

static HWND g_main;
static volatile LONG g_abort;

void font_dl_cache_path(WCHAR *out, size_t cap)
{
    WCHAR base[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL,
                                   SHGFP_TYPE_CURRENT, base)))
        _snwprintf(out, (int)cap, L"%s\\Qisland\\assets\\OPPO Sans 4.0.ttf", base);
    else
        _snwprintf(out, (int)cap, L"assets\\OPPO Sans 4.0.ttf");
    out[cap - 1] = 0;
}

static void installed_path(WCHAR *out, size_t cap)
{
    WCHAR mod[MAX_PATH];
    WCHAR *slash;
    DWORD n = GetModuleFileNameW(NULL, mod, MAX_PATH);
    if (!n) { wcsncpy(out, OPPO_FONT_FILE, cap - 1); out[cap - 1] = 0; return; }
    mod[n] = 0;
    slash = wcsrchr(mod, L'\\');
    if (slash) *(slash + 1) = 0;
    _snwprintf(out, (int)cap, L"%s%s", mod, OPPO_FONT_FILE);
    out[cap - 1] = 0;
}

/* 「已有字体」必须是能真正加载的 TTF：仅存在不算数。
   下载中途崩溃 / 断电留下的 0 字节残片，以前会被当成缓存命中而永不重下，
   界面只能悄悄回退 Segoe UI。校验标准与引擎落盘校验共用 dl_ttf_valid。 */
static int valid_font(const WCHAR *p, const char *what)
{
    if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) return 0;
    if (dl_ttf_valid(p)) return 1;
    dl_log_line("[字体] %s 存在但无效（sfnt 魔数或体积不符），不计入缓存命中", what);
    return 0;
}

static void ensure_dirs(void)
{
    WCHAR base[MAX_PATH], d[MAX_PATH];
    if (!SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL,
                                    SHGFP_TYPE_CURRENT, base))) return;
    _snwprintf(d, MAX_PATH, L"%s\\Qisland", base);
    CreateDirectoryW(d, NULL);
    _snwprintf(d, MAX_PATH, L"%s\\Qisland\\assets", base);
    CreateDirectoryW(d, NULL);
}

static void log_fail(const char *body)
{
    WCHAR path[MAX_PATH];
    HANDLE h;
    DWORD wr = 0;
    size_t n = strlen(body);
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"Qisland_font_error.txt");
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, body, (DWORD)n, &wr, NULL);
    CloseHandle(h);
    dl_log_line("[字体] 失败，原始数据见 Qisland_font_error.txt");
}

static DWORD WINAPI dl_thread(LPVOID arg)
{
    WCHAR ttf[MAX_PATH], inst[MAX_PATH];
    char srcMain[1024], srcMaster[1024], err[DL_ERR_CHARS] = "";
    const char *src[4];
    const char *prefix;
    int n, ok;
    (void)arg;

    font_dl_cache_path(ttf, MAX_PATH);
    if (valid_font(ttf, "缓存")) { dl_log_line("[字体] 跳过：缓存已存在"); return 0; }
    installed_path(inst, MAX_PATH);
    if (valid_font(inst, "安装目录字体")) {
        dl_log_line("[字体] 跳过：安装目录已有字体");
        return 0;
    }
    ensure_dirs();

    prefix = dl_source_prefix(dl_source_get());
    if (!prefix[0]) {
        src[0] = OPPO_RAW_MAIN;
        src[1] = OPPO_RAW_MASTER;
        n = 2;
    } else {
        _snprintf(srcMain, sizeof(srcMain), "%s%s", prefix, OPPO_RAW_MAIN);
        _snprintf(srcMaster, sizeof(srcMaster), "%s%s", prefix, OPPO_RAW_MASTER);
        srcMain[sizeof(srcMain) - 1] = 0;
        srcMaster[sizeof(srcMaster) - 1] = 0;
        src[0] = srcMain;
        src[1] = srcMaster;
        src[2] = OPPO_RAW_MAIN;
        src[3] = OPPO_RAW_MASTER;
        n = 4;
    }
    dl_log_line("[字体] 开始下载 | 源=%d", n);

    ok = dl_fetch(src, n, ttf, DL_KIND_FONT, DL_VAL_TTF,
                  L"OPPO Sans 4.0", &g_abort, NULL, NULL, err, sizeof(err));
    if (g_abort) return 0;
    if (ok) {
        if (g_main) PostMessageW(g_main, WM_APP_FONT_DONE, 0, 0);
    } else {
        log_fail(err[0] ? err : "[阶段] 下载\n[响应] 引擎未返回错误文本\n");
    }
    return 0;
}

/* 旧版留下的 24h 退避标记，升级后顺手清掉，不产生新的 */
static void clear_legacy_stamp(void)
{
    WCHAR base[MAX_PATH], p[MAX_PATH];
    if (!SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL,
                                    SHGFP_TYPE_CURRENT, base))) return;
    _snwprintf(p, MAX_PATH, L"%s\\Qisland\\font_fail.stamp", base);
    DeleteFileW(p);
}

void font_dl_start(HWND hwnd)
{
    HANDLE h;
    g_main = hwnd;
    InterlockedExchange(&g_abort, 0);
    clear_legacy_stamp();
    h = CreateThread(NULL, 0, dl_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

void font_dl_shutdown(void)
{
    InterlockedExchange(&g_abort, 1);
}
