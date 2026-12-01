/* qrscan.h — 扫码中岛：屏幕二维码识别、多选与打开 */
#ifndef QISLAND_QRS_H
#define QISLAND_QRS_H

#include "common.h"

#define QRS_MAX        12
#define QRS_TEXT_MAX   1024
#define QRS_LINE_MAX   128
#define QRS_LABEL_MAX  16

typedef struct { double x, y, w, h; } QrsBox;

typedef struct {
    QrsBox title, btn, status, list;
} QrsBoxes;

typedef struct {
    WCHAR text[QRS_TEXT_MAX];
    WCHAR line[QRS_LINE_MAX];
    WCHAR label[QRS_LABEL_MAX];
    int   len;
    int   isUrl;
    int   cx, cy;
} QrsItem;

typedef struct {
    QrsItem items[QRS_MAX];
    int count, total;
    int top, hoverRow, selected;
    int busy, scans;
    int px, lineH, visRows;
    double areaX, areaY, areaW, areaH;
} QrScan;

void qrs_init(QrScan *q);
void qrs_shutdown(QrScan *q);
/* 工作线程抓整块虚拟屏幕并交给 quirc，结果由完成消息交回主线程 */
void qrs_start(QrScan *q, HWND hwnd);
void qrs_on_done(QrScan *q, LPARAM lp);
void qrs_click(QrScan *q, App *a, const QrsBoxes *b, int x, int y);
int  qrs_hover_row(QrScan *q, App *a, const QrsBoxes *b, int x, int y);
void qrs_scroll(QrScan *q, int rows);
void qrs_draw(QrScan *q, App *a, const QrsBoxes *b, double k);

#endif
