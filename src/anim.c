/* anim.c — 尺寸与弹簧 */
#include "anim.h"
#include "config.h"
#include "canvas.h"
#include "cards.h"

/* 宽度伸展带一次回弹 */
static double intro_back(double x)
{
    double u = x - 1.0;
    return 1.0 + (INTRO_BACK_C1 + 1.0) * u * u * u + INTRO_BACK_C1 * u * u;
}

/* 反向播放时把进度镜像，形状从当前帧接着走，不跳回起点 */
static void trans_begin(Anim *a, int dir, int kind)
{
    DWORD now = qs_now();
    if (!a->introDone && a->transDir != dir) {
        a->intro = qs_clamp(1.0 - a->intro, 0.0, 1.0);
        a->introStart = now - (DWORD)(a->intro * (double)INTRO_MS);
    } else if (a->introDone) {
        a->intro = 0.0;
        a->introStart = now;
    }
    a->introDone = 0;
    a->transDir = dir;
    a->transKind = kind;
    a->exp = 0.0; a->expV = 0.0; a->expanded = 0;
    a->overrideMid = 0;
}

void anim_intro_begin(Anim *a)
{
    a->intro = 0.0;
    a->introDone = 0;
    a->introStart = qs_now();
    a->transDir = 1;
    a->transKind = ANIM_ACT_NONE;
    a->exp = 0.0; a->expV = 0.0; a->expanded = 0;
    a->overrideMid = 0;
}

void anim_show_begin(Anim *a) { trans_begin(a, 1, ANIM_ACT_NONE); }
void anim_hide_begin(Anim *a) { trans_begin(a, 0, ANIM_ACT_HIDE); }
void anim_quit_begin(Anim *a) { trans_begin(a, 0, ANIM_ACT_QUIT); }

int anim_trans_kind(const Anim *a) { return a->transKind; }

int anim_trans_action(Anim *a)
{
    int k;
    if (!a->introDone || !a->transKind) return ANIM_ACT_NONE;
    k = a->transKind;
    a->transKind = ANIM_ACT_NONE;
    return k;
}

/* 视觉进度：正向就是播放进度，反向是它的倒放 */
static double intro_visual(const Anim *a)
{
    double t = qs_clamp(a->intro, 0.0, 1.0);
    return a->transDir ? t : 1.0 - t;
}

/* 细线先长成正圆，圆再向两侧伸展成胶囊，圆角始终取高度的一半 */
void anim_intro_geometry(const Anim *a, double w, double h, double r,
                         double *iw, double *ih, double *ir,
                         double *fade, double *lift)
{
    double t, p, d, x;
    *iw = w; *ih = h; *ir = r; *fade = 1.0; *lift = 0.0;
    if (a->introDone) return;

    t = intro_visual(a);
    if (t < INTRO_CIRCLE_END) {
        p = t / INTRO_CIRCLE_END;
        p = p * p * (3.0 - 2.0 * p);
        d = INTRO_LINE_W + (h - INTRO_LINE_W) * p;
        *iw = d;
        *ih = d;
    } else {
        p = (t - INTRO_CIRCLE_END) / (1.0 - INTRO_CIRCLE_END);
        *iw = h + (w - h) * intro_back(p);
        *ih = h;
    }
    *ir = *ih * 0.5;

    x = (t - INTRO_TEXT_AT) / (1.0 - INTRO_TEXT_AT);
    if (x < 0.0) x = 0.0;
    if (x > 1.0) x = 1.0;
    *fade = x;
    *lift = (1.0 - x) * INTRO_TEXT_LIFT;
}

/* 光晕强度：起步微光，成形时冲到峰值，落定收回常驻值 */
static double glow_at(double t)
{
    double x;
    if (t <= 0.0) return INTRO_GLOW_IDLE;
    if (t < INTRO_GLOW_PEAK) {
        x = t / INTRO_GLOW_PEAK;
        x = x * x * (3.0 - 2.0 * x);
        return INTRO_GLOW_IDLE + (INTRO_GLOW_MAX - INTRO_GLOW_IDLE) * x;
    }
    x = (t - INTRO_GLOW_PEAK) / (1.0 - INTRO_GLOW_PEAK);
    if (x > 1.0) x = 1.0;
    x = x * x * (3.0 - 2.0 * x);
    return INTRO_GLOW_MAX + (INTRO_GLOW_IDLE - INTRO_GLOW_MAX) * x;
}

