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
    int capturing;            /* 抓屏瞬间窗口隐去，暂停悬停判定 */
    int savedExpanded;        /* 扫描前的展开状态 */
    double savedExp;
    int px, lineH, visRows;
    double areaX, areaY, areaW, areaH;
} QrScan;

void qrs_init(QrScan *q);
void qrs_shutdown(QrScan *q);
/* 主线程收成胶囊并隐去窗口，工作线程抓屏，结果由完成消息交回 */
void qrs_start(QrScan *q, App *a);
void qrs_on_done(QrScan *q, App *a, LPARAM lp);
void qrs_click(QrScan *q, App *a, const QrsBoxes *b, int x, int y);
/* 按序号执行：网址交给浏览器，其余复制并弹通知 */
void qrs_pick(QrScan *q, App *a, int idx);
int  qrs_hover_row(QrScan *q, App *a, const QrsBoxes *b, int x, int y);
void qrs_scroll(QrScan *q, int rows);
void qrs_draw(QrScan *q, App *a, const QrsBoxes *b, double k);

#endif
