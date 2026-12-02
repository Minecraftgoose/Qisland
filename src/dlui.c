/* dlui.c — 多线程下载器中岛：URL / 保存位置 / 进度按钮 / 全局任务列表 */
#include "dlui.h"
#include "app.h"
#include "config.h"
#include "ui.h"
#include "cards.h"
#include "canvas.h"
#include "font.h"
#include "glow.h"
#include "icons.h"
#include "notify.h"
#include "dl_engine.h"

#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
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

/* 选区：[min(anchor,caret), max(...))，与便签同一套 Ctrl/Shift 习惯 */
static int has_sel(const DlUi *d)
{
    return d->anchor >= 0 && d->anchor != d->caret;
}

static void sel_range(const DlUi *d, int *s, int *e)
{
    if (d->anchor < 0) { *s = *e = d->caret; return; }
    if (d->anchor < d->caret) { *s = d->anchor; *e = d->caret; }
    else { *s = d->caret; *e = d->anchor; }
}

static void delete_sel(DlUi *d)
{
    WCHAR *f;
    int len, s, e, i;
    if (!has_sel(d) || d->focus == 0) return;
    f = field(d, &len);
    sel_range(d, &s, &e);
    for (i = e; i < len; i++) f[s + (i - e)] = f[i];
    set_len(d, len - (e - s));
    d->caret = s;
    d->anchor = -1;
}

static void copy_sel(DlUi *d, int cut)
{
    WCHAR *f;
    int len, s, e;
    HGLOBAL h;
    WCHAR *p;
    if (!has_sel(d) || d->focus == 0) return;
    f = field(d, &len);
    sel_range(d, &s, &e);
    if (OpenClipboard(NULL)) {
        h = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)(e - s + 1) * sizeof(WCHAR));
        if (h) {
            p = (WCHAR *)GlobalLock(h);
            if (p) {
                memcpy(p, f + s, (size_t)(e - s) * sizeof(WCHAR));
                p[e - s] = 0;
                GlobalUnlock(h);
                EmptyClipboard();
                if (!SetClipboardData(CF_UNICODETEXT, h))
                    GlobalFree(h);              /* 失败时所有权仍在自己 */
            } else GlobalFree(h);
        }
        CloseClipboard();
    }
    if (cut) delete_sel(d);
}

