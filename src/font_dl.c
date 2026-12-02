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

static void stamp_path(WCHAR *out, size_t cap)
{
    WCHAR base[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL,
                                   SHGFP_TYPE_CURRENT, base)))
        _snwprintf(out, (int)cap, L"%s\\Qisland\\font_fail.stamp", base);
    else
        _snwprintf(out, (int)cap, L"Qisland_font_fail.stamp");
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

static int present(const WCHAR *p)
{
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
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

static int recently_failed(const WCHAR *p)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    FILETIME old, now;
    ULARGE_INTEGER x, y;
    DWORD got = 0;
    int recent;
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, &old, sizeof(old), &got, NULL);
    CloseHandle(h);
    if (got != sizeof(old)) return 0;
    GetSystemTimeAsFileTime(&now);
    x.LowPart = old.dwLowDateTime; x.HighPart = old.dwHighDateTime;
    y.LowPart = now.dwLowDateTime; y.HighPart = now.dwHighDateTime;
    recent = (y.QuadPart > x.QuadPart &&
              y.QuadPart - x.QuadPart < (ULONGLONG)24 * 3600 * 10000000ULL);
    return recent;
}

static void mark_failed(const WCHAR *p)
{
    FILETIME ft;
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wr = 0;
    if (h == INVALID_HANDLE_VALUE) return;
    GetSystemTimeAsFileTime(&ft);
    WriteFile(h, &ft, sizeof(ft), &wr, NULL);
    CloseHandle(h);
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
    WCHAR ttf[MAX_PATH], stamp[MAX_PATH], inst[MAX_PATH];
    char proxyMain[1024], proxyMaster[1024], err[DL_ERR_CHARS] = "";
    const char *src[4];
    int ok;
    (void)arg;

    font_dl_cache_path(ttf, MAX_PATH);
    if (present(ttf)) { dl_log_line("[字体] 跳过：缓存已存在"); return 0; }
    installed_path(inst, MAX_PATH);
    if (present(inst)) { dl_log_line("[字体] 跳过：安装目录已有字体"); return 0; }
    stamp_path(stamp, MAX_PATH);
    if (recently_failed(stamp)) { dl_log_line("[字体] 跳过：退避时间内"); return 0; }
    ensure_dirs();
    dl_log_line("[字体] 开始下载 | 源=%d", 4);

    _snprintf(proxyMain, sizeof(proxyMain), "%s%s",
              QI_GHPROXY_PREFIX, OPPO_RAW_MAIN);
    _snprintf(proxyMaster, sizeof(proxyMaster), "%s%s",
              QI_GHPROXY_PREFIX, OPPO_RAW_MASTER);
    proxyMain[sizeof(proxyMain) - 1] = 0;
    proxyMaster[sizeof(proxyMaster) - 1] = 0;
    src[0] = proxyMain;
    src[1] = proxyMaster;
    src[2] = OPPO_RAW_MAIN;
    src[3] = OPPO_RAW_MASTER;

    ok = dl_fetch(src, 4, ttf, DL_KIND_FONT, DL_VAL_TTF,
                  L"OPPO Sans 4.0", &g_abort, NULL, NULL, err, sizeof(err));
    if (g_abort) return 0;
    if (ok) {
        DeleteFileW(stamp);
        if (g_main) PostMessageW(g_main, WM_APP_FONT_DONE, 0, 0);
    } else {
        log_fail(err[0] ? err : "[阶段] 下载\n[响应] 引擎未返回错误文本\n");
        mark_failed(stamp);
    }
    return 0;
}

void font_dl_start(HWND hwnd)
{
    HANDLE h;
    g_main = hwnd;
    InterlockedExchange(&g_abort, 0);
    h = CreateThread(NULL, 0, dl_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

void font_dl_shutdown(void)
{
    InterlockedExchange(&g_abort, 1);
}
