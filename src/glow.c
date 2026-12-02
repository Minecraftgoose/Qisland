/* glow.c — 圆环、按钮与开关共用的距离场柔光 */
#include "glow.h"
#include "config.h"

#include <math.h>

/* 临时放开裁剪再恢复，光可以渗到当前文本裁剪区之外 */
static void clip_open(Canvas *c, int *s)
{
    s[0] = c->clipX0; s[1] = c->clipY0; s[2] = c->clipX1; s[3] = c->clipY1;
    canvas_reset_clip(c);
}

static void clip_close(Canvas *c, const int *s)
{
    canvas_set_clip(c, s[0], s[1], s[2], s[3]);
}

double ctl_glow_at(double d, double amp)
{
    double gp = QS_DP(CTL_GLOW_LOG), gin = QS_DP(CTL_GLOW_IN);
    double q, s;
    if (d >= 0.0) {
        if (d >= gp) return 0.0;
        q = 1.0 - d / gp;
        s = amp * q * q;
    } else {
        if (-d >= gin) return 0.0;
        q = 1.0 + d / gin;
        s = amp * q * q * CTL_GLOW_INK;
    }
    return s > 0.002 ? s : 0.0;
}

void ctl_glow_tint(int br, int bg, int bb, int *r, int *g, int *b)
{
    double m = CTL_GLOW_MIX, w = 1.0 - m;
    *r = (int)(br * m + CTL_GLOW_CR * w + 0.5);
    *g = (int)(bg * m + CTL_GLOW_CG * w + 0.5);
    *b = (int)(bb * m + CTL_GLOW_CB * w + 0.5);
}

double ctl_glow_ring_d(double px, double py, double cx, double cy,
                       double rad, double th)
{
    double dx = px - cx, dy = py - cy;
    return fabs(sqrt(dx * dx + dy * dy) - rad) - th * 0.5;
}

void ctl_glow_roundbox(Canvas *c, double x, double y, double w, double h,
                       double r, double amp, int cr, int cg, int cb)
{
    double cx = x + w * 0.5, cy = y + h * 0.5, hw = w * 0.5, hh = h * 0.5;
    double gp = QS_DP(CTL_GLOW_LOG);
    int s[4], x0, y0, x1, y1, ix, iy;
    if (amp <= 0.0 || !c->outBits) return;
    if (r > hh) r = hh;
    if (r > hw) r = hw;
    clip_open(c, s);
    x0 = qs_iclamp((int)floor(x - gp - 2.0), 0, c->W);
    y0 = qs_iclamp((int)floor(y - gp - 2.0), -c->padY, c->H);
    x1 = qs_iclamp((int)ceil(x + w + gp + 2.0), 0, c->W);
    y1 = qs_iclamp((int)ceil(y + h + gp + 2.0), -c->padY, c->H);
    for (iy = y0; iy < y1; iy++) {
        for (ix = x0; ix < x1; ix++) {
            double d = canvas_sd_roundbox((double)ix + 0.5, (double)iy + 0.5,
                                          cx, cy, hw, hh, r);
            double a = ctl_glow_at(d, amp);
            if (a > 0.0) canvas_write_px(c, ix, iy, cr, cg, cb, a);
        }
    }
    clip_close(c, s);
}

void ctl_glow_disc(Canvas *c, double cx, double cy, double rad,
                   double amp, int cr, int cg, int cb)
{
    double gp = QS_DP(CTL_GLOW_LOG);
    int s[4], x0, y0, x1, y1, x, y;
    if (amp <= 0.0 || !c->outBits) return;
    clip_open(c, s);
    x0 = qs_iclamp((int)floor(cx - rad - gp - 2.0), 0, c->W);
    y0 = qs_iclamp((int)floor(cy - rad - gp - 2.0), -c->padY, c->H);
    x1 = qs_iclamp((int)ceil(cx + rad + gp + 2.0), 0, c->W);
    y1 = qs_iclamp((int)ceil(cy + rad + gp + 2.0), -c->padY, c->H);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            double dx = (double)x + 0.5 - cx, dy = (double)y + 0.5 - cy;
            double a = ctl_glow_at(sqrt(dx * dx + dy * dy) - rad, amp);
            if (a > 0.0) canvas_write_px(c, x, y, cr, cg, cb, a);
        }
    }
    clip_close(c, s);
}
