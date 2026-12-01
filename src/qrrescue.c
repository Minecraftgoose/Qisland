/* qrrescue.c — 圆点或圆角定位角会量小 capstone，重采样后按候选尺寸解码 */
#include "qrrescue.h"

#define QR_RAD_RATIO   0.30
#define QR_BLACK_MIN   35
#define QR_TRIES_MAX   600

typedef struct { double m[9]; } Hom;

/* 四角求完整单应，(u,v) 属于 0..1 映射到屏幕像素 */
static int hom_solve(double A[8][9], double o[8])
{
    int i, j, k;
    for (i = 0; i < 8; i++) {
        int p = i;
        for (k = i + 1; k < 8; k++)
            if (fabs(A[k][i]) > fabs(A[p][i])) p = k;
        if (p != i)
            for (j = 0; j <= 8; j++) {
                double t = A[i][j]; A[i][j] = A[p][j]; A[p][j] = t;
            }
        if (fabs(A[i][i]) < 1e-12) return 0;
        for (k = i + 1; k < 8; k++) {
            double f = A[k][i] / A[i][i];
            for (j = i; j <= 8; j++) A[k][j] -= f * A[i][j];
        }
    }
    for (i = 7; i >= 0; i--) {
        double s = A[i][8];
        for (j = i + 1; j < 8; j++) s -= A[i][j] * o[j];
        o[i] = s / A[i][i];
    }
    return 1;
}

static int hom_make(const struct quirc_point c[4], Hom *H)
{
    static const double uu[4] = { 0, 1, 1, 0 };
    static const double vv[4] = { 0, 0, 1, 1 };
    double A[8][9], o[8];
    int i, j;
    ZeroMemory(A, sizeof(A));
    for (i = 0; i < 4; i++) {
        double u = uu[i], v = vv[i];
        double X = (double)c[i].x, Y = (double)c[i].y;
        double *r1 = A[2 * i], *r2 = A[2 * i + 1];
        r1[0] = u; r1[1] = v; r1[2] = 1;
        r1[6] = -X * u; r1[7] = -X * v; r1[8] = X;
        r2[3] = u; r2[4] = v; r2[5] = 1;
        r2[6] = -Y * u; r2[7] = -Y * v; r2[8] = Y;
    }
    if (!hom_solve(A, o)) return 0;
    for (j = 0; j < 8; j++) H->m[j] = o[j];
    H->m[8] = 1.0;
    return 1;
}

static void hom_map(const Hom *H, double u, double v, double *x, double *y)
{
    double w = H->m[6] * u + H->m[7] * v + H->m[8];
    *x = (H->m[0] * u + H->m[1] * v + H->m[2]) / w;
    *y = (H->m[3] * u + H->m[4] * v + H->m[5]) / w;
}

/* 圆点只占模块中央，取一小片区域投票比单点采样稳 */
static int sample_cell(const uint8_t *gray, int W, int H,
                       double px, double py, int rad, int threshold)
{
    int x0 = (int)floor(px - rad), x1 = (int)ceil(px + rad);
    int y0 = (int)floor(py - rad), y1 = (int)ceil(py + rad);
    int tot = 0, blk = 0, x, y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            double dx = (double)x + 0.5 - px, dy = (double)y + 0.5 - py;
            if (dx * dx + dy * dy > (double)rad * rad) continue;
            tot++;
            if (gray[y * W + x] < threshold) blk++;
        }
    }
    return tot > 0 && blk * 100 > tot * QR_BLACK_MIN;
}

/* 整图 Otsu，灰阶不一定是纯黑白时也能定阈值 */
static int otsu_threshold(const uint8_t *gray, int W, int H)
{
    size_t hist[256], total, k;
    double sumAll = 0.0, sumB = 0.0, q1 = 0.0, best = 0.0;
    int i, th = 128;
    ZeroMemory(hist, sizeof(hist));
    total = (size_t)W * (size_t)H;
    for (k = 0; k < total; k++) hist[gray[k]]++;
    for (i = 0; i < 256; i++) sumAll += (double)i * hist[i];
    for (i = 0; i < 256; i++) {
        double q2, m1, m2, v;
        q1 += (double)hist[i];
        if (q1 == 0.0) continue;
        q2 = (double)total - q1;
        if (q2 == 0.0) break;
        sumB += (double)i * hist[i];
        m1 = sumB / q1;
        m2 = (sumAll - sumB) / q2;
        v = (m1 - m2) * (m1 - m2) * q1 * q2;
        if (v >= best) { best = v; th = i; }
    }
    return th + 1 < 256 ? th + 1 : 255;
}