static double intro_glow_amp(const Anim *a)
{
    double amp;
    if (a->introDone) return INTRO_GLOW_IDLE;
    amp = glow_at(intro_visual(a));
    if (!a->transDir) amp *= 1.0 - qs_clamp(a->intro, 0.0, 1.0);
    return amp;
}

/* 按圆角矩形距离场铺外发光，内缘再补一道极窄高光 */
static void intro_glow(Canvas *c, double w, double h, double r,
                       double u, double amp)
{
    double sx, cx, cy, hw, hh, rr, gp, gin;
    int x0, y0, x1, y1, x, y;
    sx = ((double)c->W - w * u) * 0.5;
    cx = sx + w * u * 0.5;
    cy = h * u * 0.5;
    hw = w * u * 0.5;
    hh = h * u * 0.5;
    rr = r * u;
    if (rr > hh) rr = hh;
    gp = INTRO_GLOW_PX * u;
    gin = INTRO_GLOW_IN * u;
    x0 = qs_iclamp((int)floor(sx - gp - 2.0), 0, c->W);
    y0 = -c->padY;
    x1 = qs_iclamp((int)ceil(sx + w * u + gp + 2.0), 0, c->W);
    y1 = qs_iclamp((int)ceil(h * u + gp + 2.0), 0, c->H);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            double d = canvas_sd_roundbox((double)x + 0.5, (double)y + 0.5,
                                          cx, cy, hw, hh, rr);
            double q, s;
            if (d >= 0.0) {
                if (d >= gp) continue;
                q = 1.0 - d / gp;
                s = amp * q * q;
            } else {
                if (-d >= gin) continue;
                q = 1.0 + d / gin;
                s = amp * q * q * 0.32;
            }
            if (s > 0.002)
                canvas_write_px(c, x, y, INTRO_GLOW_CR, INTRO_GLOW_CG,
                                INTRO_GLOW_CB, s);
        }
    }
}

/* 入场绘制：光晕每帧都在，落定后胶囊保留一层极淡常驻光 */
void anim_intro_draw(Canvas *c, const Anim *a, double u,
                     double w, double h, double r)
{
    canvas_reset_clip(c);
    if (a->introDone && a->exp > 0.02) return;
    intro_glow(c, w, h, r, u, intro_glow_amp(a));
}

/* 尺寸档由卡片表决定 */
void anim_view_size(const Anim *a, int view,
                    double *w, double *h, double *r)
{
    if (a->overrideMid) {
        *w = MID_W; *h = MID_H; *r = MID_R;
        return;
    }
    switch (cards_tier(view)) {
    case TIER_BIG:  *w = BIG_W;  *h = BIG_H;  *r = BIG_R;  break;
    case TIER_HUGE: *w = a->hugeW; *h = a->hugeH; *r = HUGE_R; break;
    default:        *w = MID_W;  *h = MID_H;  *r = MID_R;  break;
    }
}

