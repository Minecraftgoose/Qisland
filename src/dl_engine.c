/* dl_engine.c — libcurl 传输 + PCL2 风格动态分片 / 换源 / 单线程降级 */
#include "dl_engine.h"
#include "config.h"
#include "version.h"

#include <curl/curl.h>
#include <stdio.h>
#include <wchar.h>
#include <stdarg.h>

#define DL_THREADS       4
#define DL_MAX_CHUNKS    24
#define DL_MIN_SPLIT     (1024LL * 1024LL)
#define DL_SPLIT_MIN     (256LL * 1024LL)
#define DL_CHUNK_RETRY   3
#define DL_CONNECT_MS    20000L
#define DL_STALL_SEC     30L
#define DL_BUF           65536L

#define READ(p) InterlockedCompareExchange((volatile LONG *)(p), 0, 0)
#define SET(p, v) InterlockedExchange((volatile LONG *)(p), (v))

enum { CH_OK = 0, CH_RETRY = 1, CH_SINGLE = 2, CH_NEXT = 3 };

/* 默认源是设置页的当前选择，后台线程用原子读，不与 UI 抢锁 */
static volatile LONG g_dlSrc = DL_SRC_GHPROXY;

void dl_source_set(int src)
{
    if (src < 0 || src >= DL_SRC_COUNT) src = DL_SRC_GHPROXY;
    SET(&g_dlSrc, src);
}

int dl_source_get(void) { return READ(&g_dlSrc); }

const char *dl_source_prefix(int src)
{
    if (src == DL_SRC_GHPROXY) return QI_GHPROXY_PREFIX;
    if (src == DL_SRC_KAIYUAN) return QI_KAIYUAN_PREFIX;
    return "";
}

void dl_source_order(int *out)
{
    int cur = dl_source_get(), i;
    if (cur < 0 || cur >= DL_SRC_COUNT) cur = DL_SRC_GHPROXY;
    for (i = 0; i < DL_SRC_COUNT; i++)
        out[i] = (cur + i) % DL_SRC_COUNT;
}

typedef struct {
    LONGLONG start, end, pos;
    int owner, done, attempts;
    /* 调度采样：仅用于识别慢段，不参与合并/校验 */
    LONGLONG speed, lastPos;
    DWORD lastTick, holdUntil;
} Chunk;

/* 慢段让位冷却（毫秒）：防止同一段被反复拆 */
#define DL_HOLD_MS       800L
/* 慢于基线此比例即判定为拖后腿 */
#define DL_SLOW_RATIO    50
/* 速度平滑：旧值 6 / 新值 4 */
#define DL_SPEED_OLD     6
#define DL_SPEED_NEW     4

typedef struct {
    int      id, kind, validate, state;
    WCHAR    label[DL_LABEL_CHARS];
    WCHAR    dst[MAX_PATH];
    char     src[DL_MAX_SOURCES][DL_URL_CHARS];
    int      nsrc;
    char     curSrc[DL_URL_CHARS];
    char     source[DL_URL_CHARS];
    LONGLONG total, done;
    int      permille, speed;
    volatile LONG threads;
    volatile LONG cancel, stop, monitorRun;
    int      stopReason;
    volatile LONG *extAbort;
    DlProgress progress;
    void    *pctx;
    char     err[DL_ERR_CHARS];
    Chunk    chunks[DL_MAX_CHUNKS];
    int      chunkN;
} DlTask;

static int finalize(DlTask *t, const WCHAR *tmp);

static DlTask          g_tasks[DL_MAX_TASKS];
static CRITICAL_SECTION g_lock;
static CRITICAL_SECTION g_logLock;
static volatile LONG    g_shutdown;
static int              g_nextId = 1;
static int              g_inited;

#define DL_LOG_FILE  L"Qisland_dl_log.txt"

static void w2u(const WCHAR *w, char *u, int cap)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, u, cap, NULL, NULL)) u[0] = 0;
    u[cap - 1] = 0;
}

/* 所有下载事件追加到 %TEMP% 下同一份日志，每次启动重写文件头 */
void dl_log_line(const char *fmt, ...)
{
    SYSTEMTIME st;
    WCHAR path[MAX_PATH];
    char stamp[64], line[2048];
    HANDLE h;
    DWORD wr = 0;
    int n;
    va_list ap;
    GetLocalTime(&st);
    _snprintf(stamp, sizeof(stamp), "[%02u-%02u %02u:%02u:%02u.%03u] ",
              (unsigned)st.wMonth, (unsigned)st.wDay, (unsigned)st.wHour,
              (unsigned)st.wMinute, (unsigned)st.wSecond,
              (unsigned)st.wMilliseconds);
    stamp[sizeof(stamp) - 1] = 0;
    va_start(ap, fmt);
    n = _vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)sizeof(line) - 2;
    line[n] = 0;
    if (!GetTempPathW(MAX_PATH, path)) return;
    wcscat(path, DL_LOG_FILE);
    EnterCriticalSection(&g_logLock);
    h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, stamp, (DWORD)strlen(stamp), &wr, NULL);
        WriteFile(h, line, (DWORD)n, &wr, NULL);
        WriteFile(h, "\r\n", 2, &wr, NULL);
        CloseHandle(h);
    }
    LeaveCriticalSection(&g_logLock);
}

