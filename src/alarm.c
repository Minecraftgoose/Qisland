/* alarm.c — 闹钟中岛：列表与添加两态、星期生效、铃声预留、到点通知 */
#include "alarm.h"
#include "app.h"
#include "config.h"
#include "canvas.h"
#include "font.h"
#include "glow.h"
#include "notify.h"
#include "ringplay.h"
#include "icons.h"

typedef struct { const WCHAR *file; const WCHAR *name; } RingDef;

/* 后续音频在此追加，索引即为 INI 里的 ringtone 值 */
static const RingDef rings[] = {
    { ALARM_SOUND_FILE, L"A1" }
};

#define RING_COUNT ((int)(sizeof(rings) / sizeof(rings[0])))

static const WCHAR weekChar[7] = { L'一', L'二', L'三', L'四', L'五', L'六', L'日' };

static int vis_rows(const AlarmBoxes *b)
{
    int n = (int)(b->list.h / ALARM_ROW_H);
    if (n < 1) n = 1;
    if (n > ALARM_MAX) n = ALARM_MAX;
    return n;
}

static int row_at(const Alarm *a, const AlarmBoxes *b, int y)
{
    int row = (int)(((double)y - b->list.y) / ALARM_ROW_H);
    if (row < 0 || row >= vis_rows(b)) return -1;
    row += a->top;
    if (row < 0 || row >= a->count) return -1;
    return row;
}

/* 7 个圆按钮整组居中，绘制与点击共用同一圆心，间距随 DPI */
static void week_geom(const AlarmBoxes *b, int i, double *cx, double *d)
{
    double pitch, x0;
    *d = b->week.h;
    pitch = *d + QS_DP(10.0);
    x0 = b->week.x + (b->week.w - (6.0 * pitch + *d)) * 0.5;
    *cx = x0 + *d * 0.5 + (double)i * pitch;
}

static int week_slot(const AlarmBoxes *b, double x)
{
    double cx, d;
    int i;
    for (i = 0; i < 7; i++) {
        week_geom(b, i, &cx, &d);
        if (fabs(x - cx) <= d * 0.5) return i;
    }
    return -1;
}

static int date_key(const SYSTEMTIME *st)
{
    return (int)st->wYear * 10000 + (int)st->wMonth * 100 + (int)st->wDay;
}

static ULONGLONG minute_key(const SYSTEMTIME *st)
{
    return (ULONGLONG)date_key(st) * 1440ULL +
           (ULONGLONG)st->wHour * 60ULL + (ULONGLONG)st->wMinute;
}

/* wDayOfWeek 0=周日，转成 0=周一 … 6=周日 */
static int week_index(const SYSTEMTIME *st)
{
    return ((int)st->wDayOfWeek + 6) % 7;
}

static void build_path(Alarm *a)
{
    WCHAR base[MAX_PATH], dir[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);

    if (!n || n >= MAX_PATH) { a->ini[0] = 0; return; }
    _snwprintf(dir, MAX_PATH, L"%s\\Qisland", base);
    dir[MAX_PATH - 1] = 0;
    CreateDirectoryW(dir, NULL);
    _snwprintf(a->ini, MAX_PATH, L"%s\\Qisland\\alarms.ini", base);
    a->ini[MAX_PATH - 1] = 0;
}

static void load(Alarm *a)
{
    WCHAR buf[32], key[16], val[64];
    int i, n, h, m, e, w, rg, r;

    if (!a->ini[0]) return;
    GetPrivateProfileStringW(L"alarms", L"count", L"0", buf, 32, a->ini);
    buf[31] = 0;
    n = _wtoi(buf);
    if (n < 0) n = 0;
    if (n > ALARM_MAX) n = ALARM_MAX;

    for (i = 0; i < n; i++) {
        _snwprintf(key, 16, L"a%d", i);
        GetPrivateProfileStringW(L"alarms", key, L"", val, 64, a->ini);
        val[63] = 0;
        if (swscanf(val, L"%d:%d:%d:%d:%d", &h, &m, &e, &w, &rg) == 5) {
            if (w < 0 || w > ALARM_WEEK_ALL) w = ALARM_WEEK_ALL;
        } else if (swscanf(val, L"%d:%d:%d:%d", &h, &m, &e, &r) == 4) {
            w = r ? ALARM_WEEK_ALL : 0;   /* 旧格式：repeat 转成星期掩码 */
            rg = 0;
        } else {
            continue;
        }
        if (h < 0 || h > 23 || m < 0 || m > 59) continue;
        if (rg < 0 || rg >= RING_COUNT) rg = 0;
        a->items[a->count].hour = h;
        a->items[a->count].minute = m;
        a->items[a->count].enabled = e ? 1 : 0;
        a->items[a->count].weekMask = w;
        a->items[a->count].ringtone = rg;
        a->items[a->count].firedDate = 0;
        a->count++;
    }
}

