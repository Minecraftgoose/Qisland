/* capsuleicon.c — 胶囊态右侧圆形图标的解析式渲染 */
#include "capsuleicon.h"
#include "canvas.h"

#define CI_FALLOFF 1.2

void capsule_icon_draw(Canvas *c, double cx, double cy, double d, double k)
{
    static const double off[4][2] = {
        {-0.25, -0.25}, {0.25, -0.25}, {-0.25, 0.25}, {0.25, 0.25}
    };
    double rad, inv, dx, dy, q, q2, sum;
    int x0, x1, y0, y1, x, y, s;

    if (!c || d <= 0.5 || k <= 0.002) return;
    rad = d * 0.5;
    inv = 1.0 / rad;
    x0 = (int)floor(cx - rad); x1 = (int)ceil(cx + rad);
    y0 = (int)floor(cy - rad); y1 = (int)ceil(cy + rad);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            sum = 0.0;
            for (s = 0; s < 4; s++) {
                dx = ((double)x + 0.5 + off[s][0] - cx) * inv;
                dy = ((double)y + 0.5 + off[s][1] - cy) * inv;
                q = dx * dx + dy * dy;
                if (q >= 1.0) continue;
                q2 = q * q;
                sum += pow(1.0 - q, CI_FALLOFF) * (1.0 - q2 * q2);
            }
            if (sum <= 0.0) continue;
            canvas_blend_px(c, x, y, 255, 255, 255, sum * 0.25 * k);
        }
    }
}