/* Win7 的 Schannel 默认禁用 TLS 1.2 客户端；直接把注册表状态写进日志，
   免得失败时还要用户手工查 */
static void log_schannel_tls12(void)
{
    HKEY hk = NULL;
    DWORD val = 0, sz = sizeof(val), type = 0;
    const char *state;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\SecurityProviders\\SCHANNEL\\Protocols\\TLS 1.2\\Client",
        0, KEY_READ, &hk) != ERROR_SUCCESS) {
        dl_log_line("[系统] Schannel TLS 1.2 Client: 注册表项不存在（需 KB3140245 并启用）");
        return;
    }
    if (RegQueryValueExW(hk, L"DisabledByDefault", NULL, &type,
                         (LPBYTE)&val, &sz) == ERROR_SUCCESS && type == REG_DWORD)
        state = val ? "未启用" : "启用";
    else
        state = "未设置（Win7 默认禁用）";
    RegCloseKey(hk);
    dl_log_line("[系统] Schannel TLS 1.2 Client: %s | DisabledByDefault=%lu",
                state, (unsigned long)val);
}

static void err_set(DlTask *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(t->err, DL_ERR_CHARS - 1, fmt, ap);
    va_end(ap);
    t->err[DL_ERR_CHARS - 1] = 0;
    dl_log_line("[错误] %s", t->err);
}

static int cancelled(DlTask *t)
{
    return READ(&g_shutdown) || READ(&t->cancel) ||
           (t->extAbort && READ(t->extAbort));
}

/* GitHub 系按 PCL2 规矩禁用多线程，加速节点不在此列 */
static int host_no_multi(const char *url)
{
    const char *p = url, *e;
    char host[128];
    size_t n;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) p += 7;
    e = strchr(p, '/');
    n = e ? (size_t)(e - p) : strlen(p);
    if (n >= sizeof(host)) n = sizeof(host) - 1;
    memcpy(host, p, n);
    host[n] = 0;
    return strstr(host, "github.com") != NULL ||
           strstr(host, "raw.githubusercontent.com") != NULL ||
           strstr(host, "githubusercontent.com") != NULL;
}

static void short_host(char *out, int cap, const char *url)
{
    const char *p = url, *e;
    size_t n;
    if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "http://", 7) == 0) p += 7;
    e = strchr(p, '/');
    n = e ? (size_t)(e - p) : strlen(p);
    if (n >= (size_t)cap) n = (size_t)cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

/* ---------------- 探测：一次 0-0 的 Range 请求拿到总量与 Range 支持 ---------------- */
typedef struct {
    LONGLONG total;
    int sawCR;
} Probe;

static size_t probe_header(char *line, size_t size, size_t n, void *user)
{
    Probe *p = (Probe *)user;
    size_t len = size * n;
    char buf[256];
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, line, len);
    buf[len] = 0;
    if (_strnicmp(buf, "Content-Range:", 14) == 0) {
        char *slash = strrchr(buf, '/');
        if (slash) { p->total = _strtoui64(slash + 1, NULL, 10); p->sawCR = 1; }
    } else if (_strnicmp(buf, "Content-Length:", 15) == 0 && !p->sawCR) {
        p->total = _strtoui64(buf + 15, NULL, 10);
    }
    return size * n;
}

static size_t probe_write(char *ptr, size_t size, size_t n, void *user)
{
    (void)ptr; (void)user;
    return size * n;
}

static void common_setopt(CURL *c, const char *url, char *errbuf)
{
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "Qisland/" QI_VERSION_STR);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, DL_CONNECT_MS);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, DL_STALL_SEC);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    {
        long opt = 0;
#ifdef CURLSSLOPT_NATIVE_CA
        /* OpenSSL 后端兜底：用 Windows 系统根证书库，不依赖编译期 CA 路径 */
        opt |= CURLSSLOPT_NATIVE_CA;
#endif
#ifdef CURLSSLOPT_REVOKE_BEST_EFFORT
        /* Schannel：CRL/OCSP 分发点离线时不再把「查不到」当成握手失败；
           吊销信息可达时仍照常检查，证书链与主机名校验不受影响 */
        opt |= CURLSSLOPT_REVOKE_BEST_EFFORT;
#endif
        if (opt) curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, opt);
    }
    /* Win7 Schannel 默认只启用 TLS 1.0/1.1，Cloudflare 早已拒收；
       显式把下限抬到 1.2，Win10/11 仍可协商到 1.3 */
    curl_easy_setopt(c, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, DL_BUF);
    if (errbuf) {
        errbuf[0] = 0;
        curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    }
}

