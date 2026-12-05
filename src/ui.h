/* ui.h — 卡片布局、仅图标控件、命中判定、点击/拖动/滚轮 */
#ifndef QISLAND_UI_H
#define QISLAND_UI_H

#include "common.h"
#include "note.h"
#include "clip.h"
#include "qrscan.h"
#include "dlui.h"
#include "alarm.h"

enum {
    H_NONE = 0,
    H_WHEEL,          /* 最左竖条：滚轮切视图 / 点竖点跳卡（**仅竖向阶段注册**，横向组不注册） */
    H_HIDE,           /* 2x2 左上：隐藏 */
    H_BRI,            /* 2x2 右上：亮度，单击切模式 / 拖动调值 */
    H_VOL,            /* 2x2 左下：音量，单击切模式 / 拖动调值 */
    H_TASKMGR,        /* 2x2 右下：任务管理器 */
    H_PLAY,           /* 启动 / 暂停 */
    H_RESET,          /* 重新倒计时 */
    H_SLIDER_VOL,     /* 计时器区上条：音量滑块 */
    H_SLIDER_BRI,     /* 计时器区下条：亮度滑块 */
    H_NUM_H,          /* 计时器 HH：悬浮滚轮调小时 */
    H_NUM_M,          /* 计时器 MM：悬浮滚轮调分钟 */
    H_NUM_S,          /* 计时器 SS：悬浮滚轮调秒 */
    H_NOTE,           /* 便签文本区：点击开始输入、滚轮滚动内容 */
    H_CLIP,           /* 剪贴板历史列表：点击某条写回剪贴板 / 滚轮滚列表 */
    H_CLIP_CLEAR,     /* 右上角 trash-can：清空历史（不动系统剪贴板） */
    H_NOTIFY,         /* 通知卡片本体：点一下关闭 */
    H_NOTIFY_CLOSE,   /* 普通通知右上角 xmark：关闭 */
    H_NOTIFY_SNOOZE,  /* 闹钟通知：5分钟后提醒 */
    H_NOTIFY_STOP,    /* 闹钟通知：✕ 关通知并停铃 */
    H_HDOTS,          /* 底部横向圆点：滚轮组内横切 / 点击圆点跳卡 */
    H_SET_TAB_GEN,    /* 设置页左栏「通用」 */
    H_SET_TAB_UPDATE, /* 设置页左栏「更新」 */
    H_SET_TAB_ABOUT,  /* 设置页左栏「关于」 */
    H_SET_UPDATE_BTN, /* 更新页主按钮：检查 / 下载 / 退出并更新 */
    H_SET_LEAVE,      /* 收起模式：鼠标离开岛收起 */
    H_SET_OUTSIDE,    /* 收起模式：鼠标点击岛外收起 */
    H_SET_FIRST,      /* 收起模式：岛回到第一个卡片时收起 */
    H_SET_NEVER,      /* 收起模式：永不收起 */
    H_SET_AUTOSTART,  /* 开机自启动 */
    H_SET_SRC_0,      /* 更新页下载源：GitHub 直下 */
    H_SET_SRC_1,      /* 更新页下载源：gh-proxy */
    H_SET_SRC_2,      /* 更新页下载源：开源驿站 */
    H_ABOUT_REPO,     /* 关于页仓库链接：点击用系统默认浏览器打开 */
    H_PERF_MEM_RING,  /* 性能页内存圆环：点击整理系统内存 */
    H_QRS_SCAN,       /* 扫码中岛：扫描屏幕 */
    H_QRS_LIST,        /* 扫码中岛：结果列表，行号由坐标算 */
    H_DL_URL,          /* 下载器中岛：下载地址输入框 */
    H_DL_PATH,         /* 下载器中岛：保存位置输入框 */
    H_DL_PICK,         /* 下载器中岛：选择保存位置 */
    H_DL_START,        /* 下载器中岛：开始下载 / 进度按钮 */
    H_DL_LIST,         /* 下载器中岛：全局任务列表 */
    H_ALARM_BACK,      /* 闹钟添加态：标题右侧返回图标 */
    H_ALARM_NAME,      /* 闹钟添加态：名称单行输入 */
    H_ALARM_HOUR,      /* 闹钟添加态：小时读数，悬浮滚轮调 */
    H_ALARM_MINUTE,    /* 闹钟添加态：分钟读数，悬浮滚轮调 */
    H_ALARM_WEEK,      /* 闹钟添加态：7 个星期按钮，序号由坐标算 */
    H_ALARM_RING,      /* 闹钟添加态：铃声选择框 */
    H_ALARM_PREVIEW,   /* 闹钟添加态：试听 */
    H_ALARM_DONE,      /* 闹钟添加态：完成 */
    H_ALARM_ADD,       /* 闹钟列表态：右侧竖条 */
    H_ALARM_LIST,      /* 闹钟列表态：列表行切换启用 */
    H_ALARM_DEL        /* 闹钟列表态：列表行删除 */
};

typedef struct { RECT rc; int id; } HitRect;
typedef struct { double x, y, w, h; } DBoxNotify;

typedef struct {
    int     view;
    int     mode;          /* 0 计时器 / 1 双滑块 */
    int     hoverSeg;      /* 1 / 0=HH / 1=MM / 2=SS，仅用于视觉高亮 */
    HitRect hits[24];
    int     hitN;
    RECT    wheelRect;
    RECT    hdotsRect;        /* 底部横向圆点命中区（非横向组时为 0） */
    int     leavePending;     /* 离开岛后等待延时收起 */
    DWORD   leaveAt;          /* 离开时刻，与 leavePending 成对使用 */
} Ui;

void  ui_init(Ui *u);
void  ui_set_view(App *a, int v);
void  ui_layout(App *a, double w, double h);
void  ui_relayout(App *a);          /* 用当前动画几何重排命中区 */
void  ui_draw(App *a, double w, double h, double k);
int   ui_hit(const App *a, int x, int y);
void  ui_activate(App *a, int id, int x, int y);
void  ui_click(App *a, int x, int y);
void  ui_note_box(const App *a, NoteBox *box);
void  ui_clip_box(const App *a, ClipBox *box);
void  ui_clip_clear_box(const App *a, ClipBox *box);
void  ui_qrs_boxes(const App *a, QrsBoxes *box);
void  ui_dl_boxes(const App *a, DlBoxes *box);
void  ui_alarm_boxes(const App *a, AlarmBoxes *box);
void  ui_notify_boxes(const App *a, DBoxNotify *body, DBoxNotify *close);

double ui_dots_pitch(double cardH, double u);
void   ui_hdots_center(double L, double W, double H, double pitch,
                       int n, int i, double *cx, double *cy);
void  ui_drag(App *a, int id, int x, int y);
void  ui_end_drag(App *a, int id);
void  ui_wheel(App *a, int delta);     /* 竖向滚轮：往下=下一个卡片 */
void  ui_wheel_h(App *a, int delta);   /* 水平滚轮：组内横向切换 */
void  ui_adjust(App *a, int seg, int step);
void  ui_poll(App *a);
void  ui_render(App *a);

/* 倒计时自然归零：自动展开 + 强制显示； 用户任何交互后解除 */
void  ui_countdown_ended(App *a);
void  ui_clear_end(App *a);

const RECT *ui_wheel_rect(const App *a);
RECT  ui_hit_rect(const App *a, int id);
void  ui_click_id(App *a, int id);

#endif /* QISLAND_UI_H */
