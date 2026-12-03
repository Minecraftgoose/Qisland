/* ringplay.h — 闹钟铃声播放：MCI 驱动 MP3，循环补满指定时长 */
#ifndef QISLAND_RINGPLAY_H
#define QISLAND_RINGPLAY_H

#include "common.h"

/* assetFile 为 assets 目录下的文件名；ms 为总响铃时长，音频不足则循环补满 */
void ringplay_start(const WCHAR *assetFile, DWORD ms);
void ringplay_tick(void);       /* 每帧调用，内部 80ms 节流 */
void ringplay_stop(void);
int  ringplay_active(void);

#endif /* QISLAND_RINGPLAY_H */