static int probe(DlTask *t, const char *url, LONGLONG *total, int *rangeOK,
                 DWORD *code)
{
    CURL *c = curl_easy_init();
    CURLcode res;
    Probe p;
    curl_off_t clen = -1;
    long http = 0;
    char errbuf[CURL_ERROR_SIZE] = "";
    if (!c) return 0;
    p.total = 0; p.sawCR = 0;
    common_setopt(c, url, errbuf);
    curl_easy_setopt(c, CURLOPT_RANGE, "0-0");
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, probe_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &p);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, probe_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, NULL);
    res = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &clen);
    curl_easy_cleanup(c);
    *code = (DWORD)http;
    if (*code >= 400 || (res != CURLE_OK && http == 0)) {
        err_set(t, "[阶段] 探测\n[HTTP] %lu\n[URL] %s\n[CURL] %s\n[CURL 详情] %s\n",
                (unsigned long)http, url, curl_easy_strerror(res),
                errbuf[0] ? errbuf : "(无)");
        return 0;
    }
    if (http == 206 && p.sawCR && p.total > 0) {
        *total = p.total; *rangeOK = 1; return 1;
    }
    *total = (clen > 0) ? (LONGLONG)clen : 0;
    *rangeOK = 0;
    if (*total <= 0) {
        err_set(t, "[阶段] 探测\n[HTTP] %lu\n[URL] %s\n[响应] 无 Content-Length，转单线程\n",
                (unsigned long)http, url);
    }
    return 1;
}

/* ---------------- 单线程 ---------------- */
typedef struct { DlTask *t; FILE *fp; LONGLONG n; } SingleW;

static size_t single_write(char *ptr, size_t size, size_t n, void *user)
{
    SingleW *w = (SingleW *)user;
    size_t len = size * n;
    size_t wr = fwrite(ptr, 1, len, w->fp);
    EnterCriticalSection(&g_lock);
    w->t->done += (LONGLONG)wr;
    LeaveCriticalSection(&g_lock);
    w->n += (LONGLONG)wr;
    return wr == len ? len : 0;
}

static int run_single(DlTask *t, const char *url)
{
    WCHAR tmp[MAX_PATH];
    CURL *c;
    CURLcode res;
    SingleW w;
    long http = 0;
    int ok = 0;
    char errbuf[CURL_ERROR_SIZE] = "";
    wcsncpy(tmp, t->dst, MAX_PATH - 1);
    tmp[MAX_PATH - 1] = 0;
    wcscat(tmp, L".tmp");
    w.fp = _wfopen(tmp, L"wb");
    if (!w.fp) { err_set(t, "[阶段] 落盘\n[Win32] %lu\n", (unsigned long)GetLastError()); return 0; }
    w.t = t; w.n = 0;
    c = curl_easy_init();
    if (c) {
        common_setopt(c, url, errbuf);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, single_write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &w);
        res = curl_easy_perform(c);
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
        curl_easy_cleanup(c);
        ok = (res == CURLE_OK && http == 200);
        if (!ok) err_set(t, "[阶段] 下载（单线程）\n[HTTP] %lu\n[URL] %s\n[CURL] %s\n[CURL 详情] %s\n",
                         (unsigned long)http, url, curl_easy_strerror(res),
                         errbuf[0] ? errbuf : "(无)");
    }
    fclose(w.fp);
    if (ok && t->total > 0 && w.n != t->total) {
        err_set(t, "[阶段] 校验\n[响应] 长度 %I64d / 期望 %I64d\n", w.n, t->total);
        ok = 0;
    }
    if (!ok) { DeleteFileW(tmp); return 0; }
    return finalize(t, tmp);
}

/* ---------------- 多线程：PCL2 动态分片 ---------------- */
typedef struct { DlTask *t; int ci; FILE *fp; int cut, ioerr; } ChunkW;

static size_t chunk_write(char *ptr, size_t size, size_t n, void *user)
{
    ChunkW *w = (ChunkW *)user;
    size_t len = size * n, wr;
    LONGLONG left;
    Chunk *ch;
    EnterCriticalSection(&g_lock);
    ch = &w->t->chunks[w->ci];
    left = ch->end - ch->pos + 1;
    if (left <= 0) { w->cut = 1; LeaveCriticalSection(&g_lock); return 0; }
    if ((LONGLONG)len > left) { len = (size_t)left; w->cut = 1; }
    wr = fwrite(ptr, 1, len, w->fp);
    ch->pos += (LONGLONG)wr;
    w->t->done += (LONGLONG)wr;
    LeaveCriticalSection(&g_lock);
    /* 返回 0 是 libcurl 唯一支持的中途收口方式，段收满/被让位时都会走到这里；
       libcurl 一律记成 CURLE_WRITE_ERROR，所以必须另用 ioerr 区分真写盘失败 */
    if (wr != len) { w->ioerr = 1; return 0; }
    return w->cut ? 0 : size * n;
}

static void part_path(DlTask *t, int ci, WCHAR *out, int cap)
{
    _snwprintf(out, cap, L"%s.p%d", t->dst, ci);
    out[cap - 1] = 0;
}

/* 基线取最快 3 个活跃段的平均：慢段自己不参与拉低基准 */
static LONGLONG active_baseline(DlTask *t, int exclude)
{
    LONGLONG top[3] = { 0, 0, 0 };
    int i, j, k, n = 0;
    LONGLONG sum = 0;
    for (i = 0; i < t->chunkN; i++) {
        Chunk *ch = &t->chunks[i];
        if (ch->done || ch->owner < 0 || i == exclude || ch->speed <= 0) continue;
        for (j = 0; j < 3; j++) {
            if (ch->speed > top[j]) {
                for (k = 2; k > j; k--) top[k] = top[k - 1];
                top[j] = ch->speed;
                break;
            }
        }
    }
    for (i = 0; i < 3; i++) if (top[i] > 0) n++;
    for (i = 0; i < n; i++) sum += top[i];
    return n ? sum / n : 0;
}

