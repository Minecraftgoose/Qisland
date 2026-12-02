/* qrscan.c — 抓屏交给 quirc 识别多个二维码，选中后打开或复制 */
#include "qrscan.h"
#include "app.h"
#include "canvas.h"
#include "font.h"
#include "glow.h"
#include "icons.h"
#include "clip.h"
#include "notify.h"
#include "qrmark.h"
#include "qrrescue.h"
#include "vendor/quirc.h"

#define QRS_MAX_PIXELS   20000000
#define QRS_SETTLE_MS    90
#define QRS_RETRY_THRESH 128

typedef HRESULT (WINAPI *PFN_DWMFLUSH)(void);

/* 整窗透明提交后强制桌面合成，BitBlt 才拿得到没有岛的新帧 */
static void flush_desktop(void)
{
    HMODULE m = GetModuleHandleW(L"dwmapi.dll");
    PFN_DWMFLUSH f;
    if (!m) {
        m = LoadLibraryW(L"dwmapi.dll");
        if (!m) return;
    }
    f = (PFN_DWMFLUSH)(void *)GetProcAddress(m, "DwmFlush");
    if (f) f();
}

/* 同步把画布清空成全透明帧，窗口位置不变且立即生效 */
static void blank_canvas(App *a)
{
    Canvas *c = &a->canvas;
    if (!c->outBits || c->W <= 0 || c->dibH <= 0) return;
    ZeroMemory(c->outBits, (size_t)c->W * (size_t)c->dibH * 4);
    canvas_present(c, a->hwnd);
}

/* 工作线程只填这份独立内存，主线程收到完成消息后接管 */
typedef struct {
    QrsItem items[QRS_MAX];
    int count, total;
} QrsResult;

typedef struct { HWND hwnd; } QrsJob;

/* URL 只认 http/https，大小写不敏感 */
static int prefix_ci(const WCHAR *s, const WCHAR *p)
{
    while (*p) {
        WCHAR a = *s++, b = *p++;
        if (a >= L'A' && a <= L'Z') a = (WCHAR)(a + 32);
        if (b >= L'A' && b <= L'Z') b = (WCHAR)(b + 32);
        if (!a || a != b) return 0;
    }
    return 1;
}

static int is_url(const WCHAR *s)
{
    const WCHAR *p = s;
    if (!prefix_ci(s, L"http://") && !prefix_ci(s, L"https://")) return 0;
    while (*p) {
        WCHAR ch = *p++;
        if (ch <= 0x20 || ch == L'"' || ch == L'\'' ||
            ch == L'<' || ch == L'>') return 0;
    }
    return 1;
}

/* 控制字符换成空格并去首尾空格，URL 交给 ShellExecuteW 前先过这一遍 */
static void sanitize(WCHAR *s)
{
    int i, len = (int)wcslen(s), st = 0, ed = len;
    for (i = 0; i < len; i++)
        if (s[i] < 0x20) s[i] = L' ';
    while (st < ed && s[st] == L' ') st++;
    while (ed > st && s[ed - 1] == L' ') ed--;
    if (st > 0) memmove(s, s + st, (size_t)(ed - st) * sizeof(WCHAR));
    s[ed - st] = 0;
}

static void payload_wide(const struct quirc_data *d, WCHAR *out, int cap)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                (const char *)d->payload, d->payload_len,
                                out, cap - 1);
    if (n <= 0)
        n = MultiByteToWideChar(CP_ACP, 0, (const char *)d->payload,
                                d->payload_len, out, cap - 1);
    if (n < 0) n = 0;
    out[n] = 0;
}

static void place_label(QrsItem *it, int vx, int vy, int W, int H)
{
    double rx = W > 0 ? (double)(it->cx - vx) / (double)W : 0.5;
    double ry = H > 0 ? (double)(it->cy - vy) / (double)H : 0.5;
    const WCHAR *h = rx < 0.34 ? L"左" : (rx > 0.66 ? L"右" : L"中");
    const WCHAR *v = ry < 0.34 ? L"上" : (ry > 0.66 ? L"下" : L"中");

    if (!wcscmp(h, L"中") && !wcscmp(v, L"中")) wcscpy(it->label, L"中央");
    else _snwprintf(it->label, QRS_LABEL_MAX, L"%s%s", v, h);
    it->label[QRS_LABEL_MAX - 1] = 0;
}