void anim_init_sizes(Anim *a, int scrW, int scrH, double u,
                     int *winW, int *winH)
{
    double halfW = (double)scrW / u * 0.5;
    double halfH = (double)scrH / u * 0.5;
    double capW, capH;
    int W, H;

    a->hugeW = halfW - 2.0 * HUGE_GAP;
    a->hugeH = halfH - 2.0 * HUGE_GAP;
    if (a->hugeW < BIG_W * 1.20) a->hugeW = BIG_W * 1.20;
    if (a->hugeH < BIG_H * 1.20) a->hugeH = BIG_H * 1.20;
    if (a->hugeW > HUGE_MAX_W) a->hugeW = HUGE_MAX_W;
    if (a->hugeH > HUGE_MAX_H) a->hugeH = HUGE_MAX_H;

    W = (int)((a->hugeW * OVERSHOOT + 2.0 * PAD) * u + 0.5);
    H = (int)((a->hugeH * OVERSHOOT + 2.0 * PAD) * u + 0.5);
    {
        int maxW = scrW - 4;
        int maxH = scrH - 4
                 - (int)(GLOW_PAD_LOG * u + 0.5);
        if (W > maxW) W = maxW;
        if (H > maxH) H = maxH;
    }
    if (W < 200) W = 200;
    if (H < 120) H = 120;
    capW = ((double)W / u - 2.0 * PAD) / OVERSHOOT;
    capH = ((double)H / u - 2.0 * PAD) / OVERSHOOT;
    if (a->hugeW > capW) a->hugeW = capW;
    if (a->hugeH > capH) a->hugeH = capH;

    *winW = W; *winH = H;
    {
        double w, h, r;
        anim_view_size(a, DEFAULT_VIEW, &w, &h, &r);
        a->curW = w; a->curH = h; a->curR = r;
    }
    a->exp = 0.0; a->expV = 0.0; a->expanded = 0;
    a->lastTick = qs_now();
}

void anim_tick(Anim *a, double dt, int view)
{
    double tw, th, tr, k, h, target, damp;
    int i;
    const int SUB = 4;

    if (!a->introDone) {
        double t = (double)(qs_now() - a->introStart) / (double)INTRO_MS;
        if (t >= 1.0) {
            /* 先渲染一帧终值，下一帧才收手 */
            if (a->intro >= 1.0) a->introDone = 1;
            else a->intro = 1.0;
        } else {
            a->intro = t;
        }
    }

    anim_view_size(a, view, &tw, &th, &tr);
    k = 1.0 - exp(-dt / SIZE_TAU);
    a->curW += (tw - a->curW) * k;
    a->curH += (th - a->curH) * k;
    a->curR += (tr - a->curR) * k;
    if (fabs(a->curW - tw) < 0.05) a->curW = tw;
    if (fabs(a->curH - th) < 0.05) a->curH = th;
    if (fabs(a->curR - tr) < 0.05) a->curR = tr;

    h = dt / (double)SUB;
    target = a->expanded ? 1.0 : 0.0;
    damp = a->expanded ? EXP_DAMP_OUT : EXP_DAMP_IN;
    for (i = 0; i < SUB; i++) {
        a->expV += (EXP_K * (target - a->exp) - damp * a->expV) * h;
        a->exp  += a->expV * h;
    }
}

int anim_active(const Anim *a, int view)
{
    double tw, th, tr;
    if (!a->introDone) return 1;
    anim_view_size(a, view, &tw, &th, &tr);
    if (fabs(a->curW - tw) > 0.05 || fabs(a->curH - th) > 0.05 ||
        fabs(a->curR - tr) > 0.05) return 1;
    if (fabs(a->exp - (a->expanded ? 1.0 : 0.0)) > 0.0005 ||
        fabs(a->expV) > 0.002) return 1;
    return 0;
}

void anim_geometry(const Anim *a, double *w, double *h, double *r)
{
    if (!a->introDone) {
        *w = ISLAND_W; *h = ISLAND_H; *r = ISLAND_R;
        return;
    }
    *w = ISLAND_W + (a->curW - ISLAND_W) * a->exp;
    *h = ISLAND_H + (a->curH - ISLAND_H) * a->exp;
    *r = ISLAND_R + (a->curR - ISLAND_R) * a->exp;
    if (*r > *h * 0.5) *r = *h * 0.5;
}

int anim_inside_target(const Anim *a, int view, double u,
                       int winW, double margin, int px, int py)
{
    double w, h, r, sx, d;
    if (a->expanded) anim_view_size(a, view, &w, &h, &r);
    else { w = ISLAND_W; h = ISLAND_H; r = ISLAND_R; }
    w *= u; h *= u; r *= u;
    if (r > h * 0.5) r = h * 0.5;
    sx = ((double)winW - w) * 0.5;
    d = canvas_sd_roundbox((double)px + 0.5, (double)py + 0.5,
                           sx + w * 0.5, h * 0.5, w * 0.5, h * 0.5, r);
    return d <= margin * u;
}