static void save(const Alarm *a)
{
    WCHAR buf[32], key[16], val[64];
    int i;

    if (!a->ini[0]) return;
    _snwprintf(buf, 32, L"%d", a->count);
    WritePrivateProfileStringW(L"alarms", L"count", buf, a->ini);
    for (i = 0; i < ALARM_MAX; i++) {
        _snwprintf(key, 16, L"a%d", i);
        key[15] = 0;
        if (i < a->count) {
            _snwprintf(val, 64, L"%02d:%02d:%d:%d:%d",
                       a->items[i].hour, a->items[i].minute,
                       a->items[i].enabled, a->items[i].weekMask,
                       a->items[i].ringtone);
            val[63] = 0;
        } else {
            val[0] = 0;
        }
        WritePrivateProfileStringW(L"alarms", key, val, a->ini);
    }
}

static void ring_play(int idx, DWORD ms)
{
    if (idx < 0 || idx >= RING_COUNT) return;
    ringplay_start(rings[idx].file, ms);
}

void alarm_init(Alarm *a)
{
    SYSTEMTIME st;

    ZeroMemory(a, sizeof(*a));
    GetLocalTime(&st);
    a->editHour = (int)st.wHour;
    a->editMinute = (int)st.wMinute;
    a->editWeekMask = ALARM_WEEK_ALL;
    a->editRing = 0;
    a->hoverRow = -1;
    a->startKey = minute_key(&st);
    a->lastKey = a->startKey;
    build_path(a);
    load(a);
}

void alarm_shutdown(Alarm *a)
{
    save(a);
}

void alarm_adjust(Alarm *a, int seg, int step)
{
    if (seg == 0) {
        a->editHour = (a->editHour + step % 24 + 24) % 24;
    } else if (seg == 1) {
        a->editMinute = (a->editMinute + step % 60 + 60) % 60;
    }
}

int alarm_wheel_seg(const AlarmBoxes *b, int x, int y)
{
    double dx = (double)x, dy = (double)y;
    if (dx >= b->hour.x && dx < b->hour.x + b->hour.w &&
        dy >= b->hour.y && dy < b->hour.y + b->hour.h) return 0;
    if (dx >= b->minute.x && dx < b->minute.x + b->minute.w &&
        dy >= b->minute.y && dy < b->minute.y + b->minute.h) return 1;
    return -1;
}

void alarm_scroll(Alarm *a, const AlarmBoxes *b, int rows)
{
    int vis = vis_rows(b);
    int maxTop = a->count - vis;
    if (maxTop < 0) maxTop = 0;
    a->top += rows;
    if (a->top < 0) a->top = 0;
    if (a->top > maxTop) a->top = maxTop;
}

int alarm_hover(Alarm *a, const AlarmBoxes *b, int x, int y)
{
    int row;
    if (a->editing || (double)x < b->list.x ||
        (double)x >= b->list.x + b->list.w ||
        (double)y < b->list.y || (double)y >= b->list.y + b->list.h)
        row = -1;
    else
        row = row_at(a, b, y);
    if (row == a->hoverRow) return 0;
    a->hoverRow = row;
    return 1;
}

static void editor_defaults(Alarm *a)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    a->editHour = (int)st.wHour;
    a->editMinute = (int)st.wMinute;
    a->editWeekMask = ALARM_WEEK_ALL;
    a->editRing = 0;
}