/* 四角平均给列表与蓝圆定位，正文统一转宽字符 */
static void fill_item(QrsItem *it, const struct quirc_data *data,
                      const struct quirc_point corners[4],
                      int vx, int vy, int W, int H)
{
    int j;
    it->cx = 0; it->cy = 0;
    for (j = 0; j < 4; j++) {
        it->cx += corners[j].x;
        it->cy += corners[j].y;
    }
    it->cx = vx + it->cx / 4;
    it->cy = vy + it->cy / 4;
    place_label(it, vx, vy, W, H);
    payload_wide(data, it->text, QRS_TEXT_MAX);
    sanitize(it->text);
    it->len = (int)wcslen(it->text);
    it->isUrl = is_url(it->text);
}

/* 虚拟屏幕 → 32bpp top-down DIB → 8 位灰度；失败返回 NULL */
static uint8_t *capture_gray(int *outW, int *outH, int *vx, int *vy)
{
    int x, y, W, H, i, n;
    HDC scr, mem;
    BITMAPINFO bi;
    void *bits = NULL;
    HBITMAP bmp, old;
    DWORD *px;
    uint8_t *gray;
    BOOL ok;

    x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    W = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    H = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (W <= 0 || H <= 0) {
        x = 0; y = 0;
        W = GetSystemMetrics(SM_CXSCREEN);
        H = GetSystemMetrics(SM_CYSCREEN);
    }
    if (W <= 0 || H <= 0 || (double)W * (double)H > QRS_MAX_PIXELS) return NULL;

    scr = GetDC(NULL);
    if (!scr) return NULL;
    mem = CreateCompatibleDC(scr);
    if (!mem) { ReleaseDC(NULL, scr); return NULL; }

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem); ReleaseDC(NULL, scr);
        return NULL;
    }
    old = (HBITMAP)SelectObject(mem, bmp);
    ok = BitBlt(mem, 0, 0, W, H, scr, x, y, SRCCOPY);
    SelectObject(mem, old);

    gray = NULL;
    if (ok) gray = (uint8_t *)malloc((size_t)W * (size_t)H);
    if (gray) {
        px = (DWORD *)bits;
        n = W * H;
        for (i = 0; i < n; i++) {
            DWORD c = px[i];
            int b = (int)(c & 0xff);
            int g = (int)((c >> 8) & 0xff);
            int r = (int)((c >> 16) & 0xff);
            gray[i] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
        }
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, scr);
    if (!gray) return NULL;

    *outW = W; *outH = H; *vx = x; *vy = y;
    return gray;
}

void qrs_init(QrScan *q)
{
    ZeroMemory(q, sizeof(*q));
    q->hoverRow = -1;
    q->selected = -1;
}

void qrs_shutdown(QrScan *q) { (void)q; }

/* 灰度图交给 quirc，把能解码的码按位置写进结果 */
static void qrs_collect(QrsResult *res, uint8_t *gray, int W, int H, int vx, int vy,
                        int threshold)
{
    int bw, bh, n, i;
    struct quirc *qr;
    uint8_t *img;

    qr = quirc_new();
    if (!qr) return;
    if (quirc_resize(qr, W, H) < 0) { quirc_destroy(qr); return; }
    img = quirc_begin(qr, &bw, &bh);
    if (!img || bw != W || bh != H) { quirc_destroy(qr); return; }
    if (threshold > 0) {
        size_t k, total = (size_t)W * (size_t)H;
        for (k = 0; k < total; k++)
            img[k] = (uint8_t)(gray[k] < threshold ? 0 : 255);
    } else {
        memcpy(img, gray, (size_t)W * (size_t)H);
    }
    quirc_end(qr);

    n = quirc_count(qr);
    res->total = n;
    for (i = 0; i < n && res->count < QRS_MAX; i++) {
        struct quirc_code code;
        struct quirc_data data;
        quirc_decode_error_t err;

        quirc_extract(qr, i, &code);
        err = quirc_decode(&code, &data);
        if (err != QUIRC_SUCCESS) {
            quirc_flip(&code);
            err = quirc_decode(&code, &data);
        }
        /* 多码并排时 finder 会拼出跨码的假网格，解码必然失败，不进选择列表 */
        if (err != QUIRC_SUCCESS) continue;

        fill_item(&res->items[res->count], &data, code.corners,
                  vx, vy, W, H);
        res->count++;
    }

    /* 一个都没解出时，重采样救回圆点码或圆角定位角 */
    if (res->count == 0 && n > 0) {
        int budget = 3000;
        for (i = 0; i < n && res->count < QRS_MAX && budget > 0; i++) {
            struct quirc_data rd;
            struct quirc_point rc[4];
            int rs = 0;
            if (!qrs_rescue_grid(qr, i, gray, W, H, threshold,
                                 &rd, rc, &rs, &budget)) continue;
            (void)rs;
            fill_item(&res->items[res->count], &rd, rc, vx, vy, W, H);
            res->count++;
        }
    }
    quirc_destroy(qr);
}

