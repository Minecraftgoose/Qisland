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
    int      R;        /* 圆盘半径，设备像素 */
    int      pad;      /* 白光外扩，设备像素 */
    int      C;        /* 画布内圆心坐标，等于 R + pad */
    int      side;     /* 画布边长，等于 2 * C */
    double   gin;      /* 内缘微光宽度，设备像素 */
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
        dx = px - (rc.left + m->C);
        dy = py - (rc.top + m->C);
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

/* 子采样求圆盘覆盖，消除圆形边缘的阶梯 */
static double body_cover(double dx, double dy, double R)
{
    int sx, sy, hit = 0;
    double step = 1.0 / QRMARK_AA_SUB;
    for (sy = 0; sy < QRMARK_AA_SUB; sy++) {
        for (sx = 0; sx < QRMARK_AA_SUB; sx++) {
            double ex = dx + ((double)sx + 0.5) * step - 0.5;
            double ey = dy + ((double)sy + 0.5) * step - 0.5;
            if (ex * ex + ey * ey <= R * R) hit++;
        }
    }
    return (double)hit / (QRMARK_AA_SUB * QRMARK_AA_SUB);
}

/* 与启动光晕同款距离场：外侧二次衰减，内侧补一层极淡微光 */
static double glow_at(double d, double R, double gp, double gin)
{
    double q;
    if (d >= R) {
        if (gp <= 0.0) return 0.0;
        q = 1.0 - (d - R) / gp;
        return q > 0.0 ? QRMARK_GLOW_MAX * q * q : 0.0;
    }
    if (gin <= 0.0) return 0.0;
    q = 1.0 + (d - R) / gin;
    return q > 0.0 ? QRMARK_GLOW_MAX * q * q * 0.32 : 0.0;
}

/* 32bpp DIB 逐像素合成，AC_SRC_ALPHA 要求 RGB 预乘 alpha */
static int paint_mark(Mark *m, HWND hwnd)
{
    BITMAPINFO bi;
    HDC screen;
    unsigned char *p;
    BLENDFUNCTION bf;
    POINT src = { 0, 0 };
    SIZE sz;
    int side = m->side, C = m->C, x, y;
    double R = (double)m->R, gp = (double)m->pad, gin = m->gin;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = side;
    bi.bmiHeader.biHeight      = -side;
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
    ZeroMemory(p, (size_t)side * (size_t)side * 4);
    for (y = 0; y < side; y++) {
        for (x = 0; x < side; x++) {
            unsigned char *q = p + ((size_t)y * (size_t)side + (size_t)x) * 4;
            double dx = (double)x + 0.5 - C;
            double dy = (double)y + 0.5 - C;
            double d  = sqrt(dx * dx + dy * dy);
            double ag = qs_clamp(glow_at(d, R, gp, gin), 0.0, 1.0);
            double ab = 0.0, t, k, br, bg, bb, oa, orr, og, ob;
            if (d <= R - 0.75) ab = QRMARK_BODY_A;
            else if (d <= R + 0.75) ab = body_cover(dx, dy, R) * QRMARK_BODY_A;
            if (ab <= 0.0 && ag <= 0.002) continue;

            t = qs_clamp(d / R, 0.0, 1.0);
            k = 1.0 - t;
            br = UPD_BTN_R + 26.0 * k;
            bg = UPD_BTN_G + 14.0 * k;
            bb = UPD_BTN_B + 8.0 * k;

            /* 白光在底、蓝盘在上，按源覆盖合成后仍是预乘格式 */
            oa = ab + ag * (1.0 - ab);
            orr = br * ab + QRMARK_GLOW_CR * ag * (1.0 - ab);
            og  = bg * ab + QRMARK_GLOW_CG * ag * (1.0 - ab);
            ob  = bb * ab + QRMARK_GLOW_CB * ag * (1.0 - ab);

            q[0] = (unsigned char)qs_clamp(ob, 0.0, 255.0);
            q[1] = (unsigned char)qs_clamp(og, 0.0, 255.0);
            q[2] = (unsigned char)qs_clamp(orr, 0.0, 255.0);
            q[3] = (unsigned char)qs_clamp(oa * 255.0, 0.0, 255.0);
        }
    }

    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    sz.cx = side; sz.cy = side;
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
    int D, R, pad, C, side, i;
    double gin;

    qrmark_hide();
    if (!a || !items || count <= 0) return;
    if (count > QRS_MAX) count = QRS_MAX;
    D = (int)(ISLAND_H * a->u + 0.5);
    if (D < 16) D = 16;
    R = D / 2;
    pad = (int)(QRMARK_GLOW_LOG * a->u + 0.5);
    if (pad < 6) pad = 6;
    gin = QRMARK_GLOW_IN * a->u;
    C = R + pad;
    side = 2 * C;
    inst = a->inst ? a->inst : GetModuleHandleW(NULL);
    if (!ensure_class(inst)) return;

    for (i = 0; i < count; i++) {
        Mark *m = &g_marks[g_n];
        HWND h;
        ZeroMemory(m, sizeof(*m));
        m->main = a->hwnd;
        m->idx  = i;
        m->R    = R;
        m->pad  = pad;
        m->C    = C;
        m->side = side;
        m->gin  = gin;
        h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                            WS_EX_NOACTIVATE,
                            QRMARK_CLASS, L"", WS_POPUP,
                            items[i].cx - C, items[i].cy - C, side, side,
                            NULL, NULL, inst, m);
        if (!h) continue;
        if (!paint_mark(m, h)) { DestroyWindow(h); continue; }
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_hwnd[g_n++] = h;
    }
    if (g_n > 0) SetTimer(g_hwnd[0], QRMARK_TIMER_ID, QRMARK_TIMEOUT_MS, NULL);
}
