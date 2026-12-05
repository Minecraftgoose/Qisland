/* alarm.h — 闹钟中岛：列表态与添加态、星期掩码、铃声预留、INI 持久化 */
#ifndef QISLAND_ALARM_H
#define QISLAND_ALARM_H

#include "common.h"

#define ALARM_MAX       6
#define ALARM_NAME_MAX  24          /* 含结尾 0，够放中文名且通知标题不溢出 */
#define ALARM_ROW_H     QS_DP(40.0)
#define ALARM_DEL_W     QS_DP(34.0)
#define ALARM_DOT_R     QS_DP(5.0)
#define ALARM_WEEK_ALL  0x7F        /* bit0=周一 … bit6=周日，0=一次 */

typedef struct { double x, y, w, h; } AlarmBox;

typedef struct {
    AlarmBox title, back;                 /* 两态共用标题 / 编辑态返回图标 */
    AlarmBox list, del, add;              /* 列表态：列表 / 删除列 / 右侧竖条 */
    AlarmBox hour, colon, minute;         /* 编辑态：时间读数 */
    AlarmBox name;                        /* 编辑态：名称单行输入 */
    AlarmBox week;                        /* 编辑态：7 个星期按钮整体 */
    AlarmBox ring, preview, done;         /* 编辑态：铃声选择 / 试听 / 完成 */
} AlarmBoxes;

typedef struct {
    int hour, minute;
    int enabled;
    int weekMask;
    int ringtone;
    int firedDate;      /* 上次触发的 yyyymmdd，同一天同分钟不重复 */
    WCHAR name[ALARM_NAME_MAX];
} AlarmItem;

typedef struct {
    AlarmItem items[ALARM_MAX];
    int count;
    int editing;
    int editHour, editMinute, editWeekMask, editRing;
    WCHAR editName[ALARM_NAME_MAX];
    int editNameLen;
    int nameFocus, nameCaret, nameAnchor;
    int top, hoverRow;
    ULONGLONG startKey, lastKey;
    WCHAR ini[MAX_PATH];
} Alarm;

void alarm_init(Alarm *a);
void alarm_shutdown(Alarm *a);
void alarm_tick(Alarm *a, App *app, DWORD now);
/* 稍后提醒沿用当前通知标题作为名称 */
void alarm_snooze(Alarm *a, App *app, int ringtone, const WCHAR *name);
void alarm_name_blur(Alarm *a, App *app);
int  alarm_name_focused(const Alarm *a);
int  alarm_message(App *a, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void alarm_draw(Alarm *a, App *app, const AlarmBoxes *b, double k);
void alarm_click(Alarm *a, App *app, const AlarmBoxes *b, int x, int y);
void alarm_scroll(Alarm *a, const AlarmBoxes *b, int rows);
void alarm_adjust(Alarm *a, int seg, int step);
int  alarm_hover(Alarm *a, const AlarmBoxes *b, int x, int y);
int  alarm_wheel_seg(const AlarmBoxes *b, int x, int y);

#endif /* QISLAND_ALARM_H */
