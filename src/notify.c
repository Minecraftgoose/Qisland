/* notify.c — 即时通知：内存态覆盖视图、图标光栅化、两行文本、无持久化 */
#include "notify.h"
#include "app.h"
#include "canvas.h"
#include "font.h"
#include "icons.h"
#include "anim.h"
#include "ui.h"
#include "glow.h"
#include "ringplay.h"
#include <mmsystem.h>      /* PlaySoundW； common.h 定义了 WIN32_LEAN_AND_MEAN， windows.h 不会自动带进 mmsystem.h，必须显式包含 */

void notify_alarm_boxes(double W, double H, double L, NBox *snooze, NBox *stop)
{
    double d = H * NOTIFY_BTN_H;   /* 按钮高 = 圆钮直径 */
    snooze->x = L + W * NOTIFY_SNOOZE_X;
    snooze->y = H * NOTIFY_BTN_Y;
    snooze->w = W * NOTIFY_SNOOZE_W;
    snooze->h = d;
    stop->x = L + W * NOTIFY_STOP_X;
    stop->y = H * NOTIFY_BTN_Y;
    stop->w = d;
    stop->h = d;
}

void notify_init(Notify *n)
{
    ZeroMemory(n, sizeof(*n));
}

int notify_active(const Notify *n) { return n && n->active; }
int notify_shaking(const Notify *n) { return n && n->active && n->alarmMode; }

static void notify_sound_play(void)
{
    static WCHAR path[1024];
    WCHAR exe[1024];
    WCHAR *slash;
    DWORD n;

    n = GetModuleFileNameW(NULL, exe, 1024);
    if (n == 0 || n >= 1024) return;
    exe[n] = 0;
    slash = wcsrchr(exe, L'\\');
    if (!slash) return;
    slash[1] = 0;                         /* 截到 exe 所在目录，保留末尾反斜杠 */

    _snwprintf(path, 1024, L"%sassets\\%s", exe, NOTIFY_SOUND_FILE);
    path[1023] = 0;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return;

    PlaySoundW(path, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
}

HICON notify_icon_from_file(const WCHAR *path)
{
    SHFILEINFOW sfi;
    UINT flags = SHGFI_ICON | SHGFI_LARGEICON;
    if (!path || !path[0]) return NULL;
    ZeroMemory(&sfi, sizeof(sfi));
    if (!SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), flags)) return NULL;
    return sfi.hIcon;   /* 调用方 DestroyIcon */
}

