/* ui.c — 界面文字只出现在 AGENTS.md 封闭清单登记的位置 */
#include "ui.h"
#include "app.h"
#include "config.h"
#include "icons.h"
#include "canvas.h"
#include "font.h"
#include "glow.h"
#include "sys.h"
#include "anim.h"
#include "countdown.h"
#include "note.h"
#include "perf.h"
#include "date.h"
#include "cards.h"
#include "notify.h"
#include "tooltip.h"
#include "settings.h"
#include "about.h"
#include "capsuleicon.h"
#include "input.h"
#include "update.h"
#include "audio.h"
#include "window.h"
#include "memopt.h"
#include "qrscan.h"
#include "qrmark.h"
#include "alarm.h"
#include "ringplay.h"

typedef struct { double x, y, w, h; } DBox;

typedef struct {
    double W, H, L;
    DBox wheel, hide, bri, vol, task, play, reset;
    DBox num[3], colon[2];
    DBox title, hint, pageTitle, sVol, sBri, note, hdots;
    DBox clip, clipClear;                 /* 剪贴板历史内容区 / 清空图标 */
    DBox memRing;                         /* 性能页内存圆环：与 perf_draw 同源 */
    QrsBoxes qrs;                         /* 扫码中岛：绘制与命中同源 */
    DlBoxes dl;                            /* 下载器中岛：绘制与命中同源 */
    AlarmBoxes alarm;                      /* 闹钟中岛：绘制与命中同源 */
    double dotsPitch;                     /* 横点间距（= 竖点间距，带密集上限） */
    DBox notify, notifyClose;             /* 即时通知卡片本体 / 普通通知右上角关闭 */
    DBox notifySnooze, notifyStop;        /* 闹钟通知右侧两个按钮 */
    SetBoxes set;                         /* 设置页：绘制与命中同源的稳定几何 */
    int iconPx, numPx, titlePx;
} Boxes;

/* 按卡片表的渲染器分派，不再靠 view 编号区间硬判。 新增的留空卡（DRAW_EMPTY）什么都不画，也不注册可点控件。 */
static int timer_view(int v) { return cards_draw(v) == DRAW_TIMER; }
static int note_view(int v)  { return cards_draw(v) == DRAW_NOTE;  }
static int perf_view(int v)  { return cards_draw(v) == DRAW_PERF;  }
static int empty_view(int v) { return cards_draw(v) == DRAW_EMPTY; }
static int clip_view(int v)  { return cards_draw(v) == DRAW_CLIP; }
static int date_view(int v)  { return cards_draw(v) == DRAW_DATE; }
static int settings_view(int v) { return cards_draw(v) == DRAW_SETTINGS; }
static int qrs_view(int v)      { return cards_draw(v) == DRAW_QRS; }
static int dl_view(int v)       { return cards_draw(v) == DRAW_DL; }
static int alarm_view(int v)    { return cards_draw(v) == DRAW_ALARM; }

static int hdots_on(int v)
{
    return cards_is_hgroup(cards_group(v)) &&
           cards_vdot(v) == CARDS_VDOTS - 1;
}

/* 竖点间距：wheel 区高 = 0.80H，4 个点跨 0.55 → pitch = 0.80H*0.55/3。 横点直接用这个 pitch，大岛上钳到上限保持「密集」。 */
double ui_dots_pitch(double cardH, double u)
{
    double p = cardH * 0.80 * (HDOTS_P1 - HDOTS_P0) /
               (double)(CARDS_VDOTS - 1);
    double cap = HDOTS_PITCH_MAX * (u > 0.0 ? u : 1.0);
    return p < cap ? p : cap;
}

void ui_hdots_center(double L, double W, double H, double pitch,
                     int n, int i, double *cx, double *cy)
{
    double mid = L + W * 0.5;
    /* n 个点以 mid 为对称中心：i=0 → -(n-1)/2*pitch，i=n-1 → +(n-1)/2*pitch */
    *cx = mid + ((double)i - (double)(n - 1) * 0.5) * pitch;
    *cy = H * HDOTS_Y;
}

/* 第 i 个横向圆点的中心：与绘制 / 命中 / 测试同源 */
static void hdots_center(const Boxes *b, int n, int i, double *cx, double *cy)
{
    ui_hdots_center(b->L, b->W, b->H, b->dotsPitch, n, i, cx, cy);
}

