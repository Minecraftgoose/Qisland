/* audio.h — 系统混音环回捕获与频谱驱动量 */
#ifndef QISLAND_AUDIO_H
#define QISLAND_AUDIO_H

#include "common.h"

void   audio_init(void);
void   audio_shutdown(void);
double audio_scale(void);
int    audio_active(void);

#endif
