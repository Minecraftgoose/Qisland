/* memopt.h — 内存整理：提权进程执行系统级页面回收 */
#ifndef QISLAND_MEMOPT_H
#define QISLAND_MEMOPT_H

#include "common.h"

#define MEMOPT_ARG           L"--memopt"
#define MEMOPT_THROTTLE_MS  2000

/* 主进程：拉起一个提权的自身进程执行整理，失败完全静默 */
void memopt_run(HWND hwnd);
/* 入口处调用：本次是整理进程则执行并返回 1 */
int  memopt_worker(void);

#endif
