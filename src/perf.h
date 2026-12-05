/* perf.h — 第三个小岛（view 2）：性能监测 */
#ifndef QISLAND_PERF_H
#define QISLAND_PERF_H

#include "common.h"

#define PERF_HW_LINES   4       /* 用户要求：不写 C 盘大小和占用，删掉原本第 5 行 */
#define PERF_STR        128

typedef struct {
    /* 实时百分比 0..100 */
    double cpu, mem, disk;
    /* 具体容量（GB），用于硬件信息行 */
    double memTotalGB, memUsedGB;
    double diskTotalGB, diskFreeGB;

    /* 启动时一次性采集的硬件信息 */
    WCHAR  cpuName[PERF_STR];
    WCHAR  gpuName[PERF_STR];
    WCHAR  osName[PERF_STR];
    WCHAR  drive[8];
    int    cores;
    int    bits;
    DWORD  osBuild;

    /* GetSystemTimes 差分基准 */
    ULONGLONG prevTotal, prevIdle;
    int    haveBaseline;
    DWORD  lastSample;
    int    sampleCount;

    /* 内存环加载动画状态，点击时起表，只由主线程读写 */
    DWORD  spinStart;
    DWORD  spinDoneAt;
    int    spinDone;
    int    spinning;

    /* 右侧展示行，每次采样重建（磁盘/内存数值会变） */
    WCHAR  hwLines[PERF_HW_LINES][PERF_STR];
} Perf;

void perf_init(Perf *p);
void perf_shutdown(Perf *p);
/* 到点才采样； 返回 1 表示产生了新样本（调用方据此置脏重绘） */
int  perf_tick(Perf *p, DWORD now);
/* 测试用：立即强制采样一次 */
void perf_force_sample(Perf *p);

/* 内存环加载动画：点击即开始，完成消息置标记，展示够最短时长后结束 */
void perf_spin_begin(Perf *p);
/* 完成消息到达：返回是否仍在展示动画，调用方据此决定是否立即强制采样 */
int  perf_spin_done(Perf *p);
/* 帧驱动：返回是否仍在转，超时自动收尾并置 ended */
int  perf_spin_tick(Perf *p, DWORD now, int *ended);

/* 绘制：W/H 是设备像素（已乘 DPI），k 是展开淡入系数 */
void perf_draw(Perf *p, App *a, double W, double H, double k);

/* 三个圆环的半径。绘制与内存环命中框共用，避免两处比例漂移。
   H 为设备像素，u 为 DPI 系数；上下限同样随 u 缩放。 */
double perf_ring_radius(double H, double u);

/* 供诊断：把硬件信息拼成一行 UTF-8（调用者传缓冲区） */
void perf_hw_summary(const Perf *p, char *out, int cap);
/* 供诊断：第 idx 个环在 val 下的实际 RGB（与绘制同一套插值） */
void perf_ring_rgb(int idx, double val, int *r, int *g, int *b);

#endif /* QISLAND_PERF_H */