static void commit(Alarm *a, const AlarmBoxes *b)
{
    int i;
    for (i = 0; i < a->count; i++) {
        if (a->items[i].hour == a->editHour &&
            a->items[i].minute == a->editMinute &&
            a->items[i].weekMask == a->editWeekMask) {
            a->editing = 0;
            return;
        }
    }
    if (a->count >= ALARM_MAX) { a->editing = 0; return; }
    a->items[a->count].hour = a->editHour;
    a->items[a->count].minute = a->editMinute;
    a->items[a->count].enabled = 1;
    a->items[a->count].weekMask = a->editWeekMask;
    a->items[a->count].ringtone = a->editRing;
    a->items[a->count].firedDate = 0;
    a->count++;
    a->editing = 0;
    alarm_scroll(a, b, ALARM_MAX);
    save(a);
}

void alarm_click(Alarm *a, App *app, const AlarmBoxes *b, int x, int y)
{
    double dx = (double)x, dy = (double)y;
    int i, row, slot;

    (void)app;
    if (a->editing) {
        if (dx >= b->back.x && dx < b->back.x + b->back.w &&
            dy >= b->back.y && dy < b->back.y + b->back.h) {
            a->editing = 0;
            return;
        }
        if (dx >= b->week.x && dx < b->week.x + b->week.w &&
            dy >= b->week.y && dy < b->week.y + b->week.h) {
            slot = week_slot(b, dx);
            if (slot >= 0) a->editWeekMask ^= (1 << slot);
            return;
        }
        if (dx >= b->ring.x && dx < b->ring.x + b->ring.w &&
            dy >= b->ring.y && dy < b->ring.y + b->ring.h) {
            a->editRing = (a->editRing + 1) % RING_COUNT;
            return;
        }
        if (dx >= b->preview.x && dx < b->preview.x + b->preview.w &&
            dy >= b->preview.y && dy < b->preview.y + b->preview.h) {
            ring_play(a->editRing, ALARM_PREVIEW_MS);
            return;
        }
        if (dx >= b->done.x && dx < b->done.x + b->done.w &&
            dy >= b->done.y && dy < b->done.y + b->done.h) {
            commit(a, b);
            return;
        }
        return;
    }

    if (dx >= b->add.x && dx < b->add.x + b->add.w &&
        dy >= b->add.y && dy < b->add.y + b->add.h) {
        editor_defaults(a);
        a->editing = 1;
        return;
    }

    if (dx >= b->del.x && dx < b->del.x + b->del.w &&
        dy >= b->del.y && dy < b->del.y + b->del.h) {
        row = row_at(a, b, y);
        if (row < 0) return;
        for (i = row; i + 1 < a->count; i++) a->items[i] = a->items[i + 1];
        a->count--;
        alarm_scroll(a, b, 0);
        save(a);
        return;
    }

    if (dx >= b->list.x && dx < b->list.x + b->list.w &&
        dy >= b->list.y && dy < b->list.y + b->list.h) {
        row = row_at(a, b, y);
        if (row < 0) return;
        a->items[row].enabled = a->items[row].enabled ? 0 : 1;
        save(a);
    }
}

void alarm_tick(Alarm *a, App *app, DWORD now)
{
    SYSTEMTIME st;
    WCHAR detail[64];
    ULONGLONG key;
    int today, dow, i, fired = 0, changed = 0;
    int lastH = 0, lastM = 0, firstRing = 0;

    (void)now;
    GetLocalTime(&st);
    key = minute_key(&st);
    if (key == a->lastKey) return;
    a->lastKey = key;
    if (key == a->startKey) return;
    today = date_key(&st);
    dow = week_index(&st);

    for (i = 0; i < a->count; i++) {
        AlarmItem *it = &a->items[i];
        if (!it->enabled) continue;
        if (it->hour != (int)st.wHour || it->minute != (int)st.wMinute) continue;
        if (it->weekMask && !((it->weekMask >> dow) & 1)) continue;
        if (it->firedDate == today) continue;
        it->firedDate = today;
        if (!it->weekMask) it->enabled = 0;
        if (!fired) firstRing = it->ringtone;
        fired++;
        changed = 1;
        lastH = it->hour;
        lastM = it->minute;
    }

    if (changed) { save(a); app->dirty = 1; }
    if (!fired) return;
    if (fired == 1)
        _snwprintf(detail, 64, L"闹钟 · %02d:%02d", lastH, lastM);
    else
        _snwprintf(detail, 64, L"%d 个闹钟同时到点", fired);
    detail[63] = 0;
    notify_show_alarm(&app->notify, app, detail, firstRing, ALARM_RING_MS);
    ring_play(firstRing, ALARM_RING_MS);
}

