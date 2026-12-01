/* font_dl_wh.c — WinINet 握手失败时的 WinHTTP TLS 1.2 兜底下载 */
#include "font_dl.h"
#include "config.h"

#include <winhttp.h>

int font_dl_wh_get(const WCHAR *url, const WCHAR *dst, DWORD *status,
                   volatile LONG *abort, DWORD tmo)
{
    URL_COMPONENTSW uc;
    WCHAR host[256] = L"", path[2048] = L"";
    HINTERNET hs = NULL, hc = NULL, hr = NULL;
    DWORD code = 0, sz, proto, rp, ct, rt, done = 0;
    HANDLE hf = INVALID_HANDLE_VALUE;
    int ok = 0, secure;

    if (status) *status = 0;
    DeleteFileW(dst);
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath  = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return 0;
    secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    hs = WinHttpOpen(L"Qisland", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs) goto done;
    ct = tmo; rt = tmo;
    WinHttpSetOption(hs, WINHTTP_OPTION_CONNECT_TIMEOUT, &ct, sizeof(ct));
    WinHttpSetOption(hs, WINHTTP_OPTION_SEND_TIMEOUT, &rt, sizeof(rt));
    WinHttpSetOption(hs, WINHTTP_OPTION_RECEIVE_TIMEOUT, &rt, sizeof(rt));
    WinHttpSetOption(hs, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &rt, sizeof(rt));
    hc = WinHttpConnect(hs, host,
        uc.nPort ? uc.nPort
                 : (INTERNET_PORT)(secure ? INTERNET_DEFAULT_HTTPS_PORT
                                          : INTERNET_DEFAULT_HTTP_PORT), 0);
    if (!hc) goto done;
    hr = WinHttpOpenRequest(hc, L"GET", path[0] ? path : L"/", NULL,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hr) goto done;
    if (secure) {
        proto = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 |
                WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1 |
                WINHTTP_FLAG_SECURE_PROTOCOL_TLS1 |
                WINHTTP_FLAG_SECURE_PROTOCOL_SSL3;
        WinHttpSetOption(hr, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto));
    }
    rp = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hr, WINHTTP_OPTION_REDIRECT_POLICY, &rp, sizeof(rp));
    if (!WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hr, NULL)) goto done;
    sz = sizeof(code);
    WinHttpQueryHeaders(hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status) *status = code;
    if (code >= 400) goto done;
    hf = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                     FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) goto done;
    for (;;) {
        DWORD avail = 0, got = 0, wr = 0;
        char *b;
        if (abort && *abort) goto done;
        if (!WinHttpQueryDataAvailable(hr, &avail)) goto done;
        if (avail == 0) break;
        if (avail > 4 * 1024 * 1024) avail = 4 * 1024 * 1024;
        b = (char *)malloc(avail ? avail : 1);
        if (!b) goto done;
        if (!WinHttpReadData(hr, b, avail, &got)) { free(b); goto done; }
        wr = 0;
        if (got && !WriteFile(hf, b, got, &wr, NULL)) { free(b); goto done; }
        free(b);
        done += got;
        if ((LONGLONG)done > OPPO_DL_MAX_ZIP) goto done;
    }
    CloseHandle(hf);
    hf = INVALID_HANDLE_VALUE;
    {
        HANDLE z = CreateFileW(dst, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        unsigned char sig[2] = { 0 };
        DWORD n = 0;
        if (z != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER s;
            s.QuadPart = 0;
            GetFileSizeEx(z, &s);
            ReadFile(z, sig, 2, &n, NULL);
            CloseHandle(z);
            ok = (n == 2 && sig[0] == 'P' && sig[1] == 'K' &&
                  s.QuadPart >= 1024 * 1024 && s.QuadPart <= OPPO_DL_MAX_ZIP);
        }
    }
done:
    if (hf != INVALID_HANDLE_VALUE) CloseHandle(hf);
    if (hr) WinHttpCloseHandle(hr);
    if (hc) WinHttpCloseHandle(hc);
    if (hs) WinHttpCloseHandle(hs);
    if (!ok) DeleteFileW(dst);
    return ok;
}
