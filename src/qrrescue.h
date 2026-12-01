/* qrrescue.h — 圆点码会让 quirc 把网格尺寸算错，按角点重采样重试 */
#ifndef QISLAND_QRRESCUE_H
#define QISLAND_QRRESCUE_H

#include "common.h"
#include "vendor/quirc.h"

/* 成功返回 1，填 data、修正后的四角与实际网格尺寸；预算用尽返回 0 */
int qrs_rescue_grid(struct quirc *qr, int idx,
                    const uint8_t *gray, int W, int H, int threshold,
                    struct quirc_data *out,
                    struct quirc_point corners[4], int *gridSize,
                    int *budget);

#endif