void alarm_snooze(Alarm *a, App *app, int ringtone)
{
    SYSTEMTIME st;
    AlarmItem *it;
    int mins;

    (void)app;
    GetLocalTime(&st);
    mins = (int)st.wHour * 60 + (int)st.wMinute + ALARM_SNOOZE_MIN;
    mins %= 1440;

    if (a->count >= ALARM_MAX) {
        /* 满了就复用最后一条一次性项，不让稍后提醒被静默丢掉 */
        int i, last = a->count - 1;
        for (i = a->count - 1; i >= 0; i--) {
            if (!a->items[i].weekMask) { last = i; break; }
        }
        it = &a->items[last];
    } else {
        it = &a->items[a->count];
        a->count++;
    }
    it->hour = mins / 60;
    it->minute = mins % 60;
    it->enabled = 1;
    it->weekMask = 0;               /* 一次性，响完自动关闭 */
    it->ringtone = ringtone;
    it->firedDate = 0;
    save(a);
}

static void draw_button(Canvas *c, double x, double y, double w, double h,
                        double r, double k, double amp)
{
    int gr, gg, gb;
    ctl_glow_tint(UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, &gr, &gg, &gb);
    ctl_glow_roundbox(c, x, y, w, h, r, CTL_GLOW_AMP * k * amp, gr, gg, gb);
    canvas_round(c, x, y, w, h, r, UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, k * amp);
}

static void draw_week_summary(FontSet *f, Canvas *c, int mask,
                             double x, double cy, double k, int px)
{
    WCHAR buf[4];
    int i;

    if (mask == ALARM_WEEK_ALL) {
        font_draw_label(f, c, L"每天", px, x, cy, 0, DIM_R, DIM_G, DIM_B, k * 0.90);
        return;
    }
    if (!mask) {
        font_draw_label(f, c, L"一次", px, x, cy, 0, DIM_R, DIM_G, DIM_B, k * 0.90);
        return;
    }
    for (i = 0; i < 7; i++) {
        int on = (mask >> i) & 1;
        buf[0] = weekChar[i]; buf[1] = 0;
        font_draw_label(f, c, buf, px,
                        x + (double)i * QS_DP(15.0), cy, 0,
                        on ? INK_R : DIM_R, on ? INK_G : DIM_G,
                        on ? INK_B : DIM_B,
                        k * (on ? 0.95 : 0.38));
    }
}