static void insert(DlUi *d, const WCHAR *s, int n)
{
    WCHAR *f;
    int len, i, cap;
    if (n <= 0 || d->focus == 0) return;
    if (has_sel(d)) delete_sel(d);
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
    if (d->focus == 0) return;
    if (has_sel(d)) { delete_sel(d); return; }
    if (d->caret <= 0) return;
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
    if (has_sel(d)) { delete_sel(d); return; }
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

/* 便签式单行输入：文字短时整行居中，超宽才退回左对齐并滚到末尾。
   left 是文字左缘（设备像素），绘制 / 光标 / 点击命中三处共用同一坐标。 */
static void edit_metrics(const DlBoxR *e, FontSet *f, const WCHAR *s,
                         int len, int px, double *left, int *sx)
{
    int full = font_measure(f, s, len, px, 3);
    int avail = (int)e->w - 16;
    int scroll = full > avail ? full - avail : 0;
    if (sx) *sx = scroll;
    if (left) *left = scroll ? (e->x + DLUI_PAD - scroll)
                             : (e->x + e->w * 0.5 - full * 0.5);
}

static void caret_xy(DlUi *d, App *a, const DlBoxes *b, int *cx, int *cy)
{
    DlBoxR e;
    WCHAR *s;
    int n, px, use;
    double left;
    if (d->focus == 0) { *cx = 0; *cy = 0; return; }
    e = (d->focus == 1) ? b->urlEdit : b->pathEdit;
    s = (d->focus == 1) ? d->url : d->path;
    n = (d->focus == 1) ? d->urlLen : d->pathLen;
    px = edit_px(a, b);
    use = d->caret < n ? d->caret : n;
    edit_metrics(&e, &a->fonts, s, n, px, &left, NULL);
    *cx = (int)(left + font_measure(&a->fonts, s, use, px, 3));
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
    d->anchor = -1;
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
    d->anchor = -1;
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
        d->anchor = -1;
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
        /* Ctrl+字母产生的控制字符不进文本（Ctrl+V 已在 KEYDOWN 处理） */
        if (ch < 0x20 && ch != 0x08 && ch != 0x0D && ch != 0x1B) return 1;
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
        int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int v = (int)wp;
        int len, s, e, target;
        if (v == VK_ESCAPE) { dlui_blur(a); return 1; }
        if (ctrl && v == 'V') { paste(d, a); mark(a); ime_pos(d, a, NULL); return 1; }
        if (ctrl && v == 'A') {
            field(d, &len);
            d->anchor = 0; d->caret = len;
            mark(a); return 1;
        }
        if (ctrl && v == 'C') { copy_sel(d, 0); mark(a); return 1; }
        if (ctrl && v == 'X') { copy_sel(d, 1); mark(a); ime_pos(d, a, NULL); return 1; }
        field(d, &len);
        sel_range(d, &s, &e);
        if (v == VK_LEFT || v == VK_RIGHT || v == VK_HOME || v == VK_END) {
            if (shift && d->anchor < 0) d->anchor = d->caret;
            if (v == VK_LEFT)       target = shift ? d->caret - 1 : (has_sel(d) ? s : d->caret - 1);
            else if (v == VK_RIGHT) target = shift ? d->caret + 1 : (has_sel(d) ? e : d->caret + 1);
            else if (v == VK_HOME)  target = 0;
            else                    target = len;
            d->caret = qs_iclamp(target, 0, len);
            if (!shift) d->anchor = -1;
        }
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

static void set_path(DlUi *d, const WCHAR *p)
{
    wcsncpy(d->path, p, DLUI_TEXT_MAX - 1);
    d->path[DLUI_TEXT_MAX - 1] = 0;
    d->pathLen = (int)wcslen(d->path);
    d->focus = 2;
    d->anchor = -1;
    d->caret = d->pathLen;
}

/* 「保存位置」选的是目录：用 Vista+ 的「打开」样式目录对话框
   （IFileOpenDialog + FOS_PICKFOLDERS，按钮为「选择文件夹」）。
   不能用「保存文件」对话框——它要求必须填一个文件名，文件名框空着点
   「保存」不会返回，用户只想选目录时看着就像点了没反应。 */
static int pick_folder_ifd(DlUi *d, App *a)
{
    IFileOpenDialog *pfd = NULL;
    IShellItem *psi = NULL, *start = NULL;
    FILEOPENDIALOGOPTIONS opt = 0;
    WCHAR *name = NULL;
    WCHAR init[MAX_PATH];
    DWORD attr = INVALID_FILE_ATTRIBUTES;
    HRESULT hr;
    int ret = 0;

    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_ALL,
                          &IID_IFileOpenDialog, (void **)&pfd);
    if (FAILED(hr) || !pfd) return 0;
    pfd->lpVtbl->GetOptions(pfd, &opt);
    opt |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
           FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
    pfd->lpVtbl->SetOptions(pfd, opt);
    pfd->lpVtbl->SetTitle(pfd, L"保存位置");

    /* 初始目录沿用已填路径；填的是文件就用默认下载目录 */
    if (d->pathLen > 0) {
        wcsncpy(init, d->path, MAX_PATH - 1);
        init[MAX_PATH - 1] = 0;
        attr = GetFileAttributesW(init);
    }
    if (attr == INVALID_FILE_ATTRIBUTES ||
        !(attr & FILE_ATTRIBUTE_DIRECTORY))
        default_dir(init, MAX_PATH);
    if (SUCCEEDED(SHCreateItemFromParsingName(init, NULL, &IID_IShellItem,
                                              (void **)&start))) {
        pfd->lpVtbl->SetFolder(pfd, start);
        start->lpVtbl->Release(start);
    }

    hr = pfd->lpVtbl->Show(pfd, a->hwnd);
    if (SUCCEEDED(hr) &&
        SUCCEEDED(pfd->lpVtbl->GetResult(pfd, &psi))) {
        if (SUCCEEDED(psi->lpVtbl->GetDisplayName(psi, SIGDN_FILESYSPATH,
                                                  &name)) && name) {
            set_path(d, name);
            CoTaskMemFree(name);
            ret = 1;
        }
        psi->lpVtbl->Release(psi);
    }
    pfd->lpVtbl->Release(pfd);
    return ret;
}

/* 极少数 COM 环境不可用时回退到经典「浏览文件夹」对话框 */
static int pick_folder_legacy(DlUi *d, App *a)
{
    BROWSEINFOW bi;
    LPITEMIDLIST pidl;
    WCHAR path[MAX_PATH], disp[MAX_PATH];
    int ret = 0;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = a->hwnd;
    bi.pszDisplayName = disp;
    bi.lpszTitle = L"保存位置";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        if (SHGetPathFromIDListW(pidl, path)) { set_path(d, path); ret = 1; }
        CoTaskMemFree(pidl);
    }
    return ret;
}

