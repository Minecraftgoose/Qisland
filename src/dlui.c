/* dlui.c — 多线程下载器中岛：URL / 保存位置 / 进度按钮 / 全局任务列表 */
#include "dlui.h"
#include "app.h"
#include "config.h"
#include "ui.h"
#include "cards.h"
#include "canvas.h"
#include "font.h"
#include "icons.h"
#include "notify.h"
#include "dl_engine.h"

#include <commdlg.h>
#include <shlobj.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdio.h>

#define DLUI_PAD      8.0
#define DLUI_ROW_GAP  1.65

typedef struct {
    HWND  hwnd;
    char  url[DLUI_TEXT_MAX];
    WCHAR dst[MAX_PATH];
    WCHAR label[DL_LABEL_CHARS];
    volatile LONG abort;
} DlJob;

static void mark(App *a) { a->dirty = 1; }
static int prefix_w(const WCHAR *s, const WCHAR *p);

static int on_dl_page(const App *a)
{
    return cards_draw(a->ui.view) == DRAW_DL;
}

/* ---------------------------------------------------------------- 单行编辑 */
static WCHAR *field(DlUi *d, int *len)
{
    if (d->focus == 1) { *len = d->urlLen; return d->url; }
    *len = d->pathLen;
    return d->path;
}

static void set_len(DlUi *d, int n)
{
    if (d->focus == 1) { d->urlLen = n; d->url[n] = 0; }
    else { d->pathLen = n; d->path[n] = 0; }
}

static void insert(DlUi *d, const WCHAR *s, int n)
{
    WCHAR *f;
    int len, i, cap;
    if (n <= 0 || d->focus == 0) return;
    f = field(d, &len);
    cap = DLUI_TEXT_MAX - 1;
    if (len + n > cap) n = cap - len;
    if (n <= 0) return;
    for (i = len; i >= d->caret; i--) f[i + n] = f[i];
    for (i = 0; i < n; i++) f[d->caret + i] = (s[i] == L'\r' || s[i] == L'\n') ? L' ' : s[i];
    d->caret += n;
    set_len(d, len + n);
}

static void backspace(DlUi *d)
{
    WCHAR *f;
    int len, i;
    if (d->focus == 0 || d->caret <= 0) return;
    f = field(d, &len);
    for (i = d->caret - 1; i < len - 1; i++) f[i] = f[i + 1];
    d->caret--;
    set_len(d, len - 1);
}

static void del(DlUi *d)
{
    WCHAR *f;
    int len, i;
    if (d->focus == 0) return;
    f = field(d, &len);
    if (d->caret >= len) return;
    for (i = d->caret; i < len - 1; i++) f[i] = f[i + 1];
    set_len(d, len - 1);
}

static void paste(DlUi *d, App *a)
{
    HGLOBAL h;
    WCHAR *p;
    (void)a;
    if (!OpenClipboard(NULL)) return;
    h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        p = (WCHAR *)GlobalLock(h);
        if (p) { insert(d, p, (int)wcslen(p)); GlobalUnlock(h); }
    }
    CloseClipboard();
}

static int edit_px(const App *a, const DlBoxes *b)
{
    return qs_iclamp((int)(b->urlEdit.h * 0.36), QS_PX(13), QS_PX(21));
}

static void caret_xy(DlUi *d, App *a, const DlBoxes *b, int *cx, int *cy)
{
    DlBoxR e;
    WCHAR *s;
    int n, px, full, avail, sx, use;
    if (d->focus == 0) { *cx = 0; *cy = 0; return; }
    e = (d->focus == 1) ? b->urlEdit : b->pathEdit;
    s = (d->focus == 1) ? d->url : d->path;
    n = (d->focus == 1) ? d->urlLen : d->pathLen;
    px = edit_px(a, b);
    use = d->caret < n ? d->caret : n;
    full = font_measure(&a->fonts, s, n, px, 3);
    avail = (int)e.w - 16;
    sx = full > avail ? full - avail : 0;
    *cx = (int)(e.x + DLUI_PAD + font_measure(&a->fonts, s, use, px, 3) - sx);
    *cy = (int)(e.y + e.h * 0.5);
}

