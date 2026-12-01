/* qrmark.c — 每个二维码位置一个蓝圆，点哪个交回主窗口处理 */
#include "qrmark.h"
#include "app.h"
#include "config.h"

#define QRMARK_CLASS       L"QislandQrMark"
#define QRMARK_TIMEOUT_MS  20000
#define QRMARK_TIMER_ID    1

typedef struct {
    HWND     main;
    int      idx;
    int      R;
    HDC      dc;
    HBITMAP  bmp;
    HBITMAP  oldBmp;
    void    *bits;
} Mark;

static Mark  g_marks[QRS_MAX];
static HWND  g_hwnd[QRS_MAX];
static int   g_n;
static int   g_cls;

/* 圆内接收点击，圆外把鼠标还给下层窗口 */
static LRESULT CALLBACK mark_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Mark *m = (Mark *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    case WM_NCHITTEST: {
        RECT rc;
        int dx, dy, px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
        if (!m || !GetWindowRect(hwnd, &rc)) return HTTRANSPARENT;
        dx = px - (rc.left + m->R);
        dy = py - (rc.top + m->R);
        return (dx * dx + dy * dy <= m->R * m->R) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        if (m) PostMessageW(m->main, WM_APP_QRS_PICK, 0, (LPARAM)(m->idx + 1));
        return 0;
    case WM_RBUTTONUP:
        if (m) PostMessageW(m->main, WM_APP_QRS_PICK, 0, 0);
        return 0;
    case WM_TIMER:
        if (wp == QRMARK_TIMER_ID && m)
            PostMessageW(m->main, WM_APP_QRS_PICK, 0, 0);
        return 0;
    case WM_DESTROY:
        if (m) {
            if (m->dc) {
                if (m->oldBmp) SelectObject(m->dc, m->oldBmp);
                DeleteDC(m->dc);
            }
            if (m->bmp) DeleteObject(m->bmp);
            ZeroMemory(m, sizeof(*m));
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int ensure_class(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    if (g_cls) return 1;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = mark_proc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    wc.lpszClassName = QRMARK_CLASS;
    if (!RegisterClassExW(&wc)) return 0;
    g_cls = 1;
    return 1;
}

/* 32bpp DIB 逐像素画圆，AC_SRC_ALPHA 要求 RGB 预乘 alpha */
static int paint_mark(Mark *m, HWND hwnd, int D)
{
    BITMAPINFO bi;
    HDC screen;
    unsigned char *p;
    BLENDFUNCTION bf;
    POINT src = { 0, 0 };
    SIZE sz;
    int R = m->R, x, y;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = D;
    bi.bmiHeader.biHeight      = -D;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screen = GetDC(NULL);
    m->dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (!m->dc) return 0;
    m->bmp = CreateDIBSection(m->dc, &bi, DIB_RGB_COLORS, &m->bits, NULL, 0);
    if (!m->bmp || !m->bits) return 0;
    m->oldBmp = (HBITMAP)SelectObject(m->dc, m->bmp);

    p = (unsigned char *)m->bits;
    ZeroMemory(p, (size_t)D * (size_t)D * 4);
    for (y = 0; y < D; y++) {
        for (x = 0; x < D; x++) {
            unsigned char *q = p + ((size_t)y * (size_t)D + (size_t)x) * 4;
            double dx = (double)x + 0.5 - R;
            double dy = (double)y + 0.5 - R;
            double d  = sqrt(dx * dx + dy * dy);
            double cov = qs_clamp(R - d + 0.5, 0.0, 1.0);
            int a, r, g, b;
            if (cov <= 0.0) continue;
            a = (int)(238.0 * cov);
            if (d > (double)R - 2.0) {
                r = 242; g = 249; b = 255;
            } else if (d > (double)R - 4.0) {
                r = 24; g = 108; b = 205;
            } else {
                r = UPD_BTN_R; g = UPD_BTN_G; b = UPD_BTN_B;
            }
            q[0] = (unsigned char)(b * a / 255);
            q[1] = (unsigned char)(g * a / 255);
            q[2] = (unsigned char)(r * a / 255);
            q[3] = (unsigned char)a;
        }
    }

    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    sz.cx = D; sz.cy = D;
    return UpdateLayeredWindow(hwnd, NULL, NULL, &sz, m->dc, &src,
                               0, &bf, ULW_ALPHA) ? 1 : 0;
}

void qrmark_hide(void)
{
    int i;
    for (i = 0; i < g_n; i++) {
        if (g_hwnd[i]) {
            KillTimer(g_hwnd[i], QRMARK_TIMER_ID);
            DestroyWindow(g_hwnd[i]);
            g_hwnd[i] = NULL;
        }
    }
    g_n = 0;
}

void qrmark_show(App *a, const QrsItem *items, int count)
{
    HINSTANCE inst;
    int D, R, i;

    qrmark_hide();
    if (!a || !items || count <= 0) return;
    if (count > QRS_MAX) count = QRS_MAX;
    D = (int)(ISLAND_H * a->u + 0.5);
    if (D < 16) D = 16;
    R = D / 2;
    inst = a->inst ? a->inst : GetModuleHandleW(NULL);
    if (!ensure_class(inst)) return;

    for (i = 0; i < count; i++) {
        Mark *m = &g_marks[g_n];
        HWND h;
        ZeroMemory(m, sizeof(*m));
        m->main = a->hwnd;
        m->idx  = i;
        m->R    = R;
        h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                            WS_EX_NOACTIVATE,
                            QRMARK_CLASS, L"", WS_POPUP,
                            items[i].cx - R, items[i].cy - R, D, D,
                            NULL, NULL, inst, m);
        if (!h) continue;
        if (!paint_mark(m, h, D)) { DestroyWindow(h); continue; }
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_hwnd[g_n++] = h;
    }
    if (g_n > 0) SetTimer(g_hwnd[0], QRMARK_TIMER_ID, QRMARK_TIMEOUT_MS, NULL);
}
