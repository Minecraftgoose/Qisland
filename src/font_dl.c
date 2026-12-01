/* font_dl.c — 缺字体时后台下载官方 zip 并解出 TTF */
#include "font_dl.h"
#include "config.h"
#include "version.h"
#include "vendor/miniz.h"

#include <wininet.h>
#include <shlobj.h>

#define FDL_BUF 65536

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

static void log_fail(const char *stage, DWORD code, DWORD winerr, DWORD bytes)
{
    WCHAR path[MAX_PATH];
    char body[1024];
    HANDLE h;
    DWORD wr = 0;
    int len;
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"Qisland_font_error.txt");
    len = _snprintf(body, sizeof(body),
        "[阶段] %s\n[HTTP] %lu\n[Win32] %lu\n[URL] %s\n[响应 %lu 字节]\n",
        stage, (unsigned long)code, (unsigned long)winerr,
        OPPO_FONT_URL, (unsigned long)bytes);
    if (len <= 0) return;
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, body, (DWORD)len, &wr, NULL);
    CloseHandle(h);
}

/* 落地页或错误页不能当 zip 交给 miniz */
static int zip_header_ok(const WCHAR *p)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER sz;
    unsigned char sig[4] = { 0 };
    DWORD got = 0;
    int ok;
    if (h == INVALID_HANDLE_VALUE) return 0;
    sz.QuadPart = 0;
    GetFileSizeEx(h, &sz);
    ReadFile(h, sig, 4, &got, NULL);
    CloseHandle(h);
    ok = (got == 4 && sig[0] == 'P' && sig[1] == 'K' &&
          sz.QuadPart >= 1024 * 1024 && sz.QuadPart <= OPPO_DL_MAX_ZIP);
    return ok;
}

static int dl_inet(const WCHAR *dst, DWORD *status, DWORD *winerr, DWORD *bytes)
{
    HINTERNET hi = NULL, hu = NULL;
    WCHAR wurl[1024];
    DWORD flags, tmo, code = 0, sz, got = 0, wr = 0, done = 0;
    HANDLE hf = INVALID_HANDLE_VALUE;
    char *buf = NULL;
    int ok = 0;

    if (status) *status = 0;
    if (winerr) *winerr = 0;
    if (bytes) *bytes = 0;
    DeleteFileW(dst);
    hi = InternetOpenW(L"Qisland/" QI_VERSION_W, INTERNET_OPEN_TYPE_PRECONFIG,
                       NULL, NULL, 0);
    if (!hi) { if (winerr) *winerr = GetLastError(); return 0; }
    tmo = OPPO_DL_RECV_MS;
    InternetSetOption(hi, INTERNET_OPTION_CONNECT_TIMEOUT, &tmo, sizeof(tmo));
    InternetSetOption(hi, INTERNET_OPTION_RECEIVE_TIMEOUT, &tmo, sizeof(tmo));
    InternetSetOption(hi, INTERNET_OPTION_DATA_RECEIVE_TIMEOUT, &tmo, sizeof(tmo));
    if (MultiByteToWideChar(CP_UTF8, 0, OPPO_FONT_URL, -1, wurl, 1024) <= 0) goto done;
    flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
            INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES;
    if (strncmp(OPPO_FONT_URL, "https://", 8) == 0) flags |= INTERNET_FLAG_SECURE;
    hu = InternetOpenUrlW(hi, wurl,
        L"User-Agent: Qisland/" QI_VERSION_W L"\r\n", 0, flags, 0);
    if (!hu) { if (winerr) *winerr = GetLastError(); goto done; }
    sz = sizeof(code);
    HttpQueryInfoW(hu, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                   &code, &sz, NULL);
    if (status) *status = code;
    if (code >= 400) goto done;
    hf = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                     FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) goto done;
    buf = (char *)malloc(FDL_BUF);
    if (!buf) goto done;
    for (;;) {
        if (g_abort) goto done;
        got = 0;
        if (!InternetReadFile(hu, buf, FDL_BUF, &got)) {
            if (winerr && !*winerr) *winerr = GetLastError();
            goto done;
        }
        if (got == 0) break;
        wr = 0;
        if (!WriteFile(hf, buf, got, &wr, NULL) || wr != got) goto done;
        done += got;
        if ((LONGLONG)done > OPPO_DL_MAX_ZIP) goto done;
    }
    CloseHandle(hf);
    hf = INVALID_HANDLE_VALUE;
    ok = zip_header_ok(dst);
done:
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    if (buf) free(buf);
    if (hu) InternetCloseHandle(hu);
    if (hi) InternetCloseHandle(hi);
    if (bytes) *bytes = done;
    if (!ok) DeleteFileW(dst);
    return ok;
}