static void ime_pos(DlUi *d, App *a, const DlBoxes *b)
{
    HIMC himc;
    DlBoxes boxes;
    POINT pt;
    int x, y;
    if (!a->hwnd) return;
    if (!b) { ui_dl_boxes(a, &boxes); b = &boxes; }
    caret_xy(d, a, b, &x, &y);
    pt.x = x; pt.y = y;
    ClientToScreen(a->hwnd, &pt);
    himc = ImmGetContext(a->hwnd);
    if (himc) {
        COMPOSITIONFORM cf;
        CANDIDATEFORM cd;
        ZeroMemory(&cf, sizeof(cf));
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos = pt;
        ImmSetCompositionWindow(himc, &cf);
        ZeroMemory(&cd, sizeof(cd));
        cd.dwIndex = 0;
        cd.dwStyle = CFS_CANDIDATEPOS;
        cd.ptCurrentPos = pt;
        ImmSetCandidateWindow(himc, &cd);
        ImmReleaseContext(a->hwnd, himc);
    }
}

static void activate(App *a, int on)
{
    HWND hwnd = a->hwnd;
    LONG ex;
    if (!hwnd) return;
    ex = (LONG)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (on) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (LONG_PTR)(ex & ~(LONG)WS_EX_NOACTIVATE));
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
    } else {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (LONG_PTR)(ex | WS_EX_NOACTIVATE));
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SetFocus(NULL);
    }
}

static void focus_begin(DlUi *d, App *a, int which)
{
    d->focus = which;
    d->caret = (which == 1) ? d->urlLen : d->pathLen;
    d->caretTick = GetTickCount();
    activate(a, 1);
    {
        DlBoxes b;
        ui_dl_boxes(a, &b);
        ime_pos(d, a, &b);
    }
    mark(a);
}

void dlui_blur(App *a)
{
    DlUi *d = &a->dl;
    if (!d->focus) return;
    d->focus = 0;
    activate(a, 0);
    mark(a);
}

int dlui_editing(const App *a) { return a->dl.focus != 0; }

int dlui_message(App *a, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    DlUi *d = &a->dl;
    if (!d->focus) return 0;
    switch (msg) {
    case WM_KILLFOCUS:
        d->focus = 0;
        {
            HWND h = a->hwnd;
            LONG ex;
            if (h) {
                ex = (LONG)GetWindowLongPtrW(h, GWL_EXSTYLE);
                SetWindowLongPtrW(h, GWL_EXSTYLE, (LONG_PTR)(ex | WS_EX_NOACTIVATE));
                SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }
        return 1;
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_ENDCOMPOSITION:
        ime_pos(d, a, NULL);
        return 0;
    case WM_IME_CHAR:
        return 1;
    case WM_IME_COMPOSITION: {
        HIMC himc;
        LONG bytes;
        WCHAR buf[512];
        if (!(lp & GCS_RESULTSTR)) { ime_pos(d, a, NULL); return 0; }
        himc = ImmGetContext(hwnd);
        if (!himc) return 1;
        bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, buf, sizeof(buf));
        ImmReleaseContext(hwnd, himc);
        if (bytes > 0) {
            int n = (int)bytes / (int)sizeof(WCHAR);
            if (n > 512) n = 512;
            insert(d, buf, n);
            mark(a);
            ime_pos(d, a, NULL);
        }
        return 1;
    }
    case WM_CHAR: {
        WCHAR ch = (WCHAR)wp;
        if (ch == 0x08) backspace(d);
        else if (ch == 0x0D) { dlui_click(d, a, NULL, -1, -1); return 1; }
        else if (ch == 0x1B) { dlui_blur(a); return 1; }
        else if (ch >= 0x20) insert(d, &ch, 1);
        else return 0;
        mark(a);
        ime_pos(d, a, NULL);
        return 1;
    }
    case WM_KEYDOWN: {
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        int v = (int)wp;
        WCHAR *f; int len;
        if (v == VK_ESCAPE) { dlui_blur(a); return 1; }
        if (ctrl && v == 'V') { paste(d, a); mark(a); ime_pos(d, a, NULL); return 1; }
        if (ctrl && v == 'A') { d->caret = 0; mark(a); return 1; }
        f = field(d, &len);
        (void)f;
        if (v == VK_LEFT) d->caret = qs_iclamp(d->caret - 1, 0, len);
        else if (v == VK_RIGHT) d->caret = qs_iclamp(d->caret + 1, 0, len);
        else if (v == VK_HOME) d->caret = 0;
        else if (v == VK_END) d->caret = len;
        else if (v == VK_DELETE) del(d);
        else return 0;
        mark(a);
        ime_pos(d, a, NULL);
        return 1;
    }
    default:
        return 0;
    }
}