/* 点 x 最接近第几个圆点（点击跳卡用，和绘制同源） */
static int hdots_slot(const Boxes *b, int n, int x)
{
    int i, best = 0;
    double bd = 1e18;
    for (i = 0; i < n; i++) {
        double cx, cy, d;
        hdots_center(b, n, i, &cx, &cy);
        d = fabs((double)x - cx);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* 第 i 个竖向圆点的中心：竖点绘制与点击跳卡共用，不会错位。 */
static void vdots_center(const Boxes *b, int i, double *cy)
{
    *cy = b->wheel.y + b->wheel.h *
          (HDOTS_P0 + (HDOTS_P1 - HDOTS_P0) *
           (double)i / (double)(CARDS_VDOTS - 1));
}

/* 点 y 最接近第几个竖点（与底部横点的 hdots_slot 对称） */
static int vdots_slot(const Boxes *b, int y)
{
    int i, best = 0;
    double bd = 1e18;
    for (i = 0; i < CARDS_VDOTS; i++) {
        double cy, d;
        vdots_center(b, i, &cy);
        d = fabs((double)y - cy);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static DBox s2d(SBox s)
{
    DBox d;
    d.x = s.x; d.y = s.y; d.w = s.w; d.h = s.h;
    return d;
}

static DBox d2d(DlBoxR s)
{
    DBox d;
    d.x = s.x; d.y = s.y; d.w = s.w; d.h = s.h;
    return d;
}

static DBox q2d(QrsBox s)
{
    DBox d;
    d.x = s.x; d.y = s.y; d.w = s.w; d.h = s.h;
    return d;
}

static DBox a2d(AlarmBox s)
{
    DBox d;
    d.x = s.x; d.y = s.y; d.w = s.w; d.h = s.h;
    return d;
}

static RECT to_rect(DBox b)
{
    RECT r;
    r.left = (int)floor(b.x); r.top = (int)floor(b.y);
    r.right = (int)ceil(b.x + b.w); r.bottom = (int)ceil(b.y + b.h);
    return r;
}

static void compute(App *a, double W, double H, Boxes *b)
{
    double L = ((double)a->canvas.W - W) * 0.5;
    double gx, cw, ch, gy, gapx, gapy, tx, tw, gap, nw;
    
    double tw0, th0, tr0, W0, H0, L0;

    anim_view_size(&a->anim, a->ui.view, &tw0, &th0, &tr0);
    W0 = tw0 * a->u; H0 = th0 * a->u;
    L0 = ((double)a->canvas.W - W0) * 0.5;

    ZeroMemory(b, sizeof(*b));
    b->W = W; b->H = H; b->L = L;

    /* 内存圆环：与 perf_draw 共用同一个半径函数，命中框套住整圈 */
    {
        double rad  = perf_ring_radius(H0, a->u);
        double th   = rad * 0.20;
        double cy   = H0 * 0.445;
        double x0   = L0 + W0 * 0.112;
        double gap  = W0 * 0.026;
        double cx   = x0 + rad + (2.0 * rad + gap);
        double half = rad + th * 0.5;
        b->memRing = (DBox){ cx - half, cy - half, 2.0 * half, 2.0 * half };
    }

    /* 最左竖条：滚轮切换热区 */
    b->wheel = (DBox){ L + 0.016 * W, H * 0.10, 0.078 * W, H * 0.80 };

    /* 2x2 图标按钮：与 3.html 的四格一一对应 左上隐藏 / 右上亮度 / 左下音量 / 右下 taskmgr（红箭头所指） */
    gx = L + 0.115 * W; cw = 0.125 * W; ch = H * 0.31;
    gy = H * 0.13; gapx = 0.018 * W; gapy = H * 0.07;
    b->hide = (DBox){ gx,             gy,             cw, ch };
    b->bri  = (DBox){ gx + cw + gapx, gy,             cw, ch };
    b->vol  = (DBox){ gx,             gy + ch + gapy, cw, ch };
    b->task = (DBox){ gx + cw + gapx, gy + ch + gapy, cw, ch };

    /* 标题 / 提示 / 数字 / 启动 / 重置 标题与提示都与读数区同宽、同中心，字号也相同（放大后的 titlePx）。 三行依次落在 0.07H / 0.29H / 0.46H，互不重叠。 */
    tx = L + 0.405 * W; tw = 0.360 * W;
    b->title = (DBox){ tx, H * 0.07, tw, H * 0.19 };
    b->hint  = (DBox){ tx, H * 0.29, tw, H * 0.15 };
    gap = COLON_GAP * W;                    /* 冒号就落在两个间隙里 */
    nw = (tw - 2.0 * gap) / 3.0;
    for (int i = 0; i < 3; i++) {
        b->num[i] = (DBox){ tx + (nw + gap) * (double)i, H * 0.46,
                            nw, H * 0.36 };
        if (i < 2)
            b->colon[i] = (DBox){ tx + (nw + gap) * (double)i + nw,
                                  H * 0.46, gap, H * 0.36 };
    }

    /* 模式 1：原计时器区换成上下两条滑块（音量 / 亮度）， 位置与三块读数占的区域一致，不挤到 2x2 四格 */
    {
        double sy = H * 0.40, sh = H * 0.22;
        b->sVol = (DBox){ tx, sy,             tw, sh };
        b->sBri = (DBox){ tx, sy + H * 0.24,  tw, sh };
    }

    
    
    b->pageTitle = (DBox){ L0 + 0.075 * W0, H0 * 0.02, 0.850 * W0, H0 * 0.15 };

    /* 便签视图：第一页的 2x2 四按钮不出现，整块卡片（除最左滚轮竖条） 全是文本区。 不画输入框边框、不画纸块，文字直接落在卡片本体上。 */
    b->note = (DBox){ L0 + 0.075 * W0, H0 * 0.19, 0.850 * W0, H0 * 0.75 };

    /* 剪贴板历史：内容区避开右侧清空图标与底部横排圆点（HDOTS_Y≈0.93H）。 条目文字直接落在卡片本体上。 */
    b->clip      = (DBox){ L0 + 0.105 * W0, H0 * 0.19, 0.790 * W0, H0 * 0.69 };
    b->clipClear = (DBox){ L0 + 0.905 * W0, H0 * 0.19, 0.055 * W0, H0 * 0.10 };

    /* 扫码中岛：标题 / 按钮 / 状态 / 结果列表都用标称尺寸，动画期间不重排 */
    b->qrs.title  = (QrsBox){ L0 + 0.105 * W0, H0 * 0.035, 0.790 * W0, H0 * 0.115 };
    b->qrs.btn    = (QrsBox){ L0 + 0.105 * W0, H0 * 0.175, 0.290 * W0, H0 * 0.125 };
    b->qrs.status = (QrsBox){ L0 + 0.420 * W0, H0 * 0.175, 0.475 * W0, H0 * 0.125 };
    b->qrs.list   = (QrsBox){ L0 + 0.105 * W0, H0 * 0.335, 0.790 * W0, H0 * 0.540 };

    /* 下载器中岛：标题 / 两行输入 / 进度按钮 / 全局任务列表 */
    b->dl.title     = (DlBoxR){ L0 + 0.105 * W0, H0 * 0.030, 0.790 * W0, H0 * 0.100 };
    b->dl.urlLabel  = (DlBoxR){ L0 + 0.105 * W0, H0 * 0.150, 0.155 * W0, H0 * 0.105 };
    b->dl.urlEdit   = (DlBoxR){ L0 + 0.265 * W0, H0 * 0.150, 0.630 * W0, H0 * 0.105 };
    b->dl.pathLabel = (DlBoxR){ L0 + 0.105 * W0, H0 * 0.275, 0.155 * W0, H0 * 0.105 };
    b->dl.pathEdit  = (DlBoxR){ L0 + 0.265 * W0, H0 * 0.275, 0.475 * W0, H0 * 0.105 };
    b->dl.pick      = (DlBoxR){ L0 + 0.755 * W0, H0 * 0.275, 0.140 * W0, H0 * 0.105 };
    b->dl.start     = (DlBoxR){ L0 + 0.105 * W0, H0 * 0.410, 0.790 * W0, H0 * 0.105 };
    b->dl.list      = (DlBoxR){ L0 + 0.105 * W0, H0 * 0.545, 0.790 * W0, H0 * 0.330 };

    /* 闹钟中岛：列表标题与左栏保持原规格，添加按钮为右下角正圆。
       编辑态按「左主右辅」重排：左侧整块大时间，右侧表单竖列，
       星期圆点横贯中部，完成作为唯一主行动按钮压住底边。 */
    b->alarm.title   = (AlarmBox){ L0 + 0.105 * W0, H0 * 0.030, 0.660 * W0, H0 * 0.100 };
    b->alarm.back    = (AlarmBox){ L0 + 0.795 * W0, H0 * 0.040, 0.100 * W0, H0 * 0.080 };
    /* 列表态：圆钮右缘贴到 0.945W0 靠近卡片边缘，列表右缘同步右移，
       二者间隙仍为 0.130W0 - d（与原版相同），底边与列表齐平。 */
    {
        double d = H0 * 0.18;
        double addRight  = 0.945 * W0;
        double listRight = addRight - 0.130 * W0;   /* = 0.815W0 */
        b->alarm.list = (AlarmBox){ L0 + 0.105 * W0, H0 * 0.160,
                                    listRight - 0.105 * W0, H0 * 0.720 };
        b->alarm.del  = (AlarmBox){ b->alarm.list.x + b->alarm.list.w - ALARM_DEL_W,
                                    b->alarm.list.y, ALARM_DEL_W, b->alarm.list.h };
        b->alarm.add  = (AlarmBox){ L0 + addRight - d,
                                    H0 * 0.880 - d, d, d };
    }
    /* 左上：大时间三块，占满上半左栏 */
    b->alarm.hour    = (AlarmBox){ L0 + 0.105 * W0, H0 * 0.150, 0.190 * W0, H0 * 0.270 };
    b->alarm.colon   = (AlarmBox){ L0 + 0.295 * W0, H0 * 0.150, 0.030 * W0, H0 * 0.270 };
    b->alarm.minute  = (AlarmBox){ L0 + 0.325 * W0, H0 * 0.150, 0.190 * W0, H0 * 0.270 };
    /* 右上：名称输入 → 铃声框，同一竖列对齐 */
    b->alarm.name    = (AlarmBox){ L0 + 0.575 * W0, H0 * 0.175, 0.320 * W0, H0 * 0.100 };
    b->alarm.ring    = (AlarmBox){ L0 + 0.575 * W0, H0 * 0.310, 0.320 * W0, H0 * 0.100 };
    /* 中部：星期圆点横贯，试听贴在右侧 */
    b->alarm.week    = (AlarmBox){ L0 + 0.105 * W0, H0 * 0.470, 0.580 * W0, H0 * 0.110 };
    b->alarm.preview = (AlarmBox){ L0 + 0.715 * W0, H0 * 0.480, 0.180 * W0, H0 * 0.090 };
    /* 底部：完成横贯，与列表态竖条底边齐平 */
    b->alarm.done    = (AlarmBox){ L0 + 0.105 * W0, H0 * 0.665, 0.790 * W0, H0 * 0.195 };

    b->play  = (DBox){ L + 0.865 * W, H * 0.46, 0.052 * W, H * 0.36 };
    b->reset = (DBox){ L + 0.925 * W, H * 0.46, 0.052 * W, H * 0.36 };

    /* 底部横向圆点命中区：以卡片水平中心为对称中心、按竖点间距铺开， 左右各扩一点便于点/滚。 圆点本身在 draw_hdots() 里按同一个 ui_hdots_center() 逐个画，不画任何轨道。 */
    {
        int n = 0;
        double span, half;
        if (hdots_on(a->ui.view))
            n = cards_group_count(cards_group(a->ui.view));
        b->dotsPitch = ui_dots_pitch(H, a->u);
        if (n < 1) n = 1;
        span = (double)(n - 1) * b->dotsPitch;
        half = HDOTS_R_ON + HDOTS_HIT_PAD_X;
        b->hdots = (DBox){ L + W * 0.5 - span * 0.5 - half,
                           H * HDOTS_Y - HDOTS_HIT_PAD,
                           span + 2.0 * half, HDOTS_HIT_PAD * 2.0 };
    }

    /* 即时通知：与小岛同尺寸； 左侧图标 + 右侧程序名/详细信息。 */
    /* 通知卡片同样用稳定尺寸：绘制(notify_draw)与命中区必须同源， 否则展开过冲期间关闭热区会和图标错位。 */
    b->notify      = (DBox){ L0 + 0.01 * W0, H0 * 0.06, 0.98 * W0, H0 * 0.88 };
    b->notifyClose = (DBox){ L0 + 0.905 * W0, H0 * 0.08, 0.080 * W0, H0 * 0.28 };
    /* 闹钟通知按钮：与 notify_draw 调同一个几何函数，命中不漂移 */
    {
        NBox sn, st;
        notify_alarm_boxes(W0, H0, L0, &sn, &st);
        b->notifySnooze = (DBox){ sn.x, sn.y, sn.w, sn.h };
        b->notifyStop   = (DBox){ st.x, st.y, st.w, st.h };
    }

    /* 设置页：与 date/clip/note 一样用目标态标称尺寸，动画期间不重排。 */
    settings_boxes(W0, H0, L0, &b->set);

    b->iconPx  = qs_iclamp((int)(H0 * 0.17), QS_PX(16), QS_PX(52));
    b->numPx   = qs_iclamp((int)(H0 * 0.28), QS_PX(22), QS_PX(64));
    b->titlePx = qs_iclamp((int)(H0 * TITLE_PX_RATIO), TITLE_PX_MIN, TITLE_PX_MAX);
}

static void draw_hdots(App *a, const Boxes *b, double k)
{
    Canvas *c = &a->canvas;
    CardGroup g = cards_group(a->ui.view);
    int n = cards_group_count(g);
    int cur = cards_slot(a->ui.view);
    int i;

    if (n <= 0) return;
    for (i = 0; i < n; i++) {
        double cx, cy;
        int on = (i == cur);
        hdots_center(b, n, i, &cx, &cy);
        canvas_disc(c, cx, cy, on ? HDOTS_R_ON : HDOTS_R_OFF,
                    on ? ACCENT_R : DIM_R,
                    on ? ACCENT_G : DIM_G,
                    on ? ACCENT_B : DIM_B,
                    on ? k : k * 0.65);
    }
}

/* 图标：FA 字形，缺失时降级为几何形状（同样用 SDF，无锯齿） */
static void icon(App *a, unsigned cp, int px, DBox box,
                 int cr, int cg, int cb, double k)
{
    double cx = box.x + box.w * 0.5;
    double cy = box.y + box.h * 0.5;
    if (font_fa_ok(&a->fonts)) {
        font_draw_icon(&a->fonts, &a->canvas, cp, px, cx, cy,
                       1, cr, cg, cb, k);
        return;
    }
    /* 降级 */
    {
        double r = px * 0.28;
        Canvas *c = &a->canvas;
        switch (cp) {
        case FA_PLAY:
            canvas_line(c, cx - r, cy - r, cx - r, cy + r, 2, cr, cg, cb, k);
            canvas_line(c, cx - r, cy - r, cx + r, cy, 2, cr, cg, cb, k);
            canvas_line(c, cx + r, cy, cx - r, cy + r, 2, cr, cg, cb, k);
            break;
        case FA_PAUSE:
            canvas_line(c, cx - r * 0.6, cy - r, cx - r * 0.6, cy + r, 3, cr, cg, cb, k);
            canvas_line(c, cx + r * 0.6, cy - r, cx + r * 0.6, cy + r, 3, cr, cg, cb, k);
            break;
        default:
            canvas_disc(c, cx, cy, r, cr, cg, cb, k * 0.55);
            canvas_frame(c, cx - r, cy - r, r * 2.0, r * 2.0, r * 0.5,
                         1.6, cr, cg, cb, k);
            break;
        }
    }
}

static void slider_geom(DBox b, double *iconW, double *x0, double *w)
{
    double iw = b.h * 0.85;
    double gap = 8.0;
    double ww;
    if (iw < 12.0) iw = 12.0;
    ww = b.w - iw - gap - 6.0;
    if (ww < 12.0) ww = 12.0;
    *iconW = iw;
    *x0 = b.x + iw + gap;
    *w = ww;
}

/* 计时器区的大滑块：左侧图标 + 圆角槽 + 填充 + 圆形把手。 只在计时器区域出现，与「按钮下方细滑轨」不是一回事（后者已删除）。 */
static void slider(App *a, DBox b, unsigned cp, double val,
                   int cr, int cg, int cb, double k)
{
    Canvas *c = &a->canvas;
    double iconW, x0, w;
    double th = 9.0;
    double y, cy, v;
    DBox ib;

    slider_geom(b, &iconW, &x0, &w);
    y = b.y + (b.h - th) * 0.5;
    cy = b.y + b.h * 0.5;
    v = qs_clamp(val, 0.0, 1.0);
    ib = (DBox){ b.x, b.y, iconW, b.h };

    icon(a, cp, qs_iclamp((int)(b.h * 0.62), QS_PX(12), QS_PX(34)), ib,
         cr, cg, cb, k);
    canvas_round(c, x0, y, w, th, th * 0.5,
                 TRACK_R, TRACK_G, TRACK_B, k);
    if (v > 0.0)
        canvas_round(c, x0, y, w * v, th, th * 0.5,
                     cr, cg, cb, k * 0.92);
    canvas_disc(c, x0 + w * v, cy, b.h * 0.24,
                INK_R, INK_G, INK_B, k);
}

static void add_hit(Ui *u, int id, DBox b)
{
    if (u->hitN >= (int)(sizeof(u->hits) / sizeof(u->hits[0]))) return;
    u->hits[u->hitN].rc = to_rect(b);
    u->hits[u->hitN].id = id;
    u->hitN++;
}

void ui_init(Ui *u)
{
    ZeroMemory(u, sizeof(*u));
    u->view = DEFAULT_VIEW;
    u->mode = 0;              /* 每次启动回到计时器 */
    u->hoverSeg = -1;
}

void ui_set_view(App *a, int v)
{
    v = qs_iclamp(v, 0, cards_count() - 1);
    if (v != a->ui.view) {
        if (a->note.editing) input_end(a);   /* 切档前先保存便签 */
        dlui_blur(a);                         /* 切档前收起下载器输入焦点 */
        alarm_name_blur(&a->alarm, a);        /* 切档前收起闹钟名称输入 */
        tooltip_hide(a);                     /* 气泡别指着上一张卡的按钮 */
        a->ui.view = v; a->dirty = 1;
        
        if (v == 0 && settings_collapse_on_first(&a->settings)) {
            a->anim.expanded = 0;
            a->hover = 1;
        }
    }
}

void ui_note_box(const App *a, NoteBox *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    box->x = b.note.x; box->y = b.note.y;
    box->w = b.note.w; box->h = b.note.h;
}

void ui_clip_box(const App *a, ClipBox *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    box->x = b.clip.x; box->y = b.clip.y;
    box->w = b.clip.w; box->h = b.clip.h;
}

void ui_clip_clear_box(const App *a, ClipBox *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    box->x = b.clipClear.x; box->y = b.clipClear.y;
    box->w = b.clipClear.w; box->h = b.clipClear.h;
}

void ui_dl_boxes(const App *a, DlBoxes *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    *box = b.dl;
}

void ui_qrs_boxes(const App *a, QrsBoxes *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    *box = b.qrs;
}

void ui_alarm_boxes(const App *a, AlarmBoxes *box)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    *box = b.alarm;
}

void ui_notify_boxes(const App *a, DBoxNotify *body, DBoxNotify *close)
{
    double w, h, r;
    Boxes b;
    anim_geometry(&a->anim, &w, &h, &r);
    compute((App *)a, w * a->u, h * a->u, &b);
    body->x = b.notify.x; body->y = b.notify.y;
    body->w = b.notify.w; body->h = b.notify.h;
    close->x = b.notifyClose.x; close->y = b.notifyClose.y;
    close->w = b.notifyClose.w; close->h = b.notifyClose.h;
}

void ui_relayout(App *a)
{
    double w, h, r;
    anim_geometry(&a->anim, &w, &h, &r);
    ui_layout(a, w * a->u, h * a->u);
}

void ui_layout(App *a, double W, double H)
{
    Boxes b;
    Ui *u = &a->ui;
    compute(a, W, H, &b);
    u->hitN = 0;
    SetRect(&u->wheelRect, 0, 0, 0, 0);
    SetRect(&u->hdotsRect, 0, 0, 0, 0);

    /* 即时通知：不注册任何导航热区（竖条 / 横点 / 卡片控件全部不响应）， 只有「点卡片关闭」与「右上角 xmark 关闭」。 通知不占竖点/横点。 */
    if (notify_active(&a->notify)) {
        if (a->notify.alarmMode) {
            add_hit(u, H_NOTIFY_SNOOZE, b.notifySnooze);   /* 子按钮先注册，优先命中 */
            add_hit(u, H_NOTIFY_STOP, b.notifyStop);
        } else {
            add_hit(u, H_NOTIFY_CLOSE, b.notifyClose);
        }
        add_hit(u, H_NOTIFY, b.notify);
        return;
    }

    
    if (hdots_on(a->ui.view)) {
        /* 横向组：底部一排圆点的命中区（滚轮 / 点击） */
        add_hit(u, H_HDOTS, b.hdots);
        u->hdotsRect = u->hits[u->hitN - 1].rc;
    } else {
        add_hit(u, H_WHEEL, b.wheel);
        u->wheelRect = u->hits[u->hitN - 1].rc;   /* 卡片最左侧 */
    }

    if (note_view(a->ui.view)) {
        /* 便签页只有文本区：第一页的 2x2 四按钮既看不见也不响应点击 */
        add_hit(u, H_NOTE, b.note);
    } else if (clip_view(a->ui.view)) {
        
        add_hit(u, H_CLIP, b.clip);
        if (clip_count(&a->clip) > 0) add_hit(u, H_CLIP_CLEAR, b.clipClear);
    } else if (settings_view(a->ui.view)) {
        
        static const int setIds[SET_SW_N] = {
            H_SET_LEAVE, H_SET_OUTSIDE, H_SET_FIRST,
            H_SET_NEVER, H_SET_AUTOSTART
        };
        int i;
        int tab = settings_tab(&a->settings);
        add_hit(u, H_SET_TAB_GEN,    s2d(b.set.tabGeneral));
        add_hit(u, H_SET_TAB_UPDATE, s2d(b.set.tabUpdate));
        add_hit(u, H_SET_TAB_ABOUT,  s2d(b.set.tabAbout));
        if (tab == SET_TAB_GENERAL) {
            for (i = 0; i < SET_SW_N; i++)
                add_hit(u, setIds[i], s2d(b.set.rows[i]));
        } else if (tab == SET_TAB_UPDATE) {
            add_hit(u, H_SET_UPDATE_BTN, s2d(b.set.updateBtn));
            for (i = 0; i < SET_DL_COUNT; i++)
                add_hit(u, H_SET_SRC_0 + i, s2d(b.set.srcBoxes[i]));
        } else {
            add_hit(u, H_ABOUT_REPO, s2d(b.set.aboutRepo));
        }
    } else if (perf_view(a->ui.view)) {
        add_hit(u, H_PERF_MEM_RING, b.memRing);
    } else if (qrs_view(a->ui.view)) {
        add_hit(u, H_QRS_SCAN, q2d(b.qrs.btn));
        add_hit(u, H_QRS_LIST, q2d(b.qrs.list));
    } else if (dl_view(a->ui.view)) {
        add_hit(u, H_DL_URL,   d2d(b.dl.urlEdit));
        add_hit(u, H_DL_PATH,  d2d(b.dl.pathEdit));
        add_hit(u, H_DL_PICK,  d2d(b.dl.pick));
        add_hit(u, H_DL_START, d2d(b.dl.start));
        add_hit(u, H_DL_LIST,  d2d(b.dl.list));
    } else if (alarm_view(a->ui.view)) {
        if (a->alarm.editing) {
            add_hit(u, H_ALARM_BACK,    a2d(b.alarm.back));
            add_hit(u, H_ALARM_NAME,    a2d(b.alarm.name));
            add_hit(u, H_ALARM_HOUR,    a2d(b.alarm.hour));
            add_hit(u, H_ALARM_MINUTE,  a2d(b.alarm.minute));
            add_hit(u, H_ALARM_WEEK,    a2d(b.alarm.week));
            add_hit(u, H_ALARM_RING,    a2d(b.alarm.ring));
            add_hit(u, H_ALARM_PREVIEW, a2d(b.alarm.preview));
            add_hit(u, H_ALARM_DONE,    a2d(b.alarm.done));
        } else {
            if (a->alarm.count < ALARM_MAX)
                add_hit(u, H_ALARM_ADD, a2d(b.alarm.add));
            add_hit(u, H_ALARM_DEL,  a2d(b.alarm.del));
            add_hit(u, H_ALARM_LIST, a2d(b.alarm.list));
        }
    } else if (empty_view(a->ui.view) || date_view(a->ui.view)) {
        /* 日期时钟页与留空卡只读，只保留最左竖条的滚轮切档热区 */
    } else {
        add_hit(u, H_HIDE,    b.hide);
        add_hit(u, H_BRI,     b.bri);
        add_hit(u, H_VOL,     b.vol);
        add_hit(u, H_TASKMGR, b.task);
        /* 启动 / 重置只属于倒计时读数：切到音量亮度双滑块后 既不画也不响应点击（2x2 四按钮与两条滑块保留）。 */
        if (u->mode == 0) {
            add_hit(u, H_PLAY,  b.play);
            add_hit(u, H_RESET, b.reset);
        }
        if (u->mode == 1) {
            add_hit(u, H_SLIDER_VOL, b.sVol);
            add_hit(u, H_SLIDER_BRI, b.sBri);
        } else {
            add_hit(u, H_NUM_H, b.num[0]);
            add_hit(u, H_NUM_M, b.num[1]);
            add_hit(u, H_NUM_S, b.num[2]);
        }
    }
}

void ui_draw(App *a, double W, double H, double k)
{
    Boxes b;
    Canvas *c = &a->canvas;
    Ui *u = &a->ui;
    Sys *s = &a->sys;
    Countdown *cd = &a->cd;
    
    double tw0, th0, tr0, W0, H0;
    anim_view_size(&a->anim, a->ui.view, &tw0, &th0, &tr0);
    W0 = tw0 * a->u; H0 = th0 * a->u;
    compute(a, W, H, &b);

    /* 即时通知：整张卡片换成通知内容，不画竖点/横点、不画任何导航指示。 文字政策：程序名 + 详细信息是通知内容本身，与性能页同属放开范围。 */
    if (notify_active(&a->notify)) {
        notify_draw(&a->notify, a, W0, H0, k);
        return;
    }

    /* 竖列圆点：只在竖向阶段显示。 一旦进入横向组，整列点不画 —— 改由底部横排圆点接管。
       中心与 vdots_slot() 同源，点第几个就跳到 vdot 相同的卡。 */
    if (!hdots_on(u->view)) {
        double cx = b.wheel.x + b.wheel.w * 0.5;
        int cur = cards_vdot(u->view);
        for (int i = 0; i < CARDS_VDOTS; i++) {
            double y;
            vdots_center(&b, i, &y);
            int on = (i == cur);
            canvas_disc(c, cx, y, on ? HDOTS_R_ON : HDOTS_R_OFF,
                        on ? ACCENT_R : DIM_R,
                        on ? ACCENT_G : DIM_G,
                        on ? ACCENT_B : DIM_B, on ? k : k * 0.65);
        }
    }

    /* 底部横排圆点：放在所有 early return 之前，留空卡 / 超大卡也照样有。 与竖列互斥，任一时刻只会出现其中一种。 */
    if (hdots_on(a->ui.view)) draw_hdots(a, &b, k);

    
    if (note_view(a->ui.view) || clip_view(a->ui.view)) {
        const WCHAR *t = note_view(a->ui.view) ? L"便签" : L"剪贴板";
        font_draw_label(&a->fonts, c, t, b.titlePx,
                        b.pageTitle.x + b.pageTitle.w * 0.5,
                        b.pageTitle.y + b.pageTitle.h * 0.5, 1,
                        DIM_R, DIM_G, DIM_B, k);
    }

    /* 第二张小岛：带秒时钟 + 农历 / 干支 / 节气 / 周数等日期信息。 W0/H0 是目标态标称尺寸，文字不随展开弹簧重排（AGENTS.md 第 4 节第 10 条）。 */
    if (date_view(a->ui.view)) {
        date_draw(&a->fonts, c, W0, H0, k);
        return;
    }

    /* 第四张小岛：性能监测。 圆环 + 数字 + 硬件信息。 */
    if (perf_view(a->ui.view)) {
        perf_draw(&a->perf, a, W0, H0, k);
        return;
    }

    /* 第一个中岛：剪贴板历史。 条目文字是数据本身，不是 UI 标签； */
    if (clip_view(a->ui.view)) {
        ClipBox cb;
        cb.x = b.clip.x; cb.y = b.clip.y;
        cb.w = b.clip.w; cb.h = b.clip.h;
        clip_draw(&a->clip, a, cb, k);
        if (clip_count(&a->clip) > 0) {
            double icx = b.clipClear.x + b.clipClear.w * 0.5;
            double icy = b.clipClear.y + b.clipClear.h * 0.5;
            ctl_glow_disc(&a->canvas, icx, icy, b.clipClear.h * 0.42,
                          CTL_GLOW_AMP * k * 0.55,
                          CTL_GLOW_CR, CTL_GLOW_CG, CTL_GLOW_CB);
            icon(a, FA_TRASH_CAN, qs_iclamp((int)(b.titlePx * 0.55), QS_PX(14), QS_PX(26)),
                 b.clipClear, DIM_R, DIM_G, DIM_B, k * 0.72);
        }
        return;
    }

    /* 第二个中岛：扫描屏幕二维码，识别结果可选。 */
    if (qrs_view(a->ui.view)) {
        qrs_draw(&a->qrscan, a, &b.qrs, k);
        return;
    }

    /* 闹钟中岛：设定时刻、重复模式与已设闹钟列表 */
    if (alarm_view(a->ui.view)) {
        alarm_draw(&a->alarm, a, &b.alarm, k);
        return;
    }

    /* 多线程下载器：全局任务面板 */
    if (dl_view(a->ui.view)) {
        dlui_draw(&a->dl, a, &b.dl, k);
        return;
    }

    /* 唯一的大岛 = 设置页：左右栏「通用 / 关于」。 横排圆点在上方已先画完，这里只画内容区并 return。 */
    if (settings_view(a->ui.view)) {
        double L0 = ((double)a->canvas.W - W0) * 0.5;
        settings_draw(a, W0, H0, L0, &b.set, k);
        return;
    }

    /* 留空卡：纯卡片形状 + 底部横排圆点，任何内容都不画。 横点在上方已先画完，这里 return 只裁掉内容区。 */
    if (empty_view(a->ui.view)) return;

    /* 2x2 四个图标属于计时器页，便签页 / 性能页 / 留空卡一个都不画。 仅图标，无框、无文字、无下方滑动条。 */
    if (timer_view(a->ui.view)) {
        icon(a, FA_HIDE, b.iconPx, b.hide, INK_R, INK_G, INK_B, k);
        icon(a, s->bri < 25 ? FA_BRIGHTNESS_LOW : FA_BRIGHTNESS,
             b.iconPx, b.bri, INK_R, INK_G, INK_B, k);
        icon(a, s->vol < 0.02 ? FA_VOLUME_MUTE :
             (s->vol < 0.35 ? FA_VOLUME_LOW : FA_VOLUME),
             b.iconPx, b.vol, INK_R, INK_G, INK_B, k);
        icon(a, FA_TASKMGR, b.iconPx, b.task, DIM_R, DIM_G, DIM_B, k);
    }

    if (note_view(a->ui.view)) {
        /* 便签：整块只有文字（和极淡的空态图标 / 滚动指示）， 没有读数、没有 play/reset、没有任何边框。 */
        NoteBox nb;
        nb.x = b.note.x; nb.y = b.note.y;
        nb.w = b.note.w; nb.h = b.note.h;
        note_draw(&a->note, a, nb, k);
        return;
    }

    if (u->mode == 0) {
        
        font_draw_label(&a->fonts, c, L"倒计时", b.titlePx,
                        b.title.x + b.title.w * 0.5,
                        b.title.y + b.title.h * 0.5, 1,
                        DIM_R, DIM_G, DIM_B, k);

        /* 用户本轮逐字点名的一行提示，与标题同字号、同全局字体、同一中心， 落在标题与读数之间的空行； 比标题淡一档，不抢读数。 */
        font_draw_label(&a->fonts, c, L"滚轮调整时间", b.titlePx,
                        b.hint.x + b.hint.w * 0.5,
                        b.hint.y + b.hint.h * 0.5, 1,
                        DIM_R, DIM_G, DIM_B, k * 0.80);

        /* HH:MM:SS 读数（数字 + 两个圆点冒号，都不是标签文字） */
        {
            double rem = countdown_remain(cd);
            int hh = (int)(rem / 3600.0);
            int mm = (int)((rem - hh * 3600.0) / 60.0);
            int ss = (int)(rem - hh * 3600.0 - mm * 60.0);
            WCHAR num[3][8];
            int nr = INK_R, ng = INK_G, nb_ = INK_B;
            double cy = b.num[0].y + b.num[0].h * 0.5;
            _snwprintf(num[0], 8, L"%02d", hh);
            _snwprintf(num[1], 8, L"%02d", mm);
            _snwprintf(num[2], 8, L"%02d", ss);
            for (int i = 0; i < 3; i++) {
                DBox bx = b.num[i];
                /* 悬浮段淡底：告诉用户滚轮会调这一段，纯视觉无文字 */
                if (u->hoverSeg == i)
                    canvas_round(c, bx.x, bx.y + bx.h * 0.08,
                                 bx.w, bx.h * 0.84, 8.0,
                                 HOVER_BG_R, HOVER_BG_G, HOVER_BG_B, k * 0.55);
                font_draw_text(&a->fonts, c, num[i], b.numPx,
                               bx.x + bx.w * 0.5, cy, 1,
                               nr, ng, nb_, k);
            }
            /* 冒号 = 每处上下两个圆点，SDF 绘制所以同样无锯齿 */
            for (int i = 0; i < 2; i++) {
                double ccx = b.colon[i].x + b.colon[i].w * 0.5;
                double rad = qs_clamp(b.numPx * 0.055, 1.6, 4.0);
                double dy  = b.numPx * 0.13;
                canvas_disc(c, ccx, cy - dy, rad, nr, ng, nb_, k * 0.9);
                canvas_disc(c, ccx, cy + dy, rad, nr, ng, nb_, k * 0.9);
            }
        }
    } else {
        
        {
            const WCHAR *t = L"亮度、音量调节";
            int px = b.titlePx;
            double cx = b.title.x + b.title.w * 0.5;
            double cy = b.title.y + b.title.h * 0.5;
            while (px > QS_PX(12) && font_measure(&a->fonts, t, (int)wcslen(t),
                                           px, 2) > b.title.w * 0.96)
                px--;
            font_draw_label(&a->fonts, c, t, px, cx, cy, 1,
                            DIM_R, DIM_G, DIM_B, k);
        }
        slider(a, b.sVol,
               s->vol < 0.02 ? FA_VOLUME_MUTE :
               (s->vol < 0.35 ? FA_VOLUME_LOW : FA_VOLUME),
               s->vol, ACCENT_R, ACCENT_G, ACCENT_B, k);
        slider(a, b.sBri,
               s->bri < 25 ? FA_BRIGHTNESS_LOW : FA_BRIGHTNESS,
               s->bri / 100.0, INK_R, INK_G, INK_B, k);
    }

    /* 启动 / 重置图标：只属于倒计时读数，滑块模式不绘制也不注册命中。 */
    if (u->mode == 0) {
        icon(a, cd->running ? FA_PAUSE : FA_PLAY,
             qs_iclamp((int)(b.iconPx * 0.9), QS_PX(14), QS_PX(44)), b.play,
             cd->running ? ACCENT_R : INK_R,
             cd->running ? ACCENT_G : INK_G,
             cd->running ? ACCENT_B : INK_B, k);
        icon(a, FA_RESET, qs_iclamp((int)(b.iconPx * 0.9), QS_PX(14), QS_PX(44)), b.reset,
             DIM_R, DIM_G, DIM_B, k);
    }
}

int ui_hit(const App *a, int x, int y)
{
    if (!a->anim.introDone) return H_NONE;
    for (int i = 0; i < a->ui.hitN; i++) {
        const RECT *r = &a->ui.hits[i].rc;
        if (x >= r->left && x < r->right && y >= r->top && y < r->bottom)
            return a->ui.hits[i].id;
    }
    return H_NONE;
}

RECT ui_hit_rect(const App *a, int id)
{
    RECT e = {0, 0, 0, 0};
    for (int i = 0; i < a->ui.hitN; i++)
        if (a->ui.hits[i].id == id) return a->ui.hits[i].rc;
    return e;
}

static void set_from_x(App *a, int id, int x)
{
    double v;
    int isVol = (id == H_VOL || id == H_SLIDER_VOL);

    if (id == H_SLIDER_VOL || id == H_SLIDER_BRI) {
        /* 用轨道真实范围映射，不能用整个命中矩形（左侧有图标占位） */
        Boxes b;
        double w, h, r, iconW, x0, tw;
        DBox s;
        anim_geometry(&a->anim, &w, &h, &r);
        compute(a, w * a->u, h * a->u, &b);
        s = isVol ? b.sVol : b.sBri;
        slider_geom(s, &iconW, &x0, &tw);
        v = qs_clamp((double)(x - x0) / tw, 0.0, 1.0);
    } else {
        RECT rc = ui_hit_rect(a, id);
        if (rc.right <= rc.left) return;
        v = qs_clamp((double)(x - rc.left) / (double)(rc.right - rc.left),
                     0.0, 1.0);
    }

    if (isVol) {
        if (fabs(v - a->sys.vol) > 0.004) {
            a->sys.vol = v; a->dirty = 1;
            sys_apply_volume(&a->sys, 0);
        }
    } else {
        if (fabs(v * 100.0 - a->sys.bri) > 0.4) {
            a->sys.bri = v * 100.0; a->dirty = 1;
            sys_apply_brightness(&a->sys, 0, a->hwnd);
        }
    }
}

void ui_activate(App *a, int id, int x, int y)
{
    if (id != H_NONE) ui_clear_end(a);   /* 任何交互都确认掉结束提示 */
    switch (id) {
    case H_NOTE: {
        NoteBox nb;
        ui_note_box(a, &nb);
        note_click(&a->note, a, nb, x, y);
        input_begin(a);                  /* 临时取得焦点，开始接收键盘 / IME */
        break;
    }
    case H_CLIP: {
        ClipBox cb;
        ui_clip_box(a, &cb);
        clip_click(&a->clip, a, cb, x, y);   /* 点某条 = 写回系统剪贴板 */
        break;
    }
    case H_CLIP_CLEAR:
        clip_clear(&a->clip, a);             /* 只清历史，不动系统剪贴板 */
        break;
    case H_NOTIFY_SNOOZE:
        alarm_snooze(&a->alarm, a, a->notify.snoozeRing,
                     notify_app_name(&a->notify));
        notify_dismiss(&a->notify, a);       /* dismiss 内部收掉当前铃声 */
        break;
    case H_NOTIFY_STOP:
    case H_NOTIFY:
    case H_NOTIFY_CLOSE:
        notify_dismiss(&a->notify, a);       /* 点一下即关闭，回到原视图 */
        break;
    case H_SET_TAB_GEN: case H_SET_TAB_UPDATE: case H_SET_TAB_ABOUT:
    case H_SET_UPDATE_BTN:
    case H_SET_LEAVE: case H_SET_OUTSIDE:
    case H_SET_FIRST: case H_SET_NEVER: case H_SET_AUTOSTART:
    case H_SET_SRC_0: case H_SET_SRC_1: case H_SET_SRC_2:
        settings_click(a, id, x, y);
        break;
    case H_HIDE:
        window_hide(a);
        break;
    case H_TASKMGR:
        sys_open_taskmgr();
        a->dirty = 1;
        break;
    case H_PERF_MEM_RING:
        perf_spin_begin(&a->perf);
        if (!memopt_run(a->hwnd)) perf_spin_done(&a->perf);
        a->dirty = 1;
        break;
    case H_QRS_SCAN:
        qrs_start(&a->qrscan, a);
        break;
    case H_DL_URL: case H_DL_PATH: case H_DL_PICK:
    case H_DL_START: case H_DL_LIST: {
        DlBoxes db;
        ui_dl_boxes(a, &db);
        dlui_click(&a->dl, a, &db, x, y);
        break;
    }
    case H_QRS_LIST: {
        QrsBoxes qb;
        ui_qrs_boxes(a, &qb);
        qrs_click(&a->qrscan, a, &qb, x, y);
        qrmark_hide();
        break;
    }
    case H_ALARM_BACK: case H_ALARM_NAME: case H_ALARM_HOUR: case H_ALARM_MINUTE:
    case H_ALARM_WEEK: case H_ALARM_RING: case H_ALARM_PREVIEW:
    case H_ALARM_DONE: case H_ALARM_ADD:
    case H_ALARM_LIST: case H_ALARM_DEL: {
        AlarmBoxes ab;
        double w, h, r;
        ui_alarm_boxes(a, &ab);
        alarm_click(&a->alarm, a, &ab, x, y);
        anim_geometry(&a->anim, &w, &h, &r);
        ui_layout(a, w * a->u, h * a->u);   /* 两态热区不同，切态立刻刷新 */
        a->dirty = 1;
        break;
    }
    case H_ABOUT_REPO:
        /* 关于页仓库链接：交给系统默认浏览器，不在岛内嵌任何网页 */
        sys_open_repo();
        a->dirty = 1;
        break;
    case H_PLAY:
        countdown_toggle(&a->cd); a->dirty = 1;
        break;
    case H_RESET:
        countdown_reset(&a->cd); a->dirty = 1;
        break;
    case H_VOL: case H_BRI:
        /* 单击亮度或音量 → 计时器变双滑块（原先右下切换按钮的功能）， 再点一次收回到计时器。 */
        a->ui.mode = a->ui.mode ? 0 : 1;
        {
            double w, h, r;
            anim_geometry(&a->anim, &w, &h, &r);
            ui_layout(a, w * a->u, h * a->u);   /* 立刻刷新命中区，不留一帧空窗 */
        }
        a->dirty = 1;
        break;
    case H_SLIDER_VOL: case H_SLIDER_BRI:
        set_from_x(a, id, x);
        if (id == H_SLIDER_VOL) sys_apply_volume(&a->sys, 1);
        else sys_apply_brightness(&a->sys, 1, a->hwnd);
        break;
    case H_WHEEL: {
        /* 点第几个竖点就跳到 vdot 相同的卡；第 5 个点（vdot=4）进横向组默认卡。
           与竖点绘制共用 vdots_center()，和底部横点点击完全对称。 */
        Boxes b;
        double w, h, r;
        int slot, j;
        anim_geometry(&a->anim, &w, &h, &r);
        compute(a, w * a->u, h * a->u, &b);
        slot = vdots_slot(&b, y);
        j = cards_anchor(slot);
        if (j >= 0) ui_set_view(a, j);
        break;
    }
    case H_HDOTS: {
        /* 点第几个圆点就跳到该组第几张卡。 用 hdots_slot() 找最近的点， 与 draw_hdots() 用的是同一个 hdots_center()，不会错位。 */
        Boxes b;
        double w, h, r;
        CardGroup g = cards_group(a->ui.view);
        int n = cards_group_count(g), slot, j;
        anim_geometry(&a->anim, &w, &h, &r);
        compute(a, w * a->u, h * a->u, &b);
        if (n <= 0) break;
        slot = hdots_slot(&b, n, x);
        j = cards_group_card(g, slot);
        if (j >= 0) ui_set_view(a, j);
        break;
    }
    default:
        break;
    }
}

void ui_click(App *a, int x, int y)
{
    ui_activate(a, ui_hit(a, x, y), x, y);
}

void ui_drag(App *a, int id, int x, int y)
{
    (void)y;
    if (id == H_VOL || id == H_BRI ||
        id == H_SLIDER_VOL || id == H_SLIDER_BRI)
        set_from_x(a, id, x);
}

void ui_end_drag(App *a, int id)
{
    if (id == H_VOL || id == H_SLIDER_VOL) sys_apply_volume(&a->sys, 1);
    else if (id == H_BRI || id == H_SLIDER_BRI)
        sys_apply_brightness(&a->sys, 1, a->hwnd);
    a->drag = 0;
    a->dirty = 1;
}

void ui_click_id(App *a, int id)
{
    RECT r = ui_hit_rect(a, id);
    if (r.right > r.left)
        ui_click(a, (r.left + r.right) / 2, (r.top + r.bottom) / 2);
}

static int in_rect(const RECT *r, POINT c)
{
    return r && r->right > r->left &&
           c.x >= r->left && c.x < r->right &&
           c.y >= r->top && c.y < r->bottom;
}

/* 光标落在 HH / MM / SS 哪一段； 未展开或滑块模式下命中表里没有这些 id */
static int num_segment(const App *a, int x, int y)
{
    int i;
    for (i = 0; i < a->ui.hitN; i++) {
        const HitRect *h = &a->ui.hits[i];
        if (h->id < H_NUM_H || h->id > H_NUM_S) continue;
        if (x >= h->rc.left && x < h->rc.right &&
            y >= h->rc.top && y < h->rc.bottom)
            return h->id - H_NUM_H;
    }
    return -1;
}

void ui_clear_end(App *a)
{
    if (a->cd.ended || a->endNotified) {
        countdown_clear_ended(&a->cd);
        a->endNotified = 0;
        a->dirty = 1;
    }
}

void ui_adjust(App *a, int seg, int step)
{
    ui_clear_end(a);                 /* 用户动了时间，结束提示自然解除 */
    if (countdown_adjust(&a->cd, seg, step)) a->dirty = 1;
}

/* 倒计时自然归零：自动显示 + 强制展开，并保持到用户交互。 只有图标，没有新增文字。 */
void ui_countdown_ended(App *a)
{
    if (a->endNotified) return;
    a->endNotified = 1;

    
    notify_show_fa(&a->notify, a, FA_BELL, L"Qisland",
                   L"倒计时已结束 · 00:00:00", NOTIFY_MS);
}

static void hdots_wheel(App *a, int delta, int pureGroup)
{
    int dir = delta < 0 ? 1 : -1;
    int cur = a->ui.view;
    int j = cards_hmove(cur, dir);
    if (j == cur && !pureGroup) j = cards_next(cur, dir);
    ui_set_view(a, j);
}

static void wheel_core(App *a, int delta, int horiz)
{
    POINT p, c;
    DWORD n;
    int seg;

    if (delta == 0 || !GetCursorPos(&p)) return;
    /* 通知期间滚轮不切卡片、不滚任何内容，也不拦截输入 */
    if (notify_active(&a->notify)) { a->wheelAccum = 0; return; }
    c = p;
    ScreenToClient(a->hwnd, &c);
    c.y -= a->canvas.padY;

    /* ① 卡片最左侧竖条：仅竖向阶段存在。 横向组时 wheelRect 是 (0,0,0,0)， 这里必然不命中，左侧滚轮彻底不切卡片（内容页则继续滚自己的列表）。 */
    if (in_rect(&a->ui.wheelRect, c)) {
        n = qs_now();
        if (n - a->lastWheel < WHEEL_DEBOUNCE) return;
        a->lastWheel = n;
        if (horiz || (GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
            ui_set_view(a, cards_hmove(a->ui.view, delta > 0 ? 1 : -1));
        } else {
            /* 方向修正：往下滚（delta<0）= 下一个卡片，全程线性邻接，能滚到性能页、中岛与大岛。 */
            ui_set_view(a, cards_next(a->ui.view, delta < 0 ? 1 : -1));
        }
        return;
    }

    /* ①a 底部横向圆点：普通滚轮组内横切 + 到头跨组，不用 Shift。 */
    if (hdots_on(a->ui.view) && in_rect(&a->ui.hdotsRect, c)) {
        n = qs_now();
        if (n - a->lastWheel < WHEEL_DEBOUNCE) return;
        a->lastWheel = n;
        hdots_wheel(a, delta, horiz || (GetAsyncKeyState(VK_SHIFT) & 0x8000));
        return;
    }

    /* ①b 便签视图：悬浮在文本区时滚轮滚内容（不是切视图）， 同样累加到 WHEEL_DELTA 才走一行，且完全不拦截输入。 */
    if (note_view(a->ui.view)) {
        NoteBox nb;
        ui_note_box(a, &nb);
        if (c.x >= nb.x && c.x < nb.x + nb.w &&
            c.y >= nb.y && c.y < nb.y + nb.h) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                note_scroll(&a->note, -st * NOTE_SCROLL_STEP);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    /* ①b2 剪贴板历史：悬浮在列表上时滚轮滚条目（不是切卡片）， 同样累加到 WHEEL_DELTA 才走一行，且完全不拦截输入。 */
    if (clip_view(a->ui.view)) {
        ClipBox cb;
        ui_clip_box(a, &cb);
        if (c.x >= cb.x && c.x < cb.x + cb.w &&
            c.y >= cb.y && c.y < cb.y + cb.h) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                clip_scroll(&a->clip, -st * CLIP_SCROLL_STEP);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    
    /* 扫码结果：悬浮在列表上时滚轮翻行，不切卡片 */
    if (qrs_view(a->ui.view)) {
        QrsBoxes qb;
        ui_qrs_boxes(a, &qb);
        if (c.x >= qb.list.x && c.x < qb.list.x + qb.list.w &&
            c.y >= qb.list.y && c.y < qb.list.y + qb.list.h) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                qrs_scroll(&a->qrscan, -st * QRS_SCROLL_STEP);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    /* 下载器任务列表：悬浮在列表上时滚轮翻行 */
    if (dl_view(a->ui.view)) {
        DlBoxes db;
        ui_dl_boxes(a, &db);
        if (c.x >= db.list.x && c.x < db.list.x + db.list.w &&
            c.y >= db.list.y && c.y < db.list.y + db.list.h) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                dlui_scroll(&a->dl, a, -st);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    /* 闹钟中岛：添加态只在时间读数上调时，列表态只在列表上翻行 */
    if (alarm_view(a->ui.view)) {
        AlarmBoxes ab;
        ui_alarm_boxes(a, &ab);
        int inList = (double)c.x >= ab.list.x &&
                     (double)c.x < ab.list.x + ab.list.w &&
                     (double)c.y >= ab.list.y &&
                     (double)c.y < ab.list.y + ab.list.h;
        int editing = a->alarm.editing;
        /* 铃声框上滚轮切换 bell 目录里的音频，与时间读数同一套滚轮累加 */
        int inRing = editing &&
                     (double)c.x >= ab.ring.x &&
                     (double)c.x < ab.ring.x + ab.ring.w &&
                     (double)c.y >= ab.ring.y &&
                     (double)c.y < ab.ring.y + ab.ring.h;
        seg = editing ? alarm_wheel_seg(&ab, c.x, c.y) : -1;
        if ((editing && (seg >= 0 || inRing)) || (!editing && inList)) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                if (inRing) {
                    ringplay_scan();
                    a->alarm.editRing = ringplay_step(a->alarm.editRing, st);
                } else if (editing) alarm_adjust(&a->alarm, seg, st);
                else alarm_scroll(&a->alarm, &ab, -st);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    if (settings_view(a->ui.view) &&
        (settings_tab(&a->settings) == SET_TAB_ABOUT ||
         settings_tab(&a->settings) == SET_TAB_UPDATE)) {
        Boxes ab;
        double w, h, r, bx, by, bw, bh;
        int isUpd = (settings_tab(&a->settings) == SET_TAB_UPDATE);
        anim_geometry(&a->anim, &w, &h, &r);
        compute(a, w * a->u, h * a->u, &ab);
        if (isUpd) {
            bx = ab.set.updateBody.x; by = ab.set.updateBody.y;
            bw = ab.set.updateBody.w; bh = ab.set.updateBody.h;
        } else {
            bx = ab.set.aboutBody.x; by = ab.set.aboutBody.y;
            bw = ab.set.aboutBody.w; bh = ab.set.aboutBody.h;
        }
        if (c.x >= bx && c.x < bx + bw && c.y >= by && c.y < by + bh) {
            a->wheelAccum += delta;
            while (a->wheelAccum >= WHEEL_DELTA ||
                   a->wheelAccum <= -WHEEL_DELTA) {
                int st = a->wheelAccum > 0 ? 1 : -1;
                a->wheelAccum -= st * WHEEL_DELTA;
                if (isUpd) update_result_wheel(-st, bh);
                else       about_wheel(a, bh, -st);
                a->dirty = 1;
            }
        } else {
            a->wheelAccum = 0;
        }
        return;
    }

    /* ①c 日期时钟页 / 性能监测页 / 设置页 / 留空卡都是只读或点选界面： 竖向阶段只有最左竖条切档，横向阶段只有底部圆点切档； 其余位置的滚轮既不滚内容也不调时间，且不拦截输入。 */
    if (perf_view(a->ui.view) || empty_view(a->ui.view) ||
        date_view(a->ui.view) || settings_view(a->ui.view)) {
        a->wheelAccum = 0;
        return;
    }

    /* ② 悬浮在倒计时数字上：按段调时间（仅计时器模式） */
    if (a->ui.mode != 0) return;
    seg = num_segment(a, c.x, c.y);
    if (seg < 0) { a->wheelAccum = 0; return; }

    /* RAWMOUSE.usButtonData 是带符号 short，高分辨率滚轮可能小于 120， 按官方建议累加到 WHEEL_DELTA 再走一步。 */
    a->wheelAccum += delta;
    while (a->wheelAccum >= WHEEL_DELTA ||
           a->wheelAccum <= -WHEEL_DELTA) {
        int st = a->wheelAccum > 0 ? 1 : -1;
        a->wheelAccum -= st * WHEEL_DELTA;
        ui_adjust(a, seg, st);
    }
}

void ui_wheel(App *a, int delta)   { wheel_core(a, delta, 0); }
void ui_wheel_h(App *a, int delta) { wheel_core(a, delta, 1); }

const RECT *ui_wheel_rect(const App *a) { return &a->ui.wheelRect; }

#define DRAG_THRESH 4       /* 设备像素：超过才算拖动，否则算单击 */

void ui_poll(App *a)
{
    POINT pt, c;
    int down, over;
    DWORD now = qs_now();
    if (!a->visible || !a->hwnd || !IsWindowVisible(a->hwnd)) {
        a->ui.leavePending = 0;
        return;
    }
    if (!a->anim.introDone) return;
    if (!GetCursorPos(&pt)) return;
    c = pt;
    ScreenToClient(a->hwnd, &c);
    c.y -= a->canvas.padY;

    if (a->note.editing && a->ui.view != NOTE_VIEW) input_end(a);
    over = anim_inside_target(&a->anim, a->ui.view, a->u, a->canvas.W,
                              HOVER_MARGIN, c.x, c.y);
    if (a->note.editing || alarm_name_focused(&a->alarm))
        over = 1;                                    /* 编辑期间不收起 */
    /* cd.ended 不再强制展开：归零只弹通知，通知自己负责强制展开 */
    if (notify_active(&a->notify)) over = 1;        /* 通知强制展开到过期/点掉 */
    if (over != a->hover) {
        a->hover = over;
        /* 进入总是展开； 离开是否收起由设置决定。 */
        if (over) {
            a->anim.expanded = 1;
            a->ui.leavePending = 0;
        } else if (settings_collapse_on_leave(&a->settings)) {
            a->ui.leavePending = 1;
            a->ui.leaveAt = now;
        }
        a->dirty = 1;
    }
    /* 鼠标回来或模式切走都会清表，满 2 秒才收回胶囊 */
    if (a->ui.leavePending && !a->hover) {
        if (!settings_collapse_on_leave(&a->settings)) a->ui.leavePending = 0;
        else if (now - a->ui.leaveAt >= (DWORD)COLLAPSE_LEAVE_MS) {
            a->anim.expanded = 0;
            a->ui.leavePending = 0;
            a->dirty = 1;
        }
    }

    /* 悬停提示：只在「进入 / 退出 / 显示 / 消失」几帧置脏， 气泡显示期间不置脏，静止零重绘不变。 */
    {
        int hid = (over && a->anim.exp > 0.5) ? ui_hit(a, c.x, c.y) : H_NONE;
        RECT hr;
        if (hid == H_QRS_LIST && a->qrscan.count == 0) hid = H_NONE;
        if (hid != H_NONE) hr = ui_hit_rect(a, hid);
        else SetRect(&hr, 0, 0, 0, 0);
        tooltip_tick(a, hid, &hr, qs_now());
    }

    /* 闹钟列表悬浮行：只在跨行时置脏，静止零重绘 */
    if (alarm_view(a->ui.view) && over) {
        AlarmBoxes ab;
        ui_alarm_boxes(a, &ab);
        if (alarm_hover(&a->alarm, &ab, c.x, c.y)) a->dirty = 1;
    } else if (a->alarm.hoverRow != -1) {
        a->alarm.hoverRow = -1;
    }

    /* 悬浮数字段：只在跨段时置脏，鼠标在同一段内移动不产生重绘 */
    {
        int seg = (over && timer_view(a->ui.view) &&
                   a->ui.mode == 0 && a->anim.exp > 0.5)
                  ? num_segment(a, c.x, c.y) : -1;
        if (seg != a->ui.hoverSeg) {
            a->ui.hoverSeg = seg;
            a->dirty = 1;
        }
    }

    /* 剪贴板历史：悬浮行淡底，只在跨行时置脏（同一行内移动不重绘） */
    {
        int old = a->clip.hoverRow, want = -1;
        if (over && clip_view(a->ui.view) && a->anim.exp > 0.5) {
            RECT r = ui_hit_rect(a, H_CLIP);
            ClipBox cb;
            cb.x = r.left; cb.y = r.top;
            cb.w = r.right - r.left; cb.h = r.bottom - r.top;
            if (cb.w > 0 && cb.h > 0) want = 1;
        }
        if (want) {
            RECT r = ui_hit_rect(a, H_CLIP);
            ClipBox cb;
            cb.x = r.left; cb.y = r.top;
            cb.w = r.right - r.left; cb.h = r.bottom - r.top;
            clip_hover_row(&a->clip, cb, c.x, c.y);
        } else {
            a->clip.hoverRow = -1;
        }
        if (a->clip.hoverRow != old) a->dirty = 1;
    }

    /* 扫码结果：悬浮行淡底，只在跨行时置脏 */
    {
        int old = a->qrscan.hoverRow, want = -1;
        QrsBoxes qb;
        RECT r;
        ZeroMemory(&qb, sizeof(qb));
        if (over && qrs_view(a->ui.view) && a->anim.exp > 0.5) {
            ui_qrs_boxes(a, &qb);
            r = ui_hit_rect(a, H_QRS_LIST);
            qb.list.x = r.left; qb.list.y = r.top;
            qb.list.w = r.right - r.left; qb.list.h = r.bottom - r.top;
            if (qb.list.w > 0 && qb.list.h > 0) want = 1;
        }
        if (want) qrs_hover_row(&a->qrscan, a, &qb, c.x, c.y);
        else a->qrscan.hoverRow = -1;
        if (a->qrscan.hoverRow != old) a->dirty = 1;
    }

    /* 下载器中岛：输入框 / 按钮 / 列表的悬浮态 */
    if (over && dl_view(a->ui.view) && a->anim.exp > 0.5) {
        DlBoxes db;
        RECT r;
        ui_dl_boxes(a, &db);
        ZeroMemory(&r, sizeof(r));
        r = ui_hit_rect(a, H_DL_LIST);
        db.list.x = r.left; db.list.y = r.top;
        db.list.w = r.right - r.left; db.list.h = r.bottom - r.top;
        if (dlui_hover(&a->dl, a, &db, c.x, c.y)) a->dirty = 1;
    } else if (a->dl.hoverRow != -1 || a->dl.hoverPick || a->dl.hoverStart) {
        a->dl.hoverRow = -1; a->dl.hoverPick = 0; a->dl.hoverStart = 0;
        a->dirty = 1;
    }

    down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (down && !a->prevDown) {
        /* 点击卡片外：结束便签编辑并保存（不吞掉这次点击） */
        if (!over && a->note.editing) input_end(a);
        if (!over && alarm_name_focused(&a->alarm))
            alarm_name_blur(&a->alarm, a);
        /* 「鼠标点击岛外收起」：只有开启该条件才把展开状态收回胶囊， 且 hover 与 over 保持一致，下一帧不会立刻重新展开。 */
        if (!over && settings_collapse_on_outside(&a->settings) &&
            a->anim.expanded) {
            a->anim.expanded = 0;
            a->hover = 0;
            a->dirty = 1;
        }
        /* 只记录，不立即执行 —— 否则单击会被误判成调值 */
        a->pressId = over ? ui_hit(a, c.x, c.y) : H_NONE;
        a->pressX = c.x;
        a->pressY = c.y;
        a->pressMoved = 0;
        a->drag = 0;
        a->dirty = 1;
        if (a->pressId == H_NOTE) {
            /* 便签：按下即定位 anchor 并清旧选区，拖动时逐帧扩展选区。 这里不走「松开才 activate」的通用逻辑，否则一松手就把刚 框好的选区重新点没了。 */
            NoteBox nb;
            ui_note_box(a, &nb);
            note_click(&a->note, a, nb, c.x, c.y);
            input_begin(a);
            a->noteSel = 1;
            a->pressId = H_NONE;
            a->dirty = 1;
        }
    } else if (down && a->noteSel) {
        NoteBox nb;
        ui_note_box(a, &nb);
        note_drag_to(&a->note, a, nb, c.x, c.y);
        a->dirty = 1;
    } else if (down && a->pressId != H_NONE) {
        if (!a->pressMoved &&
            (abs(c.x - a->pressX) > DRAG_THRESH ||
             abs(c.y - a->pressY) > DRAG_THRESH)) {
            a->pressMoved = 1;
            if (a->pressId == H_VOL || a->pressId == H_BRI ||
                a->pressId == H_SLIDER_VOL || a->pressId == H_SLIDER_BRI) {
                a->drag = a->pressId;
                ui_drag(a, a->drag, c.x, c.y);
            }
        } else if (a->pressMoved && a->drag) {
            ui_drag(a, a->drag, c.x, c.y);
        }
    }
    if (!down && a->prevDown) {
        if (a->drag) {
            ui_end_drag(a, a->drag);
        } else if (!a->pressMoved && a->pressId != H_NONE) {
            ui_activate(a, a->pressId, a->pressX, a->pressY);
        }
        a->pressId = H_NONE;
        a->pressMoved = 0;
        a->drag = 0;
        a->noteSel = 0;
        a->dirty = 1;
    }
    a->prevDown = down;
}

/* 所有按钮的按压反馈：按下时命中区压暗一层，松开即恢复。 形状按控件分类，绘制在全部页面与通知之上。 */
enum { PRESS_RECT = 0, PRESS_CAP = 1, PRESS_DISC = 2, PRESS_POINT = 3 };

static const struct { int id; int shape; } pressShapes[] = {
    { H_PLAY, PRESS_CAP },           { H_RESET, PRESS_CAP },
    { H_HIDE, PRESS_DISC },          { H_BRI, PRESS_DISC },
    { H_VOL, PRESS_DISC },           { H_TASKMGR, PRESS_DISC },
    { H_CLIP, PRESS_RECT },          { H_CLIP_CLEAR, PRESS_DISC },
    { H_QRS_SCAN, PRESS_CAP },
    { H_DL_PICK, PRESS_CAP },        { H_DL_START, PRESS_CAP },
    { H_ALARM_ADD, PRESS_DISC },     { H_ALARM_BACK, PRESS_DISC },
    { H_ALARM_WEEK, PRESS_POINT },   { H_ALARM_RING, PRESS_RECT },
    { H_ALARM_PREVIEW, PRESS_CAP },  { H_ALARM_DONE, PRESS_CAP },
    { H_ALARM_DEL, PRESS_POINT },
    { H_SET_TAB_GEN, PRESS_RECT },   { H_SET_TAB_UPDATE, PRESS_RECT },
    { H_SET_TAB_ABOUT, PRESS_RECT }, { H_SET_UPDATE_BTN, PRESS_CAP },
    { H_SET_SRC_0, PRESS_CAP },      { H_SET_SRC_1, PRESS_CAP },
    { H_SET_SRC_2, PRESS_CAP },
    { H_SET_LEAVE, PRESS_RECT },     { H_SET_OUTSIDE, PRESS_RECT },
    { H_SET_FIRST, PRESS_RECT },     { H_SET_NEVER, PRESS_RECT },
    { H_SET_AUTOSTART, PRESS_RECT }, { H_ABOUT_REPO, PRESS_RECT },
    { H_NOTIFY_SNOOZE, PRESS_CAP },  { H_NOTIFY_STOP, PRESS_DISC },
    { H_NOTIFY_CLOSE, PRESS_POINT }
};

static void ui_press_draw(App *a, double k)
{
    RECT rc;
    int i, shape = -1, id = a->pressId;
    double x, y, w, h, rad, inset;

    if (id == H_NONE || a->pressMoved || a->drag || k <= 0.002) return;
    for (i = 0; i < (int)(sizeof(pressShapes) / sizeof(pressShapes[0])); i++) {
        if (pressShapes[i].id == id) { shape = pressShapes[i].shape; break; }
    }
    if (shape < 0) return;
    rc = ui_hit_rect(a, id);
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;

    /* 按住后拖动调值时不压暗整条滑块，只保留按压瞬间那一下 */
    if (shape == PRESS_POINT) {
        canvas_disc(&a->canvas, (double)a->pressX, (double)a->pressY,
                    QS_DP(16.0), 0, 0, 0, k * 0.22);
        return;
    }
    inset = QS_DP(1.0);
    x = (double)rc.left + inset;
    y = (double)rc.top + inset;
    w = (double)(rc.right - rc.left) - 2.0 * inset;
    h = (double)(rc.bottom - rc.top) - 2.0 * inset;
    if (w <= 0.0 || h <= 0.0) return;
    if (shape == PRESS_DISC)      rad = (w < h ? w : h) * 0.5;
    else if (shape == PRESS_CAP)  rad = h * 0.5;
    else                          rad = QS_DP(10.0);
    canvas_round(&a->canvas, x, y, w, h, rad, 0, 0, 0, k * 0.22);
}

void ui_render(App *a)
{
    double w, h, r, W, H, ta;
    double iw, ih, ir, fade, lift;
    WCHAR clockW[16];
    char clockA[16];

    a->renderCount++;
    qs_clock_a(clockA, sizeof(clockA));
    qs_clock_w(clockW, 16);
    anim_geometry(&a->anim, &w, &h, &r);
    W = w * a->u; H = h * a->u;
    anim_intro_geometry(&a->anim, w, h, r, &iw, &ih, &ir, &fade, &lift);

    canvas_shape(&a->canvas, iw, ih, ir);
    anim_intro_draw(&a->canvas, &a->anim, a->u, iw, ih, ir);

    /* 胶囊：左侧时钟（数字，展开时淡出）； 倒计时进行时右侧同时显示 剩余时间。 */
    if (a->anim.exp < 0.98 && fade > 0.0) {
        double sx = ((double)a->canvas.W - ISLAND_W * a->u) * 0.5;
        double cy = ISLAND_H * a->u * 0.5 + lift * a->u;
        ta = (1.0 - qs_clamp(a->anim.exp * 1.7, 0.0, 1.0)) * fade;
        font_draw_text(&a->fonts, &a->canvas, clockW,
                       (int)(20 * a->u + 0.5),
                       sx + CLOCK_PAD * a->u, cy, 0,
                       INK_R, INK_G, INK_B, ta);

        if (a->cd.running) {
            double rem = countdown_remain(&a->cd);
            int hh = (int)(rem / 3600.0);
            int mm = (int)((rem - hh * 3600.0) / 60.0);
            int ss = (int)(rem - hh * 3600.0 - mm * 60.0);
            WCHAR cdw[16];
            if (hh > 0) _snwprintf(cdw, 16, L"%02d:%02d:%02d", hh, mm, ss);
            else        _snwprintf(cdw, 16, L"%02d:%02d", mm, ss);
            font_draw_text(&a->fonts, &a->canvas, cdw,
                           (int)(CD_ISLAND_PX * a->u + 0.5),
                           sx + ISLAND_W * a->u - CLOCK_PAD * a->u,
                           cy, 2,
                           ACCENT_R, ACCENT_G, ACCENT_B, ta);
        } else {
            
            double d0 = CAPSULE_ICON_RATIO * ISLAND_H * a->u;
            double d = d0 * audio_scale();
            double right = sx + ISLAND_W * a->u - CLOCK_PAD * a->u;
            capsule_icon_draw(&a->canvas, right - d0 * 0.5,
                              cy, d, ta);
        }
    }

    if (a->anim.introDone && a->anim.exp > 0.02) {
        double k = qs_clamp((a->anim.exp - 0.22) / 0.55, 0.0, 1.0);
        ui_layout(a, W, H);
        ui_draw(a, W, H, k);
        ui_press_draw(a, k);
    } else {
        a->ui.hitN = 0;
        SetRect(&a->ui.wheelRect, 0, 0, 0, 0);
    }

    /* 气泡最后画，覆盖所有页面（含通知态的 early return） */
    tooltip_draw(a, &a->canvas);

    canvas_present(&a->canvas, a->hwnd);
    memcpy(a->lastClock, clockA, sizeof(a->lastClock));
}