static DWORD WINAPI qrs_thread(LPVOID arg)
{
    QrsJob *job = (QrsJob *)arg;
    QrsResult *res;
    uint8_t *gray;
    int W, H, vx, vy;
    HWND hwnd = job->hwnd;

    free(job);
    res = (QrsResult *)calloc(1, sizeof(*res));
    if (!res) return 0;
    flush_desktop();
    Sleep(QRS_SETTLE_MS);
    flush_desktop();
    gray = capture_gray(&W, &H, &vx, &vy);
    if (gray) {
        qrs_collect(res, gray, W, H, vx, vy, 0);
        if (res->count == 0)
            qrs_collect(res, gray, W, H, vx, vy, QRS_RETRY_THRESH);
        free(gray);
    }
    if (!PostMessageW(hwnd, WM_APP_QRS_DONE, 0, (LPARAM)res)) free(res);
    return 0;
}

void qrs_start(QrScan *q, App *a)
{
    QrsJob *job;
    HANDLE th;

    if (q->busy) return;
    qrmark_hide();
    job = (QrsJob *)calloc(1, sizeof(*job));
    if (!job) return;
    job->hwnd = a->hwnd;

    q->savedExpanded = a->anim.expanded;
    q->savedExp = a->anim.exp;
    /* 直接落到胶囊，不走弹簧，抓屏时岛不再盖住二维码 */
    a->anim.expanded = 0;
    a->anim.exp = 0.0;
    a->anim.expV = 0.0;
    ui_render(a);
    blank_canvas(a);
    q->busy = 1;
    q->capturing = 1;

    th = CreateThread(NULL, 0, qrs_thread, job, 0, NULL);
    if (!th) {
        free(job);
        a->anim.expanded = q->savedExpanded;
        a->anim.exp = q->savedExpanded ? 1.0 : 0.0;
        a->anim.expV = 0.0;
        q->busy = 0;
        q->capturing = 0;
        ui_render(a);
        return;
    }
    CloseHandle(th);
}

void qrs_on_done(QrScan *q, App *a, LPARAM lp)
{
    QrsResult *res = (QrsResult *)lp;
    if (!res) return;
    q->scans++;
    q->count = 0; q->total = res->total; q->top = 0;
    q->selected = -1; q->hoverRow = -1;
    if (res->count > 0)
        memcpy(q->items, res->items,
               (size_t)res->count * sizeof(q->items[0]));
    q->count = res->count;
    free(res);

    a->anim.expanded = q->savedExpanded;
    a->anim.exp = q->savedExpanded ? 1.0 : 0.0;
    a->anim.expV = 0.0;
    q->capturing = 0;
    q->busy = 0;
    ui_render(a);
    a->dirty = 1;
}