static void pick_path(DlUi *d, App *a)
{
    /* 成对初始化：主线程若已 STA，这里返回 S_FALSE，仍需配一次 Uninitialize */
    HRESULT hr = CoInitializeEx(NULL,
        COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int mine = SUCCEEDED(hr);
    if (!pick_folder_ifd(d, a)) pick_folder_legacy(d, a);
    if (mine) CoUninitialize();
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
    } else {
        CloseHandle(th);
        /* 任务已把 URL 复制进 DlJob：地址框清空，保存位置原样保留，
           方便连续粘下一条链接；失败则不 reclaim，留着给用户重试 */
        d->url[0] = 0;
        d->urlLen = 0;
        d->anchor = -1;
        if (d->focus == 1) d->caret = 0;
    }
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
        double left, tx;
        edit_metrics(&b->urlEdit, &a->fonts, s, n, px, &left, NULL);
        tx = x - left;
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
        double left, tx;
        edit_metrics(&b->pathEdit, &a->fonts, s, n, px, &left, NULL);
        tx = x - left;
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
    double left, cy = e->y + e->h * 0.5;

    edit_metrics(e, f, s, len, px, &left, NULL);

    /* 便签式：没有输入框边框。仅编辑时留一层极淡底，用来区分两块输入区 */
    if (focused)
        canvas_round(c, e->x, e->y, e->w, e->h, e->h * 0.18,
                     HOVER_BG_R, HOVER_BG_G, HOVER_BG_B, k * 0.10);

    if (len == 0) {
        /* 空态：只有一个极淡的 pencil，没有任何提示文字、没有边框 */
        double icx = e->x + e->w * 0.5;
        int ipx = qs_iclamp((int)(px * 0.68), QS_PX(14), QS_PX(20));
        if (font_fa_ok(f))
            font_draw_icon(f, c, FA_PENCIL, ipx, icx, cy, 1,
                           DIM_R, DIM_G, DIM_B, k * 0.42);
        else
            canvas_disc(c, icx, cy, 3.0, DIM_R, DIM_G, DIM_B, k * 0.42);
    } else {
        canvas_set_clip(c, (int)(e->x + 2), (int)e->y,
                        (int)(e->x + e->w - 2), (int)(e->y + e->h));
        /* 选中指示先画，文字覆盖其上；配色与便签一致 */
        if (focused && has_sel(d)) {
            int s0, e0;
            double x0, x1;
            sel_range(d, &s0, &e0);
            x0 = left + font_measure(f, s, s0, px, 3);
            x1 = left + font_measure(f, s, e0, px, 3);
            if (x1 - x0 < 1.0) x1 = x0 + 1.0;
            canvas_round(c, x0, e->y + 2.0, x1 - x0,
                         e->h - 4.0, 2.0,
                         NOTE_SEL_R, NOTE_SEL_G, NOTE_SEL_B, k * NOTE_SEL_K);
        }
        font_draw_note(f, c, s, px, left, cy, 0,
                       INK_R, INK_G, INK_B, k * 0.95);
        canvas_reset_clip(c);
    }

    /* 光标：常显淡竖线，只在编辑态出现，形制与便签一致 */
    if (focused) {
        int cx, cyi;
        caret_xy(d, a, b, &cx, &cyi);
        if (cx >= e->x + 2 && cx < e->x + e->w - 2)
            canvas_round(c, (double)cx, e->y + e->h * 0.16,
                         1.6, e->h * 0.68, 0.8,
                         INK_R, INK_G, INK_B, k * 0.72);
    }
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

    ctl_glow_roundbox(c, b->pick.x, b->pick.y, b->pick.w, b->pick.h,
                      b->pick.h * 0.18,
                      CTL_GLOW_AMP * k * 0.55 * (d->hoverPick ? 1.0 : 0.7),
                      CTL_GLOW_CR, CTL_GLOW_CG, CTL_GLOW_CB);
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

    {
        int gr, gg, gb;
        ctl_glow_tint(UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, &gr, &gg, &gb);
        ctl_glow_roundbox(c, b->start.x, b->start.y, b->start.w, b->start.h,
                          b->start.h * 0.5,
                          CTL_GLOW_AMP * k * (d->busy ? 0.60 : 0.85),
                          gr, gg, gb);
    }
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
    d->anchor = -1;             /* ZeroMemory 给的是 0，0 是合法选区起点 */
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
