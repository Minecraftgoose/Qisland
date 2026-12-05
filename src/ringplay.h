/* ringplay.h — 铃声资源扫描 + MCI 播放，按实际时长循环补满总响铃时间 */
#ifndef QISLAND_RINGPLAY_H
#define QISLAND_RINGPLAY_H

#include "common.h"

/* 扫描 exe 同级 bell 目录里的音频，内置铃声固定排在索引 0 */
void ringplay_scan(void);
int  ringplay_count(void);
int  ringplay_clamp(int idx);
int  ringplay_step(int idx, int step);
const WCHAR *ringplay_name(int idx);
const WCHAR *ringplay_path(int idx);

/* sound 为绝对路径或 bell 目录内文件名；音频不足则循环补满 ms */
void ringplay_start(const WCHAR *sound, DWORD ms);
void ringplay_tick(void);       /* 每帧调用，内部 80ms 节流 */
void ringplay_stop(void);
int  ringplay_active(void);

#endif /* QISLAND_RINGPLAY_H */
