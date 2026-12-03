/* font.c — 字形覆盖率渲染 */
#include "font.h"
#include "config.h"
#include "icons.h"
#include "font_dl.h"

static HFONT make_ui_font(int px, const WCHAR *face)
{
    return CreateFontW(px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

static int make_dib(int w, int h, HDC *dc, HBITMAP *bmp, void **bits)
{
    BITMAPINFO bi;
    HDC s;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    s = GetDC(NULL);
    *dc = CreateCompatibleDC(s);
    ReleaseDC(NULL, s);
    if (!*dc) return 0;
    *bmp = CreateDIBSection(*dc, &bi, DIB_RGB_COLORS, bits, NULL, 0);
    if (!*bmp) { DeleteDC(*dc); *dc = NULL; return 0; }
    SelectObject(*dc, *bmp);
    return 1;
}

static void build_asset_path(WCHAR *out, size_t cap, const WCHAR *rel)
{
    WCHAR mod[MAX_PATH];
    DWORD n;
    WCHAR *slash;
    n = GetModuleFileNameW(NULL, mod, MAX_PATH);
    if (!n) { wcsncpy(out, rel, cap - 1); out[cap - 1] = 0; return; }
    mod[n] = 0;
    slash = wcsrchr(mod, L'\\');
    if (slash) *(slash + 1) = 0;
    _snwprintf(out, (int)cap, L"%s%s", mod, rel);
    out[cap - 1] = 0;
}

static unsigned int str_hash(const WCHAR *s)
{
    unsigned int h = 2166136261u;
    while (*s) { h ^= (unsigned int)(*s++); h *= 16777619u; }
    return h;
}

/* 以 SS 倍字号把字符串画进临时 DIB，返回降采样后的覆盖率位图 */
static GlyphMask *rasterize(FontSet *f, const WCHAR *s, int len, int px,
                            int kind, const WCHAR *face, unsigned int key)
{
    HFONT big = NULL, old;
    SIZE sz;
    int bigPx, sw, sh, ow, oh, ox, oy, i, j;
    unsigned char *bits = (unsigned char *)f->tmpBits;
    GlyphMask *m;

    for (i = 0; i < f->cacheN; i++) {
        m = &f->cache[i];
        if (m->key == key && m->px == px && m->kind == kind) return m;
    }
    if (f->cacheN >= GLYPH_CACHE_MAX) {
        for (i = 0; i < f->cacheN; i++) free(f->cache[i].cov);
        f->cacheN = 0;
    }

    bigPx = px * GLYPH_SS;
    {
        int wt = (kind == 1) ? FW_HEAVY :
                 (kind == 3) ? FW_NORMAL : FW_SEMIBOLD;
        big = CreateFontW(bigPx, 0, 0, 0,
                      wt,
                      FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                      ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                      face);
    }
    if (!big) return NULL;
    old = (HFONT)SelectObject(f->tmpDC, big);

    if (!GetTextExtentPoint32W(f->tmpDC, s, len, &sz)) {
        SelectObject(f->tmpDC, old); DeleteObject(big); return NULL;
    }
    sw = sz.cx + 8; sh = sz.cy + 8;
    if (sw > FONT_TMP_W) sw = FONT_TMP_W;
    if (sh > FONT_TMP_H) sh = FONT_TMP_H;

    for (oy = 0; oy < sh; oy++)
        memset(bits + ((size_t)oy * (size_t)FONT_TMP_W) * 4, 0,
               (size_t)sw * 4);

    SetBkMode(f->tmpDC, TRANSPARENT);
    SetTextColor(f->tmpDC, RGB(255, 255, 255));
    ExtTextOutW(f->tmpDC, 4, 4, 0, NULL, s, len, NULL);

    ow = (sw + GLYPH_SS - 1) / GLYPH_SS;
    oh = (sh + GLYPH_SS - 1) / GLYPH_SS;
    m = &f->cache[f->cacheN++];
    ZeroMemory(m, sizeof(*m));
    m->key = key; m->px = px; m->kind = kind;
    m->w = ow; m->h = oh;
    m->cov = (float *)calloc((size_t)ow * (size_t)oh, sizeof(float));
    if (!m->cov) {
        SelectObject(f->tmpDC, old); DeleteObject(big);
        f->cacheN--; return NULL;
    }
    for (oy = 0; oy < oh; oy++) {
        for (ox = 0; ox < ow; ox++) {
            double acc = 0.0;
            for (j = 0; j < GLYPH_SS; j++) {
                int sy = oy * GLYPH_SS + j;
                const unsigned char *row;
                if (sy >= sh) continue;
                row = bits + ((size_t)sy * (size_t)FONT_TMP_W) * 4;
                for (i = 0; i < GLYPH_SS; i++) {
                    int sx = ox * GLYPH_SS + i;
                    const unsigned char *p;
                    if (sx >= sw) continue;
                    p = row + (size_t)sx * 4;
                    acc += (double)(p[0] + p[1] + p[2]) / (3.0 * 255.0);
                }
            }
            m->cov[(size_t)oy * (size_t)ow + (size_t)ox] =
                (float)(acc / (double)(GLYPH_SS * GLYPH_SS));
        }
    }
    SelectObject(f->tmpDC, old);
    DeleteObject(big);
    return m;
}

static int probe_face(FontSet *f, const WCHAR *face)
{
    WCHAR ch[2];
    HFONT hf, old;
    SIZE sz;
    unsigned char *bits = (unsigned char *)f->tmpBits;
    int x, y, lit = 0, center = 0, total = 0;
    int sw, sh;

    ch[0] = (WCHAR)FA_PLAY; ch[1] = 0;
    hf = CreateFontW(32 * GLYPH_SS, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    if (!hf) return 0;
    old = (HFONT)SelectObject(f->tmpDC, hf);
    if (!GetTextExtentPoint32W(f->tmpDC, ch, 1, &sz)) {
        SelectObject(f->tmpDC, old); DeleteObject(hf); return 0;
    }
    sw = sz.cx + 8; sh = sz.cy + 8;
    if (sw > FONT_TMP_W) sw = FONT_TMP_W;
    if (sh > FONT_TMP_H) sh = FONT_TMP_H;
    for (y = 0; y < sh; y++)
        memset(bits + ((size_t)y * (size_t)FONT_TMP_W) * 4, 0, (size_t)sw * 4);
    SetBkMode(f->tmpDC, TRANSPARENT);
    SetTextColor(f->tmpDC, RGB(255, 255, 255));
    ExtTextOutW(f->tmpDC, 4, 4, 0, NULL, ch, 1, NULL);

    for (y = 0; y < sh; y++)
        for (x = 0; x < sw; x++) {
            const unsigned char *p = bits +
                ((size_t)y * (size_t)FONT_TMP_W + (size_t)x) * 4;
            int v = (p[0] + p[1] + p[2]) / 3;
            total++;
            if (v > 40) {
                lit++;
                if (x > sw / 3 && x < sw * 2 / 3 &&
                    y > sh / 3 && y < sh * 2 / 3) center++;
            }
        }
    SelectObject(f->tmpDC, old);
    DeleteObject(hf);
    return (lit > total / 40) && (center > lit / 8);
}

static int face_available(FontSet *f, const WCHAR *face)
{
    HFONT hf, old;
    WCHAR got[LF_FACESIZE];
    int ok;
    hf = CreateFontW(24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    if (!hf) return 0;
    old = (HFONT)SelectObject(f->tmpDC, hf);
    GetTextFaceW(f->tmpDC, LF_FACESIZE, got);
    SelectObject(f->tmpDC, old);
    DeleteObject(hf);
    ok = (_wcsicmp(got, face) == 0);
    return ok;
}

double g_ui_u = 1.0;

int font_init(FontSet *f, double u)
{
    static const WCHAR *cands[2] = { FA_FACE_NAMEID1, FA_FACE_TYPO };
    ZeroMemory(f, sizeof(*f));
    f->u = u;
    g_ui_u = u;

    if (!make_dib(FONT_TMP_W, FONT_TMP_H, &f->tmpDC, &f->tmpBmp, &f->tmpBits))
        return 0;

    build_asset_path(f->fontPath, MAX_PATH, FA_FONT_FILE);
    {
        WCHAR cache[MAX_PATH], inst[MAX_PATH];
        const WCHAR *cands[2];
        int i;
        font_dl_cache_path(cache, MAX_PATH);
        build_asset_path(inst, MAX_PATH, OPPO_FONT_FILE);
        cands[0] = cache;
        cands[1] = inst;
        for (i = 0; i < 2; i++) {
            wcscpy(f->oppoPath, cands[i]);
            f->oppoLoaded = AddFontResourceExW(cands[i], FR_PRIVATE, 0);
            if (f->oppoLoaded > 0) break;
        }
    }
    f->loaded = AddFontResourceExW(f->fontPath, FR_PRIVATE, 0);

    wcscpy(f->textFace, FONT_FACE_FALLBACK);
    wcscpy(f->cjkFace,  FONT_FACE_FALLBACK_CJK);
    if (f->oppoLoaded > 0 && face_available(f, OPPO_FACE)) {
        wcscpy(f->textFace, OPPO_FACE);
        wcscpy(f->cjkFace,  OPPO_FACE);
        f->oppoOK = 1;
    }

    f->uiClock = make_ui_font((int)(20 * u + 0.5), f->textFace);
    f->uiSmall = make_ui_font((int)(12 * u + 0.5), f->textFace);
    f->uiMid   = make_ui_font((int)(16 * u + 0.5), f->textFace);
    f->uiBig   = make_ui_font((int)(20 * u + 0.5), f->textFace);
    if (!f->uiClock || !f->uiSmall || !f->uiMid || !f->uiBig) return 0;

    wcscpy(f->face, FA_FACE_NAMEID1);
    if (f->loaded > 0) {
        for (int i = 0; i < 2; i++) {
            if (probe_face(f, cands[i])) {
                wcscpy(f->face, cands[i]);
                f->faOK = 1;
                break;
            }
        }
    }
    return 1;
}

void font_shutdown(FontSet *f)
{
    for (int i = 0; i < f->cacheN; i++) free(f->cache[i].cov);
    f->cacheN = 0;
    if (f->uiClock) DeleteObject(f->uiClock);
    if (f->uiSmall) DeleteObject(f->uiSmall);
    if (f->uiMid)   DeleteObject(f->uiMid);
    if (f->uiBig)   DeleteObject(f->uiBig);
    if (f->measureFont) { DeleteObject(f->measureFont); f->measureFont = NULL; }
    if (f->tmpBmp) DeleteObject(f->tmpBmp);
    if (f->tmpDC)  DeleteDC(f->tmpDC);
    if (f->loaded > 0)
        RemoveFontResourceExW(f->fontPath, FR_PRIVATE, 0);
    if (f->oppoLoaded > 0)
        RemoveFontResourceExW(f->oppoPath, FR_PRIVATE, 0);
}

static void blit_mask(FontSet *f, Canvas *c, GlyphMask *m,
                      double x, double y, int align,
                      int cr, int cg, int cb, double k)
{
    int dx = (int)(x + 0.5), dy = (int)(y + 0.5);
    if (align == 1) dx -= m->w / 2;
    else if (align == 2) dx -= m->w;
    for (int oy = 0; oy < m->h; oy++)
        for (int ox = 0; ox < m->w; ox++) {
            double cov = (double)m->cov[(size_t)oy * (size_t)m->w + (size_t)ox];
            if (cov > 0.0)
                canvas_blend_px(c, dx + ox, dy + oy, cr, cg, cb, cov * k);
        }
}

void font_draw_icon(FontSet *f, Canvas *c, unsigned int cp, int px,
                    double x, double y, int align,
                    int cr, int cg, int cb, double k)
{
    WCHAR ch[2];
    GlyphMask *m;
    if (k <= 0.002 || !f->faOK) return;
    ch[0] = (WCHAR)cp; ch[1] = 0;
    m = rasterize(f, ch, 1, px, 1, f->face, cp);
    if (m) blit_mask(f, c, m, x, y - (double)m->h * 0.5,
                     align, cr, cg, cb, k);
}

/* 旋转覆盖率采样：源图以像素中心取双线性，越界为 0 */
static double cov_rot(const GlyphMask *m, double sx, double sy)
{
    double u = sx - 0.5, v = sy - 0.5;
    int x0 = (int)floor(u), y0 = (int)floor(v);
    double fx = u - x0, fy = v - y0, a, b, c, d;
    if (x0 < -1 || y0 < -1 || x0 > m->w || y0 > m->h) return 0.0;
#define CV(xx, yy) (((xx) >= 0 && (xx) < m->w && (yy) >= 0 && (yy) < m->h) \
                    ? (double)m->cov[(size_t)(yy) * m->w + (xx)] : 0.0)
    a = CV(x0, y0); b = CV(x0 + 1, y0);
    c = CV(x0, y0 + 1); d = CV(x0 + 1, y0 + 1);
#undef CV
    return (a * (1.0 - fx) + b * fx) * (1.0 - fy) +
           (c * (1.0 - fx) + d * fx) * fy;
}

/* 绕 (cx,cy) 旋转 rad 弧度绘制单码点 FA 图标，摆动动画用 */
void font_draw_icon_rot(FontSet *f, Canvas *c, unsigned int cp, int px,
                        double cx, double cy, double rad,
                        int cr, int cg, int cb, double k)
{
    WCHAR ch[2];
    GlyphMask *m;
    double cs, sn, hw, hh, ex, ey, dx, dy, cov;
    int x0, y0, x1, y1, xx, yy;

    if (k <= 0.002 || !f->faOK) return;
    ch[0] = (WCHAR)cp; ch[1] = 0;
    m = rasterize(f, ch, 1, px, 1, f->face, cp);
    if (!m || m->w < 1 || m->h < 1) return;

    cs = cos(rad); sn = sin(rad);
    hw = (double)m->w * 0.5; hh = (double)m->h * 0.5;
    ex = fabs(cs) * hw + fabs(sn) * hh;
    ey = fabs(sn) * hw + fabs(cs) * hh;
    x0 = (int)(cx - ex - 1.0); x1 = (int)(cx + ex + 2.0);
    y0 = (int)(cy - ey - 1.0); y1 = (int)(cy + ey + 2.0);

    for (yy = y0; yy <= y1; yy++) {
        for (xx = x0; xx <= x1; xx++) {
            dx = (double)xx + 0.5 - cx;
            dy = (double)yy + 0.5 - cy;
            cov = cov_rot(m, cs * dx + sn * dy + hw,
                          -sn * dx + cs * dy + hh);
            if (cov > 0.002)
                canvas_blend_px(c, xx, yy, cr, cg, cb, cov * k);
        }
    }
}

static void draw_text_face(FontSet *f, Canvas *c, const WCHAR *s, int px,
                           int kind, const WCHAR *face,
                           double x, double y, int align,
                           int cr, int cg, int cb, double k)
{
    GlyphMask *m;
    int len;
    unsigned int key;
    if (k <= 0.002 || !s || !s[0]) return;
    len = (int)wcslen(s);
    key = str_hash(s) ^ ((unsigned int)kind << 24);
    m = rasterize(f, s, len, px, kind, face, key);
    if (m) blit_mask(f, c, m, x, y - (double)m->h * 0.5,
                     align, cr, cg, cb, k);
}

void font_draw_text(FontSet *f, Canvas *c, const WCHAR *s, int px,
                    double x, double y, int align,
                    int cr, int cg, int cb, double k)
{
    draw_text_face(f, c, s, px, 0, f->textFace, x, y, align, cr, cg, cb, k);
}

void font_draw_label(FontSet *f, Canvas *c, const WCHAR *s, int px,
                     double x, double y, int align,
                     int cr, int cg, int cb, double k)
{
    draw_text_face(f, c, s, px, 2, f->cjkFace, x, y, align, cr, cg, cb, k);
}

void font_draw_note(FontSet *f, Canvas *c, const WCHAR *s, int px,
                    double x, double y, int align,
                    int cr, int cg, int cb, double k)
{
    draw_text_face(f, c, s, px, 3, f->cjkFace, x, y, align, cr, cg, cb, k);
}

int font_measure(FontSet *f, const WCHAR *s, int len, int px, int kind)
{
    HFONT old;
    SIZE sz;
    int wt;
    if (!f->tmpDC || !s || len <= 0 || px < 1) return 0;
    wt = (kind == 1) ? FW_HEAVY : (kind == 3) ? FW_NORMAL : FW_SEMIBOLD;
    if (!f->measureFont || f->measurePx != px || f->measureKind != kind) {
        HFONT nf = CreateFontW(px, 0, 0, 0, wt,
                               FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                               (kind == 2 || kind == 3) ? f->cjkFace : f->textFace);
        if (!nf) return 0;
        if (f->measureFont) DeleteObject(f->measureFont);
        f->measureFont = nf;
        f->measurePx = px; f->measureKind = kind;
    }
    old = (HFONT)SelectObject(f->tmpDC, f->measureFont);
    if (!GetTextExtentPoint32W(f->tmpDC, s, len, &sz)) sz.cx = 0;
    SelectObject(f->tmpDC, old);
    return sz.cx;
}

int font_oppo_ok(const FontSet *f) { return f->oppoOK; }
const WCHAR *font_text_face(const FontSet *f) { return f->textFace; }
int font_fa_ok(const FontSet *f) { return f->faOK; }
const WCHAR *font_fa_face(const FontSet *f) { return f->face; }