/* 列表几何与显示行同源，绘制、命中、滚轮共用 */
static void qrs_layout(QrScan *q, App *a, const QrsBoxes *b)
{
    FontSet *f = &a->fonts;
    int i;

    q->px = qs_iclamp((int)(b->list.h * QRS_FONT_RATIO),
                      QRS_FONT_MIN, QRS_FONT_MAX);
    q->lineH = (int)(q->px * QRS_LINE_GAP + 0.5);
    if (q->lineH < 10) q->lineH = 10;
    q->visRows = (int)((b->list.h - 2.0 * QRS_PAD) / (double)q->lineH);
    if (q->visRows < 1) q->visRows = 1;
    if (q->visRows > QRS_MAX) q->visRows = QRS_MAX;
    q->areaX = b->list.x + QRS_PAD;
    q->areaY = b->list.y + QRS_PAD;
    q->areaW = b->list.w - 2.0 * QRS_PAD;
    q->areaH = b->list.h - 2.0 * QRS_PAD;

    for (i = 0; i < q->count; i++) {
        QrsItem *it = &q->items[i];
        WCHAR tmp[QRS_TEXT_MAX + QRS_LABEL_MAX + 24];
        int len, room, lo, hi, best, ell;

        _snwprintf(tmp, QRS_TEXT_MAX + QRS_LABEL_MAX + 24,
                   it->isUrl ? L"%s · 网址 · %s" : L"%s · %s",
                   it->label, it->text);
        len = (int)wcslen(tmp);
        if (len > QRS_LINE_MAX - 1) { tmp[QRS_LINE_MAX - 1] = 0; len = QRS_LINE_MAX - 1; }
        room = (int)q->areaW - 12;
        if (room < 40) room = 40;
        if (font_measure(f, tmp, len, q->px, 3) <= room) {
            memcpy(it->line, tmp, (size_t)len * sizeof(WCHAR));
            it->line[len] = 0;
        } else {
            ell = font_measure(f, L"\x2026", 1, q->px, 3);
            lo = 0; hi = len; best = 0;
            while (lo <= hi) {
                int mid = (lo + hi) / 2;
                if (font_measure(f, tmp, mid, q->px, 3) <= room - ell) {
                    best = mid; lo = mid + 1;
                } else hi = mid - 1;
            }
            if (best > QRS_LINE_MAX - 2) best = QRS_LINE_MAX - 2;
            memcpy(it->line, tmp, (size_t)best * sizeof(WCHAR));
            it->line[best] = L'\x2026';
            it->line[best + 1] = 0;
        }
    }
}

int qrs_hover_row(QrScan *q, App *a, const QrsBoxes *b, int x, int y)
{
    int row = -1;
    qrs_layout(q, a, b);
    if (x >= b->list.x && x < b->list.x + b->list.w &&
        y >= b->list.y && y < b->list.y + b->list.h && q->lineH > 0) {
        row = (int)((y - q->areaY - QRS_PAD) / (double)q->lineH);
        if (row < 0 || row >= q->visRows || q->top + row >= q->count) row = -1;
    }
    q->hoverRow = row;
    return row;
}

void qrs_scroll(QrScan *q, int rows)
{
    int maxTop = q->count - q->visRows;
    if (maxTop < 0) maxTop = 0;
    q->top = qs_iclamp(q->top + rows, 0, maxTop);
}

void qrs_pick(QrScan *q, App *a, int idx)
{
    if (idx < 0 || idx >= q->count) return;
    q->selected = idx;
    if (q->items[idx].isUrl)
        ShellExecuteW(NULL, L"open", q->items[idx].text, NULL, NULL,
                      SW_SHOWNORMAL);
    else {
        clip_set_clipboard(&a->clip, a, q->items[idx].text, q->items[idx].len);
        notify_show_fa(&a->notify, a, FA_CLIPBOARD, L"二维码",
                       L"内容已复制到剪贴板", 5000);
    }
    a->dirty = 1;
}

void qrs_click(QrScan *q, App *a, const QrsBoxes *b, int x, int y)
{
    int row, idx;
    row = qrs_hover_row(q, a, b, x, y);
    if (row < 0) return;
    idx = q->top + row;
    if (idx < 0 || idx >= q->count) return;
    qrs_pick(q, a, idx);
}