static void draw_list(Alarm *a, App *app, const AlarmBoxes *b, double k)
{
    Canvas *c = &app->canvas;
    FontSet *f = &app->fonts;
    WCHAR line[8];
    static const WCHAR addTxt[4] = { L'添', L'加', L'闹', L'钟' };
    WCHAR ch[2];
    int titlePx, iconPx, rowPx, sumPx, addPx, px, r, end, row;
    double cy, cx, rowY;

    titlePx = qs_iclamp((int)(b->title.h * 0.34), QS_PX(18), QS_PX(28));
    iconPx  = qs_iclamp((int)(b->title.h * 0.46), QS_PX(16), QS_PX(26));
    rowPx   = qs_iclamp((int)(ALARM_ROW_H * 0.46), QS_PX(15), QS_PX(24));
    sumPx   = qs_iclamp((int)(ALARM_ROW_H * 0.32), QS_PX(11), QS_PX(17));
    px      = qs_iclamp((int)(ALARM_ROW_H * 0.40), QS_PX(12), QS_PX(20));
    addPx   = qs_iclamp((int)(b->add.w * 0.40), QS_PX(15), QS_PX(28));

    font_draw_icon(f, c, FA_CLOCK, iconPx,
                   b->title.x + (double)iconPx * 0.5,
                   b->title.y + b->title.h * 0.5, 1,
                   INK_R, INK_G, INK_B, k * 0.90);
    font_draw_label(f, c, L"闹钟", titlePx,
                    b->title.x + (double)iconPx + QS_DP(12.0),
                    b->title.y + b->title.h * 0.5, 0,
                    INK_R, INK_G, INK_B, k);

    /* 右侧竖条改胶囊：两端半圆，圆角取宽度一半，四个字自上而下均分 */
    draw_button(c, b->add.x, b->add.y, b->add.w, b->add.h,
                b->add.w * 0.5, k, a->count >= ALARM_MAX ? 0.45 : 0.85);
    for (r = 0; r < 4; r++) {
        ch[0] = addTxt[r]; ch[1] = 0;
        font_draw_label(f, c, ch, addPx,
                        b->add.x + b->add.w * 0.5,
                        b->add.y + b->add.h * ((double)r + 0.5) / 4.0, 1,
                        INK_R, INK_G, INK_B, k);
    }

    if (!a->count) {
        font_draw_icon(f, c, FA_CLOCK,
                       qs_iclamp((int)(rowPx * 1.6), QS_PX(22), QS_PX(38)),
                       b->list.x + b->list.w * 0.5,
                       b->list.y + b->list.h * 0.5, 1,
                       DIM_R, DIM_G, DIM_B, k * 0.40);
        return;
    }

    canvas_set_clip(c, (int)b->list.x, (int)b->list.y,
                    (int)(b->list.x + b->list.w), (int)(b->list.y + b->list.h));
    end = a->top + vis_rows(b);
    if (end > a->count) end = a->count;

    for (r = 0; a->top + r < end; r++) {
        row = a->top + r;
        rowY = b->list.y + (double)r * ALARM_ROW_H;
        cy = rowY + ALARM_ROW_H * 0.5;

        _snwprintf(line, 8, L"%02d:%02d", a->items[row].hour, a->items[row].minute);
        font_draw_text(f, c, line, rowPx,
                       b->list.x + QS_DP(6.0), cy, 0,
                       a->items[row].enabled ? INK_R : DIM_R,
                       a->items[row].enabled ? INK_G : DIM_G,
                       a->items[row].enabled ? INK_B : DIM_B,
                       k * (a->items[row].enabled ? 1.0 : 0.60));

        draw_week_summary(f, c, a->items[row].weekMask,
                          b->list.x + QS_DP(112.0), cy,
                          k * (a->items[row].enabled ? 1.0 : 0.60), sumPx);

        cx = b->list.x + b->list.w - ALARM_DEL_W - QS_DP(20.0);
        if (a->items[row].enabled) {
            ctl_glow_disc(c, cx, cy, ALARM_DOT_R, CTL_GLOW_AMP * k * 0.7,
                          CTL_GLOW_CR, CTL_GLOW_CG, CTL_GLOW_CB);
            canvas_disc(c, cx, cy, ALARM_DOT_R,
                        UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, k);
        } else {
            canvas_disc(c, cx, cy, ALARM_DOT_R,
                        DIM_R, DIM_G, DIM_B, k * 0.55);
        }

        font_draw_icon(f, c, FA_XMARK, px,
                       b->del.x + b->del.w * 0.5, cy, 1,
                       DIM_R, DIM_G, DIM_B, k * (row == a->hoverRow ? 0.95 : 0.50));
    }
    canvas_reset_clip(c);
}