static int claim_chunk(DlTask *t, int wid)
{
    int i, best = -1, ni, allDone = 1, slow = 0, logSlow = 0;
    LONGLONG rem, bestRem = 0, take, ns, baseline = 0, spd = 0, base = 0;
    DWORD now = GetTickCount();
    int rc = -1;
    EnterCriticalSection(&g_lock);
    if (READ(&t->stop)) { LeaveCriticalSection(&g_lock); return -1; }

    /* 让位冷却到期 */
    for (i = 0; i < t->chunkN; i++)
        if (t->chunks[i].holdUntil && now >= t->chunks[i].holdUntil)
            t->chunks[i].holdUntil = 0;

    /* 1) 优先领无人认领的段 */
    for (i = 0; i < t->chunkN; i++)
        if (!t->chunks[i].done && t->chunks[i].owner == -1) {
            rem = t->chunks[i].end - t->chunks[i].pos + 1;
            if (rem > bestRem) { bestRem = rem; best = i; }
        }
    if (best >= 0) {
        t->chunks[best].owner = wid;
        rc = best;
        goto out;
    }
    for (i = 0; i < t->chunkN; i++)
        if (!t->chunks[i].done) allDone = 0;
    if (allDone) { SET(&t->stop, 1); t->stopReason = CH_OK; goto out; }

    /* 2) 没有待领段：从剩余最多的活跃段拆走未下载尾部。
          先避开冷却中的段；全在冷却则放宽，避免没人干活 */
    best = -1; bestRem = DL_SPLIT_MIN - 1;
    for (i = 0; i < t->chunkN; i++)
        if (!t->chunks[i].done && t->chunks[i].owner != wid &&
            !t->chunks[i].holdUntil) {
            rem = t->chunks[i].end - t->chunks[i].pos + 1;
            if (rem > bestRem) { bestRem = rem; best = i; }
        }
    if (best < 0) {
        for (i = 0; i < t->chunkN; i++)
            if (!t->chunks[i].done && t->chunks[i].owner != wid) {
                rem = t->chunks[i].end - t->chunks[i].pos + 1;
                if (rem > bestRem) { bestRem = rem; best = i; }
            }
    }
    if (best >= 0 && t->chunkN < DL_MAX_CHUNKS) {
        Chunk *ch = &t->chunks[best];
        baseline = active_baseline(t, best);
        slow = (baseline > 0 && ch->speed > 0 &&
                ch->speed * 100 < baseline * DL_SLOW_RATIO);
        take = bestRem * (slow ? 60 : 40) / 100;
        if (take < DL_SPLIT_MIN) take = DL_SPLIT_MIN;
        if (take > bestRem) take = bestRem;
        ns = ch->end - take + 1;
        /* 只能切「尚未下载」的部分：否则会把已写好的字节划给新段 */
        if (ns < ch->pos) ns = ch->pos;
        if (ch->end - ns + 1 >= DL_SPLIT_MIN) {
            ni = t->chunkN++;
            t->chunks[ni].start = ns;
            t->chunks[ni].end = ch->end;
            t->chunks[ni].pos = ns;
            t->chunks[ni].owner = wid;
            t->chunks[ni].done = 0;
            t->chunks[ni].attempts = 0;
            t->chunks[ni].speed = 0;
            t->chunks[ni].lastPos = ns;
            t->chunks[ni].lastTick = now;
            t->chunks[ni].holdUntil = 0;
            ch->end = ns - 1;
            ch->holdUntil = now + DL_HOLD_MS;
            spd = ch->speed; base = baseline;
            logSlow = slow;
            rc = ni;
        }
    }
out:
    LeaveCriticalSection(&g_lock);
    if (logSlow && rc >= 0)
        dl_log_line("[调度] 慢段 %d 让位 -> 段 %d | %I64d B/s < 基线 %I64d B/s 的一半",
                    best, rc, spd, base);
    return rc;
}