void qrs_draw(QrScan *q, App *a, const QrsBoxes *b, double k)
{
    Canvas *c = &a->canvas;
    FontSet *f = &a->fonts;
    WCHAR status[64];
    const WCHAR *st;
    int titlePx = qs_iclamp((int)(b->title.h * 0.34), QRS_TITLE_MIN, QRS_TITLE_MAX);
    int btnPx   = qs_iclamp((int)(b->btn.h * 0.42), QRS_BTN_MIN, QRS_BTN_MAX);
    int statPx  = qs_iclamp((int)(b->status.h * 0.30), QRS_STATUS_MIN, QRS_STATUS_MAX);
    int r, end, idx;
    double trackX, trackY, trackH, thumbH, thumbY, maxS;

    qrs_layout(q, a, b);

    font_draw_label(f, c, L"扫描屏幕二维码", titlePx,
                    b->title.x, b->title.y + b->title.h * 0.5, 0,
                    INK_R, INK_G, INK_B, k);

    {
        int gr, gg, gb;
        ctl_glow_tint(UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, &gr, &gg, &gb);
        ctl_glow_roundbox(c, b->btn.x, b->btn.y, b->btn.w, b->btn.h,
                          b->btn.h * 0.5,
                          CTL_GLOW_AMP * k * (q->busy ? 0.45 : 0.85),
                          gr, gg, gb);
    }
    canvas_round(c, b->btn.x, b->btn.y, b->btn.w, b->btn.h,
                 b->btn.h * 0.5, UPD_BTN_R, UPD_BTN_G, UPD_BTN_B,
                 k * (q->busy ? 0.45 : 0.85));
    font_draw_label(f, c, q->busy ? L"扫描中…" : L"扫描屏幕", btnPx,
                    b->btn.x + b->btn.w * 0.5, b->btn.y + b->btn.h * 0.5, 1,
                    INK_R, INK_G, INK_B, k);

    if (q->busy) st = L"正在扫描屏幕…";
    else if (!q->scans) st = L"点击按钮扫描屏幕上的二维码";
    else if (!q->total) st = L"未识别到二维码";
    else if (!q->count) {
        _snwprintf(status, 64, L"识别到 %d 个，均无法解码", q->total);
        status[63] = 0;
        st = status;
    } else if (q->count < q->total) {
        _snwprintf(status, 64, L"识别到 %d 个，%d 个可读取，点选一个",
                   q->total, q->count);
        status[63] = 0;
        st = status;
    } else {
        _snwprintf(status, 64, L"识别到 %d 个，点选一个", q->count);
        status[63] = 0;
        st = status;
    }
    font_draw_label(f, c, st, statPx,
                    b->status.x, b->status.y + b->status.h * 0.5, 0,
                    DIM_R, DIM_G, DIM_B, k * 0.95);

    if (!q->count) {
        if (q->scans && font_fa_ok(f))
            font_draw_icon(f, c, FA_CLIPBOARD,
                           qs_iclamp((int)(q->px * 1.1), QS_PX(18), QS_PX(30)),
                           (double)a->canvas.W * 0.5,
                           b->list.y + b->list.h * 0.5, 1,
                           DIM_R, DIM_G, DIM_B, k * 0.40);
        return;
    }

    canvas_set_clip(c, (int)(b->list.x + 2.0), (int)q->areaY,
                    (int)(b->list.x + b->list.w - QRS_PAD),
                    (int)(b->list.y + b->list.h - QRS_PAD));
    end = q->top + q->visRows;
    if (end > q->count) end = q->count;
    for (r = 0; q->top + r < end; r++) {
        idx = q->top + r;
        double yy = q->areaY + r * q->lineH;
        int lit = (idx == q->selected);
        int hov = (r == q->hoverRow);
        if (lit || hov)
            canvas_round(c, q->areaX - 3.0, yy + 2.0,
                         q->areaW - 4.0, (double)q->lineH - 4.0, 5.0,
                         HOVER_BG_R, HOVER_BG_G, HOVER_BG_B,
                         k * (lit ? 0.80 : 0.45));
        font_draw_note(f, c, q->items[idx].line, q->px,
                       q->areaX, yy + q->lineH * 0.5, 0,
                       q->items[idx].isUrl ? ACCENT_R : INK_R,
                       q->items[idx].isUrl ? ACCENT_G : INK_G,
                       q->items[idx].isUrl ? ACCENT_B : INK_B,
                       k * 0.94);
    }
    canvas_reset_clip(c);

    maxS = q->count - q->visRows;
    if (maxS <= 0) return;
    trackX = b->list.x + b->list.w - QRS_PAD - 2.0;
    trackY = q->areaY + 2.0;
    trackH = q->areaH - 4.0;
    thumbH = qs_clamp(trackH * (double)q->visRows / (double)q->count,
                      16.0, 46.0);
    if (thumbH > trackH) thumbH = trackH;
    thumbY = trackY + (trackH - thumbH) *
             ((double)q->top / (double)maxS);
    canvas_round(c, trackX - 0.5, thumbY, 3.0, thumbH, 1.5,
                 NOTE_THUMB_R, NOTE_THUMB_G, NOTE_THUMB_B, k * 0.55);
}