static void draw_editor(Alarm *a, App *app, const AlarmBoxes *b, double k)
{
    Canvas *c = &app->canvas;
    FontSet *f = &app->fonts;
    WCHAR num[8], ch[2];
    int titlePx, iconPx, timePx, weekPx, ringPx, btnPx, i, on;
    double cx, cy;
    int gr, gg, gb;

    titlePx = qs_iclamp((int)(b->title.h * 0.34), QS_PX(18), QS_PX(28));
    iconPx  = qs_iclamp((int)(b->title.h * 0.46), QS_PX(16), QS_PX(26));
    timePx  = qs_iclamp((int)(b->hour.h * 0.62), QS_PX(28), QS_PX(64));
    weekPx  = qs_iclamp((int)(b->week.h * 0.42), QS_PX(14), QS_PX(22));
    ringPx  = qs_iclamp((int)(b->ring.h * 0.36), QS_PX(14), QS_PX(22));
    btnPx   = qs_iclamp((int)(b->done.h * 0.34), QS_PX(16), QS_PX(24));

    font_draw_icon(f, c, FA_CLOCK, iconPx,
                   b->title.x + (double)iconPx * 0.5,
                   b->title.y + b->title.h * 0.5, 1,
                   INK_R, INK_G, INK_B, k * 0.90);
    font_draw_label(f, c, L"添加闹钟", titlePx,
                    b->title.x + (double)iconPx + QS_DP(12.0),
                    b->title.y + b->title.h * 0.5, 0,
                    INK_R, INK_G, INK_B, k);
    font_draw_icon(f, c, FA_XMARK,
                   qs_iclamp((int)(b->back.h * 0.42), QS_PX(14), QS_PX(22)),
                   b->back.x + b->back.w * 0.5,
                   b->back.y + b->back.h * 0.5, 1,
                   DIM_R, DIM_G, DIM_B, k * 0.80);

    _snwprintf(num, 8, L"%02d", a->editHour);
    font_draw_text(f, c, num, timePx,
                   b->hour.x + b->hour.w * 0.5,
                   b->hour.y + b->hour.h * 0.5, 1,
                   INK_R, INK_G, INK_B, k);
    font_draw_text(f, c, L":", timePx,
                   b->colon.x + b->colon.w * 0.5,
                   b->colon.y + b->colon.h * 0.5, 1,
                   DIM_R, DIM_G, DIM_B, k);
    _snwprintf(num, 8, L"%02d", a->editMinute);
    font_draw_text(f, c, num, timePx,
                   b->minute.x + b->minute.w * 0.5,
                   b->minute.y + b->minute.h * 0.5, 1,
                   INK_R, INK_G, INK_B, k);

    /* 7 个圆形星期按钮：选中蓝底柔光，未选暗底 */
    for (i = 0; i < 7; i++) {
        double d, rad;
        week_geom(b, i, &cx, &d);
        rad = d * 0.5;
        on = (a->editWeekMask >> i) & 1;
        ch[0] = weekChar[i]; ch[1] = 0;
        cy = b->week.y + b->week.h * 0.5;
        if (on) {
            ctl_glow_tint(UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, &gr, &gg, &gb);
            ctl_glow_disc(c, cx, cy, rad, CTL_GLOW_AMP * k * 0.85, gr, gg, gb);
            canvas_disc(c, cx, cy, rad,
                        UPD_BTN_R, UPD_BTN_G, UPD_BTN_B, k * 0.85);
        } else {
            canvas_disc(c, cx, cy, rad,
                        DIM_R / 3, DIM_G / 3, DIM_B / 3, k * 0.55);
        }
        font_draw_label(f, c, ch, weekPx, cx, cy, 1,
                        on ? INK_R : DIM_R, on ? INK_G : DIM_G,
                        on ? INK_B : DIM_B, k * (on ? 1.0 : 0.85));
    }

    /* 铃声选择框：当前只有一项，表结构为后续音频留位 */
    canvas_round(c, b->ring.x, b->ring.y, b->ring.w, b->ring.h,
                 QS_DP(10.0), DIM_R / 3, DIM_G / 3, DIM_B / 3, k * 0.55);
    font_draw_label(f, c, rings[a->editRing].name, ringPx,
                    b->ring.x + QS_DP(16.0),
                    b->ring.y + b->ring.h * 0.5, 0,
                    INK_R, INK_G, INK_B, k * 0.95);
    font_draw_icon(f, c, FA_DOWN,
                   qs_iclamp((int)(ringPx * 0.85), QS_PX(11), QS_PX(18)),
                   b->ring.x + b->ring.w - QS_DP(20.0),
                   b->ring.y + b->ring.h * 0.5, 1,
                   DIM_R, DIM_G, DIM_B, k * 0.80);

    draw_button(c, b->preview.x, b->preview.y, b->preview.w, b->preview.h,
                b->preview.h * 0.5, k, 0.85);
    font_draw_label(f, c, L"试听", ringPx,
                    b->preview.x + b->preview.w * 0.5,
                    b->preview.y + b->preview.h * 0.5, 1,
                    INK_R, INK_G, INK_B, k);

    draw_button(c, b->done.x, b->done.y, b->done.w, b->done.h,
                b->done.h * 0.5, k, 0.85);
    font_draw_label(f, c, L"完成", btnPx,
                    b->done.x + b->done.w * 0.5,
                    b->done.y + b->done.h * 0.5, 1,
                    INK_R, INK_G, INK_B, k);
}

void alarm_draw(Alarm *a, App *app, const AlarmBoxes *b, double k)
{
    if (a->editing) draw_editor(a, app, b, k);
    else draw_list(a, app, b, k);
}