/* 弹出：保存现场 → 覆盖尺寸档为小岛 → 强制显示与展开 → 播一声音效。 不写盘、不排队； */
static void notify_begin(Notify *n, App *a, DWORD ms)
{
    if (!a->anim.introDone) return;
    ringplay_stop();                 /* 新通知顶掉正在响的闹钟时立即收尾 */
    if (n->active) n->replaced++;
    n->savedView = a->ui.view;
    n->savedMode = a->ui.mode;
    n->forcedVisible = !a->visible;
    n->started = qs_now();
    n->until = n->started + (ms ? ms : NOTIFY_MS_DEFAULT);
    n->active = 1;
    n->shown++;

    /* 通知不进导航表：用 Anim 的尺寸覆盖位把所有 anim_view_size 调用 统一切到小岛，切档弹簧照常工作，窗口余量不用重算（小岛最小）。 */
    a->anim.overrideMid = 1;

    if (!a->visible) {
        a->visible = 1;
        ShowWindow(a->hwnd, SW_SHOWNA);
        SetWindowPos(a->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    a->anim.expanded = 1;
    a->hover = 1;
    a->ui.hoverSeg = -1;
    a->wheelAccum = 0;
    a->dirty = 1;
    {
        double w, h, r;
        anim_geometry(&a->anim, &w, &h, &r);
        ui_layout(a, w * a->u, h * a->u);   /* 立刻刷新命中区，不留一帧空窗 */
    }

    /* 普通通知播一声音效，闹钟通知由 ringplay 单独接管，不叠播普通音效 */
    if (!n->alarmMode) notify_sound_play();
}

void notify_show_fa(Notify *n, App *a, unsigned faIcon,
                    const WCHAR *appName, const WCHAR *detail, DWORD ms)
{
    if (!n || !a) return;
    n->alarmMode = 0;
    n->snoozeRing = 0;
    n->faIcon = faIcon;
    n->hIcon = NULL;
    if (appName) {
        wcsncpy(n->appName, appName, NOTIFY_APP_MAX - 1);
        n->appName[NOTIFY_APP_MAX - 1] = 0;
    } else n->appName[0] = 0;
    if (detail) {
        wcsncpy(n->detail, detail, NOTIFY_DETAIL_MAX - 1);
        n->detail[NOTIFY_DETAIL_MAX - 1] = 0;
    } else n->detail[0] = 0;
    notify_begin(n, a, ms);
}

void notify_show_icon(Notify *n, App *a, HICON hIcon,
                      const WCHAR *appName, const WCHAR *detail, DWORD ms)
{
    if (!n || !a) return;
    n->alarmMode = 0;
    n->snoozeRing = 0;
    if (hIcon) {
        n->faIcon = 0;
        n->hIcon = hIcon;
    } else {
        n->faIcon = FA_BELL;      /* 取不到图标就回退，不显示空白 */
        n->hIcon = NULL;
    }
    if (appName) {
        wcsncpy(n->appName, appName, NOTIFY_APP_MAX - 1);
        n->appName[NOTIFY_APP_MAX - 1] = 0;
    } else n->appName[0] = 0;
    if (detail) {
        wcsncpy(n->detail, detail, NOTIFY_DETAIL_MAX - 1);
        n->detail[NOTIFY_DETAIL_MAX - 1] = 0;
    } else n->detail[0] = 0;
    notify_begin(n, a, ms);
}

void notify_show_alarm(Notify *n, App *a, const WCHAR *title,
                       const WCHAR *detail, int ringtone, DWORD ms)
{
    const WCHAR *t = (title && title[0]) ? title : L"闹钟";
    if (!n || !a) return;
    n->alarmMode = 1;
    n->snoozeRing = ringtone;
    n->faIcon = FA_STOPWATCH;
    n->hIcon = NULL;
    wcsncpy(n->appName, t, NOTIFY_APP_MAX - 1);
    n->appName[NOTIFY_APP_MAX - 1] = 0;
    if (detail) {
        wcsncpy(n->detail, detail, NOTIFY_DETAIL_MAX - 1);
        n->detail[NOTIFY_DETAIL_MAX - 1] = 0;
    } else n->detail[0] = 0;
    notify_begin(n, a, ms);
}

void notify_dismiss(Notify *n, App *a)
{
    if (!n || !n->active) return;
    ringplay_stop();                 /* 任何关闭动作都同时收掉铃声 */
    n->active = 0;
    n->dismissed++;
    
    ui_clear_end(a);
    a->anim.overrideMid = 0;
    a->ui.view = n->savedView;
    a->ui.mode = n->savedMode;
    if (n->forcedVisible) {
        a->visible = 0;
        a->hover = 0;
        a->anim.expanded = 0;
        ShowWindow(a->hwnd, SW_HIDE);
    } else {
        /* 不强制 hover：下一帧 ui_poll 按真实光标重新判定展开/收起 */
        a->hover = 0;
        a->anim.expanded = 0;
    }
    a->wheelAccum = 0;
    a->dirty = 1;
    {
        double w, h, r;
        anim_geometry(&a->anim, &w, &h, &r);
        ui_layout(a, w * a->u, h * a->u);
    }
}

void notify_tick(Notify *n, App *a, DWORD now)
{
    if (!n->active) return;                 /* 静止时零开销、不置脏 */
    if (now >= n->until) {
        n->expired++;
        notify_dismiss(n, a);
    }
}

/* HICON 光栅化：独立 DIB → 覆盖率 → alpha 画布 */
static void draw_hicon(Canvas *c, HICON ico,
                       double x, double y, double w, double h, double k)
{
    HDC dc;
    BITMAPINFO bi;
    HBITMAP bmp, oldBmp;
    void *bits = NULL;
    int iw, ih, xx, yy;
    DWORD *px;

    if (!ico || w < 4.0 || h < 4.0) return;
    iw = (int)(w + 0.5); ih = (int)(h + 0.5);
    dc = CreateCompatibleDC(NULL);
    if (!dc) return;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = iw;
    bi.bmiHeader.biHeight = -ih;        /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); return; }
    oldBmp = (HBITMAP)SelectObject(dc, bmp);
    px = (DWORD *)bits;
    /* 不透明黑底：GDI 在 32bpp DIB 上不保证写 alpha，先给一个确定的基底 */
    for (xx = 0; xx < iw * ih; xx++) px[xx] = 0xFF000000u;
    DrawIconEx(dc, 0, 0, ico, iw, ih, 0, NULL, DI_NORMAL);
    GdiFlush();

    for (yy = 0; yy < ih; yy++) {
        for (xx = 0; xx < iw; xx++) {
            DWORD v = px[yy * iw + xx];
            int b = (int)(v & 255), g = (int)((v >> 8) & 255),
                r = (int)((v >> 16) & 255);
            int mx = b > g ? b : g; if (r > mx) mx = r;
            if (mx <= 8) continue;
            /* 黑底上 DrawIconEx 的结果是「颜色 × alpha」； 反预乘还原色相， 再用 mx 当覆盖率叠进画布，边缘连续灰阶、无硬边。 */
            int rr = qs_iclamp(r * 255 / mx, 0, 255);
            int gg = qs_iclamp(g * 255 / mx, 0, 255);
            int bb = qs_iclamp(b * 255 / mx, 0, 255);
            canvas_blend_px(c, (int)(x + xx), (int)(y + yy),
                            rr, gg, bb, (double)mx / 255.0 * k);
        }
    }
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

/* 通知卡片绘制：小岛尺寸，左图标 + 右两行文字 */
void notify_draw(Notify *n, App *a, double W, double H, double k)
{
    Canvas *c = &a->canvas;
    FontSet *f = &a->fonts;
    double L = ((double)c->W - W) * 0.5;
    double iconX, iconY, iconW, iconH;
    double tx, tw, cy1, cy2;
    int pxName, pxDetail;
    WCHAR line[NOTIFY_DETAIL_MAX + 1];

    
    iconW = H * NOTIFY_ICON_S; iconH = iconW;
    iconX = L + W * NOTIFY_ICON_X;
    iconY = H * 0.5 - iconH * 0.5;

    /* 图标直接落在卡片底色上：不画任何圆形容器 / 灰白圆底。 用户明确要求「图标底下不要加那个灰白的圆」。 */
    if (n->faIcon && font_fa_ok(f)) {
        int fpx = qs_iclamp((int)(iconH * 0.86), QS_PX(18), QS_PX(64));
        double icx = iconX + iconW * 0.5, icy = iconY + iconH * 0.5;
        if (n->alarmMode) {
            double t = (double)(qs_now() - n->started);
            double ang = NOTIFY_SHAKE_RAD *
                         sin(t * 6.283185307179586 / NOTIFY_SHAKE_MS);
            font_draw_icon_rot(f, c, n->faIcon, fpx, icx, icy, ang,
                               INK_R, INK_G, INK_B, k);
        } else {
            font_draw_icon(f, c, n->faIcon, fpx, icx, icy, 1,
                           INK_R, INK_G, INK_B, k);
        }
    } else if (n->hIcon) {
        draw_hicon(c, n->hIcon, iconX, iconY, iconW, iconH, k);
    } else {
        /* 两者都没有：左侧留空，不画圆点占位（通知区不出现任何圆形底） */
    }

    /* 右侧文本区：程序名（大）/ 详细信息（小灰）。 闹钟通知收窄给右侧两个按钮让位。 */
    tx = L + W * NOTIFY_TEXT_X;
    tw = W * (n->alarmMode ? NOTIFY_ALARM_TEXT_W : NOTIFY_TEXT_W);
    pxName = qs_iclamp((int)(H * 0.175), QS_PX(16), QS_PX(28));
    pxDetail = qs_iclamp((int)(H * 0.125), QS_PX(12), QS_PX(20));
    cy1 = H * 0.38;
    cy2 = H * 0.70;

    if (n->appName[0])
        font_draw_label(f, c, n->appName, pxName, tx, cy1, 0,
                        INK_R, INK_G, INK_B, k);

    /* 详细信息按文本区宽度截断补省略号（与剪贴板历史同一套思路） */
    if (n->detail[0]) {
        int len = (int)wcslen(n->detail), take = len;
        WCHAR ell[] = L"\x2026";
        int ellW = font_measure(f, ell, 1, pxDetail, 3);
        int maxW = (int)tw;
        if (font_measure(f, n->detail, len, pxDetail, 3) > maxW) {
            int lo = 0, hi = len, best = 0, room = maxW - ellW;
            if (room < 0) room = 0;
            while (lo <= hi) {
                int mid = (lo + hi) / 2;
                if (font_measure(f, n->detail, mid, pxDetail, 3) <= room) {
                    best = mid; lo = mid + 1;
                } else hi = mid - 1;
            }
            take = best;
            if (take > NOTIFY_DETAIL_MAX - 2) take = NOTIFY_DETAIL_MAX - 2;
            wcsncpy(line, n->detail, take);
            line[take] = L'\x2026';
            line[take + 1] = 0;
        } else {
            wcsncpy(line, n->detail, NOTIFY_DETAIL_MAX);
            line[NOTIFY_DETAIL_MAX] = 0;
        }
        font_draw_label(f, c, line, pxDetail, tx, cy2, 0,
                        DIM_R, DIM_G, DIM_B, k * 0.95);
    }

    /* 普通通知右上角关闭：仅图标，无文字； 点它 dismiss */
    if (!n->alarmMode) {
        double cx = L + W * 0.945, cy = H * 0.22;
        int cpx = qs_iclamp((int)(H * 0.10), QS_PX(12), QS_PX(20));
        font_draw_icon(f, c, FA_XMARK, cpx, cx, cy, 1,
                       DIM_R, DIM_G, DIM_B, k * 0.75);
        return;
    }

    /* 闹钟通知：右侧「5分钟后提醒」与「✕」，几何与命中表同源 */
    {
        NBox sn, st;
        int gr, gg, gb, btnPx, xPx;
        double radSn, radSt;
        notify_alarm_boxes(W, H, L, &sn, &st);
        radSn = sn.h * 0.5;         /* 胶囊：两端半圆 */
        radSt = st.w * 0.5;         /* 正圆：宽高相等 */
        ctl_glow_tint(UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, &gr, &gg, &gb);

        ctl_glow_roundbox(c, sn.x, sn.y, sn.w, sn.h, radSn,
                          CTL_GLOW_AMP * k * 0.85, gr, gg, gb);
        canvas_round(c, sn.x, sn.y, sn.w, sn.h, radSn,
                     UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, k * 0.85);
        btnPx = qs_iclamp((int)(sn.h * 0.30), QS_PX(12), QS_PX(18));
        font_draw_label(f, c, L"5分钟后提醒", btnPx,
                        sn.x + sn.w * 0.5, sn.y + sn.h * 0.5, 1,
                        INK_R, INK_G, INK_B, k);

        ctl_glow_roundbox(c, st.x, st.y, st.w, st.h, radSt,
                          CTL_GLOW_AMP * k * 0.70, gr, gg, gb);
        canvas_round(c, st.x, st.y, st.w, st.h, radSt,
                     DIM_R / 2, DIM_G / 2, DIM_B / 2, k * 0.70);
        xPx = qs_iclamp((int)(st.h * 0.42), QS_PX(14), QS_PX(22));
        font_draw_icon(f, c, FA_XMARK, xPx,
                       st.x + st.w * 0.5, st.y + st.h * 0.5, 1,
                       INK_R, INK_G, INK_B, k * 0.90);
    }
}

int notify_shown(const Notify *n) { return n->shown; }
int notify_dismissed(const Notify *n) { return n->dismissed; }
int notify_expired(const Notify *n) { return n->expired; }
const WCHAR *notify_app_name(const Notify *n) { return n->appName; }
const WCHAR *notify_detail(const Notify *n) { return n->detail; }