static int try_grid(const uint8_t *gray, int W, int H, int threshold,
                    const struct quirc_point c[4], int s,
                    struct quirc_data *out)
{
    Hom hom;
    struct quirc_code nc;
    quirc_decode_error_t err;
    double wide, px, py;
    int x, y, rad;

    if (!hom_make(c, &hom)) return 0;
    wide = (fabs((double)(c[1].x - c[0].x)) +
            fabs((double)(c[2].x - c[3].x))) * 0.5;
    if (wide < 20.0) return 0;
    rad = (int)fmax(1.0, wide / s * QR_RAD_RATIO);

    ZeroMemory(&nc, sizeof(nc));
    memcpy(nc.corners, c, sizeof(nc.corners));
    nc.size = s;
    for (y = 0; y < s; y++) {
        for (x = 0; x < s; x++) {
            double u = ((double)x + 0.5) / s, v = ((double)y + 0.5) / s;
            int p = y * s + x;
            hom_map(&hom, u, v, &px, &py);
            if (sample_cell(gray, W, H, px, py, rad, threshold))
                nc.cell_bitmap[p >> 3] |= (uint8_t)(1u << (p & 7));
        }
    }
    err = quirc_decode(&nc, out);
    if (err) {
        quirc_flip(&nc);
        err = quirc_decode(&nc, out);
    }
    return err == QUIRC_SUCCESS;
}

int qrs_rescue_grid(struct quirc *qr, int idx,
                    const uint8_t *gray, int W, int H, int threshold,
                    struct quirc_data *out,
                    struct quirc_point corners[4], int *gridSize,
                    int *budget)
{
    static const double offs[7] = { 0, -2, 2, -4, 4, -6, 6 };
    static const double ks[5]   = { 1.0, 1.03, 0.97, 1.06, 0.94 };
    struct quirc_code orig;
    int sizes[8], base[8], si, oi, oj, ki, z, tries = 0;
    double cx = 0.0, cy = 0.0;

    if (threshold <= 0) threshold = otsu_threshold(gray, W, H);
    quirc_extract(qr, idx, &orig);
    if (orig.size < 21 || orig.size > 57) return 0;
    for (z = 0; z < 4; z++) {
        cx += (double)orig.corners[z].x / 4.0;
        cy += (double)orig.corners[z].y / 4.0;
    }
    base[0] = orig.size - 4;  base[1] = orig.size;
    base[2] = orig.size - 8;  base[3] = orig.size + 4;
    base[4] = orig.size - 12; base[5] = orig.size + 8;
    base[6] = 21;             base[7] = 25;
    for (z = 0; z < 8; z++) sizes[z] = (base[z] >= 21 && base[z] <= 57) ? base[z] : 21;

    for (si = 0; si < 8; si++) {
        int s = sizes[si];
        for (oi = 0; oi < 7; oi++) {
            for (oj = 0; oj < 7; oj++) {
                for (ki = 0; ki < 5; ki++) {
                    struct quirc_point c[4];
                    double ox = offs[oi], oy = offs[oj], k = ks[ki];
                    for (z = 0; z < 4; z++) {
                        c[z].x = (int)(cx + (orig.corners[z].x - cx) * k + ox + 0.5);
                        c[z].y = (int)(cy + (orig.corners[z].y - cy) * k + oy + 0.5);
                    }
                    if (*budget <= 0 || ++tries > QR_TRIES_MAX) return 0;
                    (*budget)--;
                    if (try_grid(gray, W, H, threshold, c, s, out)) {
                        memcpy(corners, c, sizeof(c));
                        *gridSize = s;
                        return 1;
                    }
                }
            }
        }
    }
    return 0;
}
