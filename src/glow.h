/* glow.h — 圆环、按钮与开关共用的距离场柔光 */
#ifndef QISLAND_GLOW_H
#define QISLAND_GLOW_H

#include "common.h"
#include "canvas.h"

/* 有符号距离转光强：形状外 q² 衰减，内缘补一层窄微光 */
double ctl_glow_at(double d, double amp);

/* 光色取控件色与胶囊冷白的混合 */
void ctl_glow_tint(int br, int bg, int bb, int *r, int *g, int *b);

/* 底图柔光，画在控件本体之前 */
void ctl_glow_roundbox(Canvas *c, double x, double y, double w, double h,
                       double r, double amp, int cr, int cg, int cb);
void ctl_glow_disc(Canvas *c, double cx, double cy, double rad,
                   double amp, int cr, int cg, int cb);

/* 像素到环带边界的有符号距离 */
double ctl_glow_ring_d(double px, double py, double cx, double cy,
                       double rad, double th);

#endif /* QISLAND_GLOW_H */