static int fetch_chunk(DlTask *t, int ci, const char *url)
{
    WCHAR part[MAX_PATH];
    char range[64];
    CURL *c;
    CURLcode res;
    ChunkW w;
    LONGLONG start, end, got;
    long http = 0;
    char errbuf[CURL_ERROR_SIZE] = "";

    EnterCriticalSection(&g_lock);
    start = t->chunks[ci].pos;
    end = t->chunks[ci].end;
    got = t->chunks[ci].pos;
    LeaveCriticalSection(&g_lock);
    if (start > end) return CH_OK;

    part_path(t, ci, part, MAX_PATH);
    w.fp = _wfopen(part, L"ab");
    if (!w.fp) return CH_NEXT;
    w.t = t; w.ci = ci; w.cut = 0; w.ioerr = 0;
    _snprintf(range, sizeof(range), "%I64d-%I64d", start, end);
    range[sizeof(range) - 1] = 0;
    c = curl_easy_init();
    if (!c) { fclose(w.fp); return CH_NEXT; }
    common_setopt(c, url, errbuf);
    curl_easy_setopt(c, CURLOPT_RANGE, range);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, chunk_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &w);
    res = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_cleanup(c);
    fclose(w.fp);
    /* 预期收口（cut=1）会被 libcurl 报成 WRITE_ERROR，不写日志；
       真写盘失败、或非刹车导致的 curl 错误仍留原始错误文本 */
    if (res != CURLE_OK && errbuf[0] && (w.ioerr || !w.cut))
        dl_log_line("[分片 %d] %s | %s | %s", ci,
                    w.ioerr ? "写盘失败" : "传输错误",
                    curl_easy_strerror(res), errbuf);

    EnterCriticalSection(&g_lock);
    got = t->chunks[ci].pos;
    /* 边界可能刚被空闲线程拆走过，用最新值判定，
       否则原 owner 会把「被让位」误当成失败并触发换源 */
    end = t->chunks[ci].end;
    LeaveCriticalSection(&g_lock);

    if (http == 200 || http == 416) return CH_SINGLE;
    if (http >= 400) return CH_NEXT;
    /* 收满即成功（含被让位后边界缩小的情况）；没收满一律重试，
       预期刹车与真失败都靠 got 判定，不靠 CURLcode */
    if (got >= end + 1) return CH_OK;
    return CH_RETRY;
}

typedef struct { DlTask *t; int wid; } WorkerArg;

static DWORD WINAPI worker(LPVOID arg)
{
    WorkerArg wa = *(WorkerArg *)arg;
    DlTask *t = wa.t;
    int wid = wa.wid;
    free(arg);
    EnterCriticalSection(&g_lock); t->threads++; LeaveCriticalSection(&g_lock);
    for (;;) {
        int ci, r;
        if (cancelled(t) || READ(&t->stop)) break;
        ci = claim_chunk(t, wid);
        if (ci < 0) { Sleep(12); continue; }
        r = fetch_chunk(t, ci, t->curSrc);
        EnterCriticalSection(&g_lock);
        t->chunks[ci].owner = -1;
        if (r == CH_OK) {
            t->chunks[ci].done = 1;
        } else if (r == CH_SINGLE || r == CH_NEXT) {
            t->stopReason = r; SET(&t->stop, 1);
        } else {
            t->chunks[ci].attempts++;
            if (t->chunks[ci].attempts >= DL_CHUNK_RETRY) {
                t->stopReason = CH_NEXT; SET(&t->stop, 1);
            }
        }
        LeaveCriticalSection(&g_lock);
        if (READ(&t->stop)) break;
    }
    EnterCriticalSection(&g_lock); t->threads--; LeaveCriticalSection(&g_lock);
    return 0;
}

static void drop_parts(DlTask *t)
{
    int i;
    WCHAR part[MAX_PATH];
    for (i = 0; i < DL_MAX_CHUNKS; i++) {
        part_path(t, i, part, MAX_PATH);
        DeleteFileW(part);
    }
}

static int merge_parts(DlTask *t, WCHAR *tmp, int cap)
{
    int order[DL_MAX_CHUNKS], i, j, n = t->chunkN;
    WCHAR part[MAX_PATH];
    FILE *out, *in;
    LONGLONG expect = 0;
    for (i = 0; i < n; i++) order[i] = i;
    for (i = 0; i < n - 1; i++)
        for (j = i + 1; j < n; j++)
            if (t->chunks[order[j]].start < t->chunks[order[i]].start) {
                int z = order[i]; order[i] = order[j]; order[j] = z;
            }
    for (i = 0; i < n; i++) {
        Chunk *ch = &t->chunks[order[i]];
        if (ch->pos != ch->end + 1 || ch->start != expect) return 0;
        expect = ch->end + 1;
    }
    if (expect != t->total) return 0;
    wcsncpy(tmp, t->dst, cap - 1);
    tmp[cap - 1] = 0;
    wcscat(tmp, L".tmp");
    out = _wfopen(tmp, L"wb");
    if (!out) return 0;
    for (i = 0; i < n; i++) {
        LONGLONG need = t->chunks[order[i]].end - t->chunks[order[i]].start + 1;
        char buf[65536];
        size_t rd;
        part_path(t, order[i], part, MAX_PATH);
        in = _wfopen(part, L"rb");
        if (!in) { fclose(out); DeleteFileW(tmp); return 0; }
        while (need > 0 && (rd = fread(buf, 1, (size_t)(need > 65536 ? 65536 : need), in)) > 0) {
            fwrite(buf, 1, rd, out);
            need -= (LONGLONG)rd;
        }
        fclose(in);
        if (need != 0) { fclose(out); DeleteFileW(tmp); return 0; }
    }
    fclose(out);
    return 1;
}

int dl_ttf_valid(const WCHAR *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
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
    ok = (got == 4 && sig[0] == 0x00 && sig[1] == 0x01 &&
          sig[2] == 0x00 && sig[3] == 0x00 &&
          sz.QuadPart >= DL_TTF_MIN_BYTES);
    return ok;
}

