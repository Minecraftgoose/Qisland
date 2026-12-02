/* dlui.h — 多线程下载器中岛：地址 / 保存位置 / 进度按钮 / 全局任务面板 */
#ifndef QISLAND_DLUI_H
#define QISLAND_DLUI_H

#include "common.h"

#define DLUI_TEXT_MAX   1024

typedef struct { double x, y, w, h; } DlBoxR;

typedef struct {
    DlBoxR title, urlLabel, urlEdit, pathLabel, pathEdit, pick, start, list;
} DlBoxes;

typedef struct {
    WCHAR    url[DLUI_TEXT_MAX];
    WCHAR    path[DLUI_TEXT_MAX];
    int      urlLen, pathLen;
    int      focus;               /* 0 无 / 1 地址 / 2 保存位置 */
    int      caret;
    int      anchor;              /* 选区另一端，-1 = 无选区 */
    int      hoverPick, hoverStart, hoverRow, hoverEdit;
    int      busy, scroll, lastOk;
    void    *job;
    DWORD    caretTick;
} DlUi;

void dlui_init(DlUi *d);
void dlui_shutdown(App *a);

void dlui_draw(DlUi *d, App *a, const DlBoxes *b, double k);
int  dlui_hit_row(DlUi *d, App *a, const DlBoxes *b, int x, int y);
int  dlui_hover(DlUi *d, App *a, const DlBoxes *b, int x, int y);
void dlui_click(DlUi *d, App *a, const DlBoxes *b, int x, int y);
void dlui_scroll(DlUi *d, App *a, int rows);
void dlui_on_done(App *a, int ok, void *job);
void dlui_blur(App *a);

int  dlui_message(App *a, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
int  dlui_editing(const App *a);

#endif /* QISLAND_DLUI_H */