/* 官方若改目录或加字重，兜底取唯一的非 AppleDouble 的 ttf */
static int fallback_entry(mz_zip_archive *ar, void **out, size_t *n)
{
    mz_uint i, count = mz_zip_reader_get_num_files(ar);
    int found = -1, candidates = 0;
    for (i = 0; i < count; i++) {
        mz_zip_archive_file_stat st;
        const char *name;
        size_t l;
        if (!mz_zip_reader_file_stat(ar, i, &st)) continue;
        name = st.m_filename;
        if (strncmp(name, "__MACOSX/", 9) == 0) continue;
        if (strstr(name, "/._") || strncmp(name, "._", 2) == 0) continue;
        if (mz_zip_reader_is_file_a_directory(ar, i)) continue;
        l = strlen(name);
        if (l < 4 || _stricmp(name + l - 4, ".ttf") != 0) continue;
        candidates++;
        found = (int)i;
    }
    if (candidates != 1) return 0;
    *out = mz_zip_reader_extract_to_heap(ar, (mz_uint)found, n, 0);
    return *out != NULL;
}

static int unzip_ttf(const WCHAR *zip, const WCHAR *dst)
{
    HANDLE h = CreateFileW(zip, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER sz;
    DWORD got = 0, wr = 0;
    void *raw = NULL, *ttf = NULL;
    size_t n = 0;
    mz_zip_archive ar;
    WCHAR part[MAX_PATH];
    HANDLE hf = INVALID_HANDLE_VALUE;
    int ok = 0;

    if (h == INVALID_HANDLE_VALUE) return 0;
    sz.QuadPart = 0;
    GetFileSizeEx(h, &sz);
    if (sz.QuadPart < 1024 || sz.QuadPart > OPPO_DL_MAX_ZIP) { CloseHandle(h); return 0; }
    raw = malloc((size_t)sz.QuadPart);
    if (!raw) { CloseHandle(h); return 0; }
    ReadFile(h, raw, (DWORD)sz.QuadPart, &got, NULL);
    CloseHandle(h);
    if (got != (DWORD)sz.QuadPart) goto done;

    memset(&ar, 0, sizeof(ar));
    if (!mz_zip_reader_init_mem(&ar, raw, (size_t)sz.QuadPart, 0)) goto done;
    ttf = mz_zip_reader_extract_file_to_heap(&ar, OPPO_ZIP_ENTRY, &n, 0);
    if (!ttf && !fallback_entry(&ar, &ttf, &n)) goto done;
    if (n < OPPO_TTF_MIN || ((unsigned char *)ttf)[0] != 0x00 ||
        ((unsigned char *)ttf)[1] != 0x01 ||
        ((unsigned char *)ttf)[2] != 0x00 ||
        ((unsigned char *)ttf)[3] != 0x00) goto done;

    _snwprintf(part, MAX_PATH, L"%s.part", dst);
    hf = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                     FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) goto done;
    if (!WriteFile(hf, ttf, (DWORD)n, &wr, NULL) || wr != (DWORD)n) goto done;
    CloseHandle(hf);
    hf = INVALID_HANDLE_VALUE;
    ok = MoveFileExW(part, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
done:
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    if (ttf) mz_free(ttf);
    if (ar.m_pState) mz_zip_reader_end(&ar);
    if (raw) free(raw);
    return ok;
}

static DWORD WINAPI dl_thread(LPVOID arg)
{
    WCHAR ttf[MAX_PATH], zip[MAX_PATH], stamp[MAX_PATH], inst[MAX_PATH], wurl[1024];
    DWORD status = 0, winerr = 0, bytes = 0, s2 = 0;
    (void)arg;

    font_dl_cache_path(ttf, MAX_PATH);
    if (present(ttf)) return 0;
    installed_path(inst, MAX_PATH);
    if (present(inst)) return 0;
    stamp_path(stamp, MAX_PATH);
    if (recently_failed(stamp)) return 0;
    ensure_dirs();
    GetTempPathW(MAX_PATH, zip);
    wcscat(zip, L"Qisland_oppo.zip");
    DeleteFileW(zip);

    if (!dl_inet(zip, &status, &winerr, &bytes)) {
        if (g_abort) return 0;
        if (MultiByteToWideChar(CP_UTF8, 0, OPPO_FONT_URL, -1, wurl, 1024) > 0 &&
            font_dl_wh_get(wurl, zip, &s2, &g_abort, OPPO_DL_RECV_MS)) {
            status = s2;
            if (unzip_ttf(zip, ttf)) {
                DeleteFileW(zip);
                if (g_main) PostMessageW(g_main, WM_APP_FONT_DONE, 0, 0);
                return 0;
            }
        }
        log_fail("下载（WinINet / WinHTTP）", status, winerr, bytes);
        mark_failed(stamp);
        DeleteFileW(zip);
        return 0;
    }
    if (g_abort) { DeleteFileW(zip); return 0; }
    if (!unzip_ttf(zip, ttf)) {
        log_fail("解压", status, GetLastError(), bytes);
        mark_failed(stamp);
        DeleteFileW(zip);
        return 0;
    }
    DeleteFileW(zip);
    if (g_main) PostMessageW(g_main, WM_APP_FONT_DONE, 0, 0);
    return 0;
}

void font_dl_start(HWND hwnd)
{
    HANDLE h;
    g_main = hwnd;
    g_abort = 0;
    h = CreateThread(NULL, 0, dl_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

void font_dl_shutdown(void)
{
    InterlockedExchange(&g_abort, 1);
}