static int validate_file(DlTask *t, const WCHAR *p)
{
    HANDLE h;
    LARGE_INTEGER sz;
    unsigned char sig[4] = { 0 };
    DWORD got = 0;
    int ok;
    if (t->validate == DL_VAL_TTF) return dl_ttf_valid(p);
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    sz.QuadPart = 0;
    GetFileSizeEx(h, &sz);
    ReadFile(h, sig, 4, &got, NULL);
    CloseHandle(h);
    if (t->validate == DL_VAL_PE)
        ok = (got >= 2 && sig[0] == 'M' && sig[1] == 'Z' &&
              sz.QuadPart >= 65536);
    else
        ok = (sz.QuadPart > 0);
    return ok;
}

static int finalize(DlTask *t, const WCHAR *tmp)
{
    char uDst[MAX_PATH * 4];
    DWORD attr;
    if (!validate_file(t, tmp)) {
        err_set(t, "[阶段] 校验\n[响应] 文件头或体积不符\n[URL] %s\n", t->curSrc);
        DeleteFileW(tmp);
        return 0;
    }
    w2u(t->dst, uDst, sizeof(uDst));
    attr = GetFileAttributesW(t->dst);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        err_set(t, "[阶段] 落盘\n[Win32] 5\n[响应] 目标路径是已存在的目录\n[目标] %s\n",
                uDst);
        DeleteFileW(tmp);
        return 0;
    }
    if (!MoveFileExW(tmp, t->dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        err_set(t, "[阶段] 落盘\n[Win32] %lu\n[目标] %s\n[响应] 已下载数据已清理\n",
                (unsigned long)GetLastError(), uDst);
        DeleteFileW(tmp);
        return 0;
    }
    return 1;
}

static int run_multi(DlTask *t, const char *url, LONGLONG total)
{
    HANDLE th[DL_THREADS];
    WCHAR tmp[MAX_PATH];
    int i, ok = 0, reason;
    t->chunkN = 1;
    ZeroMemory(t->chunks, sizeof(t->chunks));
    t->chunks[0].start = 0;
    t->chunks[0].end = total - 1;
    t->chunks[0].pos = 0;
    t->chunks[0].owner = -1;
    SET(&t->stop, 0);
    t->stopReason = CH_OK;
    t->threads = 0;
    drop_parts(t);
    for (i = 0; i < DL_THREADS; i++) {
        WorkerArg *wa = (WorkerArg *)malloc(sizeof(*wa));
        if (!wa) { t->stopReason = CH_NEXT; SET(&t->stop, 1); th[i] = NULL; continue; }
        wa->t = t; wa->wid = i;
        th[i] = CreateThread(NULL, 0, worker, wa, 0, NULL);
        if (!th[i]) { free(wa); t->stopReason = CH_NEXT; SET(&t->stop, 1); }
    }
    for (i = 0; i < DL_THREADS; i++)
        if (th[i]) { WaitForSingleObject(th[i], INFINITE); CloseHandle(th[i]); }
    reason = t->stopReason;
    if (reason == CH_OK && !cancelled(t) &&
        merge_parts(t, tmp, MAX_PATH)) {
        drop_parts(t);
        ok = finalize(t, tmp);
    } else {
        drop_parts(t);
    }
    SET(&t->threads, 0);
    return ok ? CH_OK : (reason == CH_SINGLE ? CH_SINGLE : CH_NEXT);
}

/* ---------------- 进度监视 ---------------- */
static DWORD WINAPI monitor(LPVOID arg)
{
    DlTask *t = (DlTask *)arg;
    LONGLONG last = 0;
    DWORD lastT = GetTickCount();
    while (READ(&t->monitorRun)) {
        DWORD now;
        LONGLONG done, total;
        volatile LONG threads;
        int i;
        Sleep(100);
        now = GetTickCount();
        EnterCriticalSection(&g_lock);
        done = t->done; total = t->total; threads = t->threads;
        /* 活跃段速度采样：供 claim_chunk 识别慢段，不参与合并/校验 */
        for (i = 0; i < t->chunkN; i++) {
            Chunk *ch = &t->chunks[i];
            DWORD dt;
            LONGLONG inst;
            if (ch->done || ch->owner < 0 || !ch->lastTick) {
                ch->lastTick = now; ch->lastPos = ch->pos; continue;
            }
            dt = now - ch->lastTick;
            if (dt >= 100) {
                inst = (ch->pos - ch->lastPos) * 1000 / (LONGLONG)dt;
                if (inst < 0) inst = 0;
                ch->speed = ch->speed
                    ? (ch->speed * DL_SPEED_OLD + inst * DL_SPEED_NEW) / 10
                    : inst;
                ch->lastTick = now;
                ch->lastPos = ch->pos;
            }
        }
        LeaveCriticalSection(&g_lock);
        if (now > lastT) {
            LONGLONG d = done - last;
            if (d < 0) d = 0;
            t->speed = (int)((d * 1000) / (LONGLONG)(now - lastT));
        }
        last = done; lastT = now;
        t->permille = (total > 0 && done > 0)
            ? (int)((done * 1000) / total) : 0;
        if (t->permille > 1000) t->permille = 1000;
        if (t->progress) t->progress(t->pctx, done, total, threads);
    }
    return 0;
}

