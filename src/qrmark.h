/* qrmark.h — 扫码结果在屏幕上标出可点击蓝圆 */
#ifndef QISLAND_QRMARK_H
#define QISLAND_QRMARK_H

#include "common.h"
#include "qrscan.h"

void qrmark_show(App *a, const QrsItem *items, int count);
void qrmark_hide(void);

#endif