/* ---------------------------------------------------------------- 路径与启动 */
static void default_dir(WCHAR *out, int cap)
{
    WCHAR base[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL,
                                   SHGFP_TYPE_CURRENT, base)))
        _snwprintf(out, cap, L"%s\\Downloads\\Qisland", base);
    else
        _snwprintf(out, cap, L"Qisland");
    out[cap - 1] = 0;
}

static int hexval(WCHAR c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

/* 解码后不会比原串长（%XX / + 都收敛成 1 个字符） */
static void url_decode(const WCHAR *src, WCHAR *dst)
{
    int i = 0, j = 0;
    while (src[i]) {
        if (src[i] == L'+') { dst[j++] = L' '; i++; }
        else if (src[i] == L'%' && hexval(src[i + 1]) >= 0 &&
                 hexval(src[i + 2]) >= 0) {
            dst[j++] = (WCHAR)((hexval(src[i + 1]) << 4) | hexval(src[i + 2]));
            i += 3;
        } else { dst[j++] = src[i++]; }
    }
    dst[j] = 0;
}

static int ieq(WCHAR a, WCHAR b)
{
    if (a >= L'A' && a <= L'Z') a += 32;
    if (b >= L'A' && b <= L'Z') b += 32;
    return a == b;
}

static void name_from_url(const WCHAR *url, WCHAR *out, int cap)
{
    static const WCHAR KEY[] = L"filename=";
    WCHAR *dec;
    const WCHAR *p, *last, *q, *fn;
    int i;
    size_t len = wcslen(url);

    /* 1) GitHub release 直链把真实文件名放在 rscd / response-content-disposition
          参数里（filename%3D...），URL 路径末段只是资产 UUID */
    dec = (WCHAR *)malloc((len + 1) * sizeof(WCHAR));
    if (dec) {
        url_decode(url, dec);
        fn = NULL;
        for (p = dec; *p; p++) {
            int k = 0;
            while (KEY[k] && p[k] && ieq(p[k], KEY[k])) k++;
            if (!KEY[k]) { fn = p + k; break; }
        }
        if (fn) {
            while (*fn == L' ' || *fn == L'"' || *fn == L'\'') fn++;
            for (i = 0; i < cap - 1 && fn[i]; i++) {
                WCHAR ch = fn[i];
                if (ch == L'&' || ch == L';' || ch == L'"' ||
                    ch == L'\'' || ch < 0x20) break;
                if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
                    ch == L'?' || ch == L'<' || ch == L'>' || ch == L'|') ch = L'_';
                out[i] = ch;
            }
            out[i] = 0;
            while (i > 0 && out[i - 1] == L' ') out[--i] = 0;
            if (i > 0 && wcschr(out, L'.')) { free(dec); return; }
        }
        free(dec);
    }

    /* 2) 退回 URL 路径末段 */
    last = url;
    for (p = url; *p; p++) if (*p == L'/') last = p + 1;
    q = last;
    while (*q && *q != L'?' && *q != L'#') q++;
    if (q == last) { wcscpy(out, L"download.bin"); return; }
    for (i = 0; i < cap - 1 && last + i < q; i++) {
        WCHAR ch = last[i];
        if (ch == L'\\' || ch == L':' || ch == L'*' || ch == L'?' ||
            ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') ch = L'_';
        out[i] = ch;
    }
    out[i] = 0;
    if (!wcschr(out, L'.') && i + 4 < cap) wcscat(out, L".bin");
}

static void pick_path(DlUi *d, App *a)
{
    OPENFILENAMEW of;
    WCHAR buf[MAX_PATH] = L"";
    ZeroMemory(&of, sizeof(of));
    of.lStructSize = sizeof(of);
    of.hwndOwner = a->hwnd;
    of.lpstrFile = buf;
    of.nMaxFile = MAX_PATH;
    of.lpstrFilter = L"所有文件\0*.*\0\0";
    of.lpstrTitle = L"保存位置";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (d->pathLen > 0) wcsncpy(buf, d->path, MAX_PATH - 1);
    if (GetSaveFileNameW(&of)) {
        wcsncpy(d->path, buf, DLUI_TEXT_MAX - 1);
        d->path[DLUI_TEXT_MAX - 1] = 0;
        d->pathLen = (int)wcslen(d->path);
        d->focus = 2;
        d->caret = d->pathLen;
    }
    mark(a);
}

static void tick_cb(void *ctx, LONGLONG done, LONGLONG total, int threads)
{
    (void)done; (void)total; (void)threads;
    if (ctx) PostMessageW((HWND)ctx, WM_APP_DL_TICK, 0, 0);
}

static DWORD WINAPI job_thread(LPVOID arg)
{
    DlJob *j = (DlJob *)arg;
    const char *src[1];
    char err[DL_ERR_CHARS] = "";
    int ok;
    src[0] = j->url;
    dl_log_line("[手动下载] 开始 | URL=%s", j->url);
    ok = dl_fetch(src, 1, j->dst, DL_KIND_MANUAL, DL_VAL_NONE, j->label,
                  &j->abort, tick_cb, (void *)j->hwnd, err, sizeof(err));
    dl_log_line("[手动下载] 结束 | 结果=%s | URL=%s",
                ok ? "成功" : "失败", j->url);
    PostMessageW(j->hwnd, WM_APP_DLUI_DONE, (WPARAM)ok, (LPARAM)j);
    return 0;
}

void dlui_on_done(App *a, int ok, void *job)
{
    DlJob *j = (DlJob *)job;
    if (!j) return;
    a->dl.busy = 0;
    a->dl.lastOk = ok;
    notify_show_fa(&a->notify, a, ok ? FA_CHECK : FA_BELL,
                   L"多线程下载器", ok ? L"下载完成" : L"下载失败", 6000);
    free(j);
    a->dl.job = NULL;
    mark(a);
}

static void start(DlUi *d, App *a)
{
    WCHAR dir[MAX_PATH], name[MAX_PATH];
    char url[DLUI_TEXT_MAX];
    DlJob *j;
    HANDLE th;
    if (d->busy || d->urlLen == 0) return;
    if (!prefix_w(d->url, L"http://") && !prefix_w(d->url, L"https://")) return;
    WideCharToMultiByte(CP_UTF8, 0, d->url, -1, url, sizeof(url), NULL, NULL);
    default_dir(dir, MAX_PATH);
    CreateDirectoryW(dir, NULL);
    if (d->pathLen > 0) {
        WCHAR base[MAX_PATH], leaf[MAX_PATH];
        DWORD attr;
        size_t n;
        int endsSep;
        wcsncpy(base, d->path, MAX_PATH - 1);
        base[MAX_PATH - 1] = 0;
        n = wcslen(base);
        endsSep = (n > 0 && (base[n - 1] == L'\\' || base[n - 1] == L'/'));
        attr = GetFileAttributesW(base);
        if (endsSep || (attr != INVALID_FILE_ATTRIBUTES &&
                        (attr & FILE_ATTRIBUTE_DIRECTORY))) {
            /* 「保存位置」填/选的是目录，补上从 URL 解析出的文件名，
               否则会把目录本身当成目标文件，落盘时 Win32 5 */
            name_from_url(d->url, leaf, MAX_PATH);
            _snwprintf(name, MAX_PATH, L"%s%s%s",
                       base, endsSep ? L"" : L"\\", leaf);
        } else {
            wcsncpy(name, base, MAX_PATH - 1);
        }
    } else {
        WCHAR leaf[MAX_PATH];
        name_from_url(d->url, leaf, MAX_PATH);
        _snwprintf(name, MAX_PATH, L"%s\\%s", dir, leaf);
    }
    name[MAX_PATH - 1] = 0;
    j = (DlJob *)calloc(1, sizeof(*j));
    if (!j) return;
    j->hwnd = a->hwnd;
    strncpy(j->url, url, sizeof(j->url) - 1);
    j->url[sizeof(j->url) - 1] = 0;
    wcsncpy(j->dst, name, MAX_PATH - 1);
    j->dst[MAX_PATH - 1] = 0;
    name_from_url(d->url, j->label, DL_LABEL_CHARS);
    d->busy = 1;
    d->job = j;
    th = CreateThread(NULL, 0, job_thread, j, 0, NULL);
    if (!th) {
        d->busy = 0; d->job = NULL; free(j);
        notify_show_fa(&a->notify, a, FA_BELL, L"多线程下载器", L"线程创建失败", 6000);
    } else CloseHandle(th);
    mark(a);
}

static int prefix_w(const WCHAR *s, const WCHAR *p)
{
    while (*p) {
        WCHAR a = *s++, b = *p++;
        if (a >= L'A' && a <= L'Z') a = (WCHAR)(a + 32);
        if (b >= L'A' && b <= L'Z') b = (WCHAR)(b + 32);
        if (!a || a != b) return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------- 绘制与命中 */
static int in_box(const DlBoxR *b, int x, int y)
{
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

int dlui_hit_row(DlUi *d, App *a, const DlBoxes *b, int x, int y)
{
    int row = -1;
    int px = qs_iclamp((int)(b->list.h * 0.13), QS_PX(13), QS_PX(20));
    int lineH = (int)(px * DLUI_ROW_GAP + 0.5);
    if (lineH < 12) lineH = 12;
    if (in_box(&b->list, x, y))
        row = (int)((y - b->list.y - DLUI_PAD) / (double)lineH);
    d->hoverRow = row;
    return row;
}

int dlui_hover(DlUi *d, App *a, const DlBoxes *b, int x, int y)
{
    int old = d->hoverRow, op = d->hoverPick, os = d->hoverStart;
    d->hoverPick = in_box(&b->pick, x, y);
    d->hoverStart = in_box(&b->start, x, y);
    d->hoverEdit = in_box(&b->urlEdit, x, y) || in_box(&b->pathEdit, x, y);
    (void)d->hoverEdit;
    dlui_hit_row(d, a, b, x, y);
    return (old != d->hoverRow || op != d->hoverPick || os != d->hoverStart);
}

void dlui_scroll(DlUi *d, App *a, int rows)
{
    DlView v[DL_MAX_TASKS];
    DlBoxes b;
    int n = dl_snapshot(v, DL_MAX_TASKS);
    int px, lineH, vis, maxTop;
    ui_dl_boxes(a, &b);
    px = qs_iclamp((int)(b.list.h * 0.13), QS_PX(13), QS_PX(20));
    lineH = (int)(px * DLUI_ROW_GAP + 0.5);
    if (lineH < 12) lineH = 12;
    vis = (int)((b.list.h - 2.0 * DLUI_PAD) / (double)lineH);
    if (vis < 1) vis = 1;
    if (vis > DL_MAX_TASKS) vis = DL_MAX_TASKS;
    maxTop = n - vis;
    if (maxTop < 0) maxTop = 0;
    d->scroll = qs_iclamp(d->scroll + rows, 0, maxTop);
}

void dlui_click(DlUi *d, App *a, const DlBoxes *b, int x, int y)
{
    DlBoxes boxes;
    if (!b) {
        if (x < 0) { start(d, a); return; }   /* 回车键：直接开始 */
        ui_dl_boxes(a, &boxes);
        b = &boxes;
    }
    if (in_box(&b->urlEdit, x, y)) {
        WCHAR *s = d->url;
        int px = edit_px(a, b), n = d->urlLen, lo = 0, hi = n, best = 0;
        double tx = x - b->urlEdit.x - DLUI_PAD;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (font_measure(&a->fonts, s, mid, px, 3) <= tx) { best = mid; lo = mid + 1; }
            else hi = mid - 1;
        }
        d->focus = 1; d->caret = best;
        focus_begin(d, a, 1);
        d->caret = best;
        return;
    }
    if (in_box(&b->pathEdit, x, y)) {
        WCHAR *s = d->path;
        int px = edit_px(a, b), n = d->pathLen, lo = 0, hi = n, best = 0;
        double tx = x - b->pathEdit.x - DLUI_PAD;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (font_measure(&a->fonts, s, mid, px, 3) <= tx) { best = mid; lo = mid + 1; }
            else hi = mid - 1;
        }
        d->focus = 2; d->caret = best;
        focus_begin(d, a, 2);
        d->caret = best;
        return;
    }
    if (in_box(&b->pick, x, y)) { dlui_blur(a); pick_path(d, a); return; }
    if (in_box(&b->start, x, y)) { dlui_blur(a); start(d, a); return; }
    if (in_box(&b->list, x, y)) { dlui_hit_row(d, a, b, x, y); return; }
    dlui_blur(a);
}

static void draw_edit(DlUi *d, App *a, const DlBoxes *b, const DlBoxR *e,
                      const WCHAR *s, int len, int focused, double k)
{
    Canvas *c = &a->canvas;
    FontSet *f = &a->fonts;
    int px = edit_px(a, b);
    int full = font_measure(f, s, len, px, 3);
    int avail = (int)e->w - 16;
    int sx = full > avail ? full - avail : 0;
    canvas_round(c, e->x, e->y, e->w, e->h, e->h * 0.18,
                 HOVER_BG_R, HOVER_BG_G, HOVER_BG_B,
                 k * (focused ? 0.85 : 0.55));
    canvas_set_clip(c, (int)(e->x + 2), (int)e->y,
                    (int)(e->x + e->w - 2), (int)(e->y + e->h));
    font_draw_note(f, c, s, px, e->x + DLUI_PAD - sx,
                   e->y + e->h * 0.5, 0,
                   INK_R, INK_G, INK_B, k * 0.95);
    if (focused) {
        int cx, cy;
        caret_xy(d, a, b, &cx, &cy);
        if (cx >= e->x + 2 && cx < e->x + e->w - 2 &&
            ((GetTickCount() / 500) & 1) == 0)
            canvas_round(c, (double)cx, e->y + e->h * 0.22,
                         1.5, e->h * 0.56, 0.7,
                         SET_ON_R, SET_ON_G, SET_ON_B, k * 0.95);
    }
    canvas_reset_clip(c);
}

void dlui_draw(DlUi *d, App *a, const DlBoxes *b, double k)
{
    Canvas *c = &a->canvas;
    FontSet *f = &a->fonts;
    DlView v[DL_MAX_TASKS];
    int n = dl_snapshot(v, DL_MAX_TASKS);
    int titlePx = qs_iclamp((int)(b->title.h * 0.34), QS_PX(18), QS_PX(28));
    int labelPx = qs_iclamp((int)(b->urlLabel.h * 0.40), QS_PX(13), QS_PX(20));
    int btnPx   = qs_iclamp((int)(b->start.h * 0.42), QS_PX(15), QS_PX(22));
    int rowPx   = qs_iclamp((int)(b->list.h * 0.13), QS_PX(13), QS_PX(20));
    int lineH   = (int)(rowPx * DLUI_ROW_GAP + 0.5);
    int vis, i, r, permille = 0, running = 0;
    WCHAR buf[256];

    if (!on_dl_page(a) && d->focus) dlui_blur(a);
    font_draw_label(f, c, L"多线程下载器", titlePx,
                    b->title.x, b->title.y + b->title.h * 0.5, 0,
                    INK_R, INK_G, INK_B, k);
    font_draw_label(f, c, L"下载地址", labelPx,
                    b->urlLabel.x, b->urlLabel.y + b->urlLabel.h * 0.5, 0,
                    DIM_R, DIM_G, DIM_B, k);
    font_draw_label(f, c, L"保存位置", labelPx,
                    b->pathLabel.x, b->pathLabel.y + b->pathLabel.h * 0.5, 0,
                    DIM_R, DIM_G, DIM_B, k);
    draw_edit(d, a, b, &b->urlEdit, d->url, d->urlLen, d->focus == 1, k);
    draw_edit(d, a, b, &b->pathEdit, d->path, d->pathLen, d->focus == 2, k);

    canvas_round(c, b->pick.x, b->pick.y, b->pick.w, b->pick.h,
                 b->pick.h * 0.18, HOVER_BG_R, HOVER_BG_G, HOVER_BG_B,
                 k * (d->hoverPick ? 0.95 : 0.60));
    font_draw_label(f, c, L"选择", labelPx,
                    b->pick.x + b->pick.w * 0.5, b->pick.y + b->pick.h * 0.5, 1,
                    INK_R, INK_G, INK_B, k);

    for (i = 0; i < n; i++)
        if (v[i].state == DL_ST_RUN) {
            running = 1;
            if (v[i].kind == DL_KIND_MANUAL) permille = v[i].permille;
        }
    if (running && permille == 0)
        for (i = 0; i < n; i++)
            if (v[i].state == DL_ST_RUN) permille = v[i].permille;

    canvas_round(c, b->start.x, b->start.y, b->start.w, b->start.h,
                 b->start.h * 0.5, UPD_BTN_R, UPD_BTN_G, UPD_BTN_B,
                 k * (d->busy ? 0.60 : 0.85));
    if (permille > 0) {
        double fw = b->start.w * (double)permille / 1000.0;
        double rr = fw * 0.5 < b->start.h * 0.5 ? fw * 0.5 : b->start.h * 0.5;
        canvas_round(c, b->start.x, b->start.y, fw, b->start.h, rr,
                     SET_ON_R, SET_ON_G, SET_ON_B, k * 0.95);
    }
    if (d->busy) {
        _snwprintf(buf, 256, L"下载中… %d%%", permille / 10);
        buf[255] = 0;
        font_draw_label(f, c, buf, btnPx,
                        b->start.x + b->start.w * 0.5,
                        b->start.y + b->start.h * 0.5, 1,
                        INK_R, INK_G, INK_B, k);
    } else {
        font_draw_label(f, c, L"开始下载", btnPx,
                        b->start.x + b->start.w * 0.5,
                        b->start.y + b->start.h * 0.5, 1,
                        INK_R, INK_G, INK_B, k);
    }

    if (lineH < 12) lineH = 12;
    vis = (int)((b->list.h - 2.0 * DLUI_PAD) / (double)lineH);
    if (vis < 1) vis = 1;
    if (vis > DL_MAX_TASKS) vis = DL_MAX_TASKS;
    canvas_round(c, b->list.x, b->list.y, b->list.w, b->list.h,
                 b->list.h * 0.06, HOVER_BG_R, HOVER_BG_G, HOVER_BG_B, k * 0.35);
    if (!n) {
        font_draw_label(f, c, L"暂无下载任务", rowPx,
                        b->list.x + b->list.w * 0.5,
                        b->list.y + b->list.h * 0.5, 1,
                        DIM_R, DIM_G, DIM_B, k * 0.7);
        return;
    }
    canvas_set_clip(c, (int)(b->list.x + 2), (int)(b->list.y + 2),
                    (int)(b->list.x + b->list.w - 2),
                    (int)(b->list.y + b->list.h - 2));
    for (r = 0; r < vis && d->scroll + r < n; r++) {
        DlView *t = &v[d->scroll + r];
        double yy = b->list.y + DLUI_PAD + r * lineH;
        WCHAR src[64];
        WCHAR line[256];
        const WCHAR *st;
        if (t->state == DL_ST_RUN) st = L"下载中";
        else if (t->state == DL_ST_OK) st = L"完成";
        else if (t->state == DL_ST_CANCEL) st = L"已取消";
        else st = L"失败";
        MultiByteToWideChar(CP_UTF8, 0, t->source, -1, src, 64);
        _snwprintf(line, 256, L"%s · %s · %d%% · %d KB/s · %d 线程 · %s",
                   t->label, st, t->permille / 10, t->speed / 1024,
                   t->threads, src);
        line[255] = 0;
        if (r == d->hoverRow)
            canvas_round(c, b->list.x + 3.0, yy + 1.0,
                         b->list.w - 6.0, (double)lineH - 2.0, 4.0,
                         HOVER_BG_R, HOVER_BG_G, HOVER_BG_B, k * 0.55);
        font_draw_note(f, c, line, rowPx, b->list.x + DLUI_PAD,
                       yy + lineH * 0.5, 0,
                       t->state == DL_ST_OK ? ACCENT_R : INK_R,
                       t->state == DL_ST_OK ? ACCENT_G : INK_G,
                       t->state == DL_ST_OK ? ACCENT_B : INK_B,
                       k * 0.92);
    }
    canvas_reset_clip(c);
}

void dlui_init(DlUi *d)
{
    ZeroMemory(d, sizeof(*d));
}

void dlui_shutdown(App *a)
{
    DlUi *d = &a->dl;
    if (d->job) {
        DlJob *j = (DlJob *)d->job;
        InterlockedExchange(&j->abort, 1);
    }
    dlui_blur(a);
}