static int attempt(DlTask *t, const char *url, int allowMulti)
{
    LONGLONG total = 0;
    int rangeOK = 0, r;
    DWORD code = 0;
    EnterCriticalSection(&g_lock);
    t->done = 0; t->permille = 0; t->speed = 0;
    strncpy(t->curSrc, url, DL_URL_CHARS - 1);
    t->curSrc[DL_URL_CHARS - 1] = 0;
    LeaveCriticalSection(&g_lock);
    if (!probe(t, url, &total, &rangeOK, &code)) return CH_NEXT;
    EnterCriticalSection(&g_lock);
    t->total = total; t->done = 0; t->permille = 0; t->speed = 0;
    LeaveCriticalSection(&g_lock);
    if (code >= 400) return CH_NEXT;
    if (allowMulti && rangeOK && total >= DL_MIN_SPLIT && !host_no_multi(url)) {
        r = run_multi(t, url, total);
        if (r == CH_OK) return CH_OK;
        if (r == CH_SINGLE) {
            EnterCriticalSection(&g_lock);
            t->done = 0; t->permille = 0;
            LeaveCriticalSection(&g_lock);
            return run_single(t, url) ? CH_OK : CH_NEXT;
        }
        return CH_NEXT;
    }
    return run_single(t, url) ? CH_OK : CH_NEXT;
}

/* ---------------- 公共接口 ---------------- */
void dl_engine_init(void)
{
    WCHAR path[MAX_PATH];
    char hdr[160];
    SYSTEMTIME st;
    HANDLE h;
    DWORD wr = 0;
    if (g_inited) return;
    InitializeCriticalSection(&g_lock);
    InitializeCriticalSection(&g_logLock);
    ZeroMemory(g_tasks, sizeof(g_tasks));
    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_inited = 1;
    GetLocalTime(&st);
    _snprintf(hdr, sizeof(hdr),
              "[Qisland 下载日志] v%s %02u-%02u %02u:%02u:%02u\r\n",
              QI_VERSION_STR, (unsigned)st.wMonth, (unsigned)st.wDay,
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    hdr[sizeof(hdr) - 1] = 0;
    if (GetTempPathW(MAX_PATH, path)) {
        wcscat(path, DL_LOG_FILE);
        h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            WriteFile(h, hdr, (DWORD)strlen(hdr), &wr, NULL);
            CloseHandle(h);
        }
    }
    {
        const curl_version_info_data *v = curl_version_info(CURLVERSION_NOW);
        dl_log_line("[引擎] libcurl %s | SSL 后端=%s",
                    v && v->version ? v->version : "?",
                    v && v->ssl_version ? v->ssl_version : "?");
    }
    log_schannel_tls12();
}

void dl_engine_shutdown(void)
{
    int i;
    if (!g_inited) return;
    SET(&g_shutdown, 1);
    for (i = 0; i < DL_MAX_TASKS; i++) SET(&g_tasks[i].cancel, 1);
}

static DlTask *new_task(void)
{
    int i, oldest = 0;
    DWORD best = 0xFFFFFFFFu;
    for (i = 0; i < DL_MAX_TASKS; i++) {
        if (g_tasks[i].state != DL_ST_RUN) {
            ZeroMemory(&g_tasks[i], sizeof(g_tasks[i]));
            g_tasks[i].id = g_nextId++;
            g_tasks[i].state = DL_ST_RUN;
            return &g_tasks[i];
        }
    }
    for (i = 0; i < DL_MAX_TASKS; i++) {
        DWORD id = (DWORD)g_tasks[i].id;
        if (id < best) { best = id; oldest = i; }
    }
    ZeroMemory(&g_tasks[oldest], sizeof(g_tasks[oldest]));
    g_tasks[oldest].id = g_nextId++;
    g_tasks[oldest].state = DL_ST_RUN;
    return &g_tasks[oldest];
}

/* 失败时把原始数据写到临时目录，界面通知之外留一份可查记录 */
static void log_error(DlTask *t)
{
    WCHAR path[MAX_PATH];
    char head[DL_LABEL_CHARS * 4];
    char body[DL_ERR_CHARS + 512];
    HANDLE h;
    DWORD wr = 0;
    if (!GetTempPathW(MAX_PATH, path)) return;
    wcscat(path, L"Qisland_dl_error.txt");
    WideCharToMultiByte(CP_UTF8, 0, t->label, -1, head, sizeof(head), NULL, NULL);
    head[sizeof(head) - 1] = 0;
    _snprintf(body, sizeof(body), "[任务] %s\n[源] %s\n[URL] %s\n%s\n",
              head, t->source, t->curSrc,
              t->err[0] ? t->err : "[响应] 引擎未返回错误文本");
    body[sizeof(body) - 1] = 0;
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, body, (DWORD)strlen(body), &wr, NULL);
    CloseHandle(h);
}

int dl_fetch(const char *const *urls, int nsrc, const WCHAR *dst,
             int kind, int validate, const WCHAR *label,
             volatile LONG *abort, DlProgress progress, void *pctx,
             char *err, int errcap)
{
    DlTask *t;
    HANDLE mon;
    char uLabel[DL_LABEL_CHARS * 4], uDst[MAX_PATH * 4];
    int i, ok = 0;
    if (!g_inited || !urls || nsrc < 1 || !dst || !dst[0]) return 0;
    if (nsrc > DL_MAX_SOURCES) nsrc = DL_MAX_SOURCES;
    EnterCriticalSection(&g_lock);
    t = new_task();
    t->kind = kind; t->validate = validate;
    wcsncpy(t->label, label ? label : L"下载", DL_LABEL_CHARS - 1);
    t->label[DL_LABEL_CHARS - 1] = 0;
    wcsncpy(t->dst, dst, MAX_PATH - 1);
    t->dst[MAX_PATH - 1] = 0;
    t->nsrc = nsrc;
    for (i = 0; i < nsrc; i++) {
        strncpy(t->src[i], urls[i], DL_URL_CHARS - 1);
        t->src[i][DL_URL_CHARS - 1] = 0;
    }
    t->extAbort = abort;
    t->progress = progress;
    t->pctx = pctx;
    SET(&t->monitorRun, 1);
    LeaveCriticalSection(&g_lock);
    w2u(t->label, uLabel, sizeof(uLabel));
    w2u(t->dst, uDst, sizeof(uDst));
    dl_log_line("[任务开始] %s | 类型=%d | 源=%d | 目标=%s",
                uLabel, kind, nsrc, uDst);
    mon = CreateThread(NULL, 0, monitor, t, 0, NULL);

    for (i = 0; i < nsrc; i++) {
        if (cancelled(t)) break;
        dl_log_line("[源 %d/%d] %s -> 开始", i + 1, nsrc, t->src[i]);
        if (attempt(t, t->src[i], 1) == CH_OK) { ok = 1; break; }
        dl_log_line("[源 %d/%d] %s -> 失败，换下一个",
                    i + 1, nsrc, t->src[i]);
    }
    SET(&t->monitorRun, 0);
    if (mon) { WaitForSingleObject(mon, 2000); CloseHandle(mon); }
    EnterCriticalSection(&g_lock);
    t->state = cancelled(t) ? DL_ST_CANCEL : (ok ? DL_ST_OK : DL_ST_FAIL);
    SET(&t->threads, 0);
    if (ok) { t->done = t->total; t->permille = 1000; }
    {
        char host[128];
        short_host(host, sizeof(host), t->curSrc);
        strncpy(t->source, host, DL_URL_CHARS - 1);
        t->source[DL_URL_CHARS - 1] = 0;
    }
    LeaveCriticalSection(&g_lock);
    if (err && errcap > 0) {
        strncpy(err, t->err, errcap - 1);
        err[errcap - 1] = 0;
    }
    if (!ok && !cancelled(t)) log_error(t);
    dl_log_line("[任务结束] %s | 结果=%s | %I64d/%I64d 字节 | 源=%s | URL=%s",
                uLabel, cancelled(t) ? "取消" : (ok ? "成功" : "失败"),
                t->done, t->total, t->source, t->curSrc);
    return ok;
}

int dl_snapshot(DlView *out, int cap)
{
    int i, n = 0;
    if (!g_inited || !out) return 0;
    EnterCriticalSection(&g_lock);
    for (i = 0; i < DL_MAX_TASKS && n < cap; i++) {
        DlTask *t = &g_tasks[i];
        if (t->id == 0) continue;
        out[n].id = t->id;
        out[n].kind = t->kind;
        out[n].state = t->state;
        wcsncpy(out[n].label, t->label, DL_LABEL_CHARS - 1);
        out[n].label[DL_LABEL_CHARS - 1] = 0;
        wcsncpy(out[n].dst, t->dst, MAX_PATH - 1);
        out[n].dst[MAX_PATH - 1] = 0;
        strncpy(out[n].source, t->source, DL_URL_CHARS - 1);
        out[n].source[DL_URL_CHARS - 1] = 0;
        out[n].total = t->total;
        out[n].done = t->done;
        out[n].permille = t->permille;
        out[n].threads = (int)t->threads;
        out[n].speed = t->speed;
        n++;
    }
    LeaveCriticalSection(&g_lock);
    return n;
}

int dl_busy(void)
{
    int i, r = 0;
    if (!g_inited) return 0;
    EnterCriticalSection(&g_lock);
    for (i = 0; i < DL_MAX_TASKS; i++)
        if (g_tasks[i].state == DL_ST_RUN) r = 1;
    LeaveCriticalSection(&g_lock);
    return r;
}

void dl_cancel(int id)
{
    int i;
    if (!g_inited) return;
    EnterCriticalSection(&g_lock);
    for (i = 0; i < DL_MAX_TASKS; i++)
        if (g_tasks[i].id == id) SET(&g_tasks[i].cancel, 1);
    LeaveCriticalSection(&g_lock);
}

void dl_clear_finished(void)
{
    int i;
    if (!g_inited) return;
    EnterCriticalSection(&g_lock);
    for (i = 0; i < DL_MAX_TASKS; i++)
        if (g_tasks[i].state != DL_ST_RUN) ZeroMemory(&g_tasks[i], sizeof(g_tasks[i]));
    LeaveCriticalSection(&g_lock);
}
