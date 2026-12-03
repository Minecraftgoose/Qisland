/* ringplay.c — 闹钟铃声播放：MCI 驱动 MP3，按实际时长循环补满总响铃时间 */
#include "ringplay.h"
#include "config.h"
#include <mmsystem.h>      /* mciSendStringW / PlaySoundW； WIN32_LEAN_AND_MEAN 下需显式包含 */

#define RING_ALIAS      L"qiring"
#define RING_POLL_MS    80
#define RING_TAIL_MS    40

static int        r_active;
static int        r_fallback;      /* MCI 打不开 MP3 时退回系统 WAV 循环音 */
static ULONGLONG  r_deadline;
static ULONGLONG  r_lastPoll;
static DWORD      r_lenMs;
static WCHAR      r_cmd[1024];

static int mci(const WCHAR *cmd, WCHAR *ret, DWORD retCch)
{
    if (ret && retCch) ret[0] = 0;
    return mciSendStringW(cmd, ret, retCch, NULL) == 0;
}

static ULONGLONG now64(void)
{
    return (ULONGLONG)GetTickCount64();
}

static int mode_stopped(void)
{
    WCHAR buf[64];
    if (!mci(L"status " RING_ALIAS L" mode", buf, 64)) return 0;
    return _wcsicmp(buf, L"playing") != 0;
}

static int position_at_end(void)
{
    WCHAR buf[64];
    DWORD pos;
    if (r_lenMs < RING_TAIL_MS * 2) return 0;
    if (!mci(L"status " RING_ALIAS L" position", buf, 64)) return 0;
    pos = (DWORD)_wtoi(buf);
    return pos + RING_TAIL_MS >= r_lenMs;
}

static void replay(void)
{
    if (mci(L"seek " RING_ALIAS L" to start", NULL, 0) &&
        mci(L"play " RING_ALIAS, NULL, 0))
        return;
    mci(L"play " RING_ALIAS L" from 0", NULL, 0);   /* 部分驱动不支持 seek */
}

static void asset_path(WCHAR *out, DWORD cch, const WCHAR *file)
{
    WCHAR exe[1024];
    WCHAR *slash;
    DWORD n = GetModuleFileNameW(NULL, exe, 1024);

    out[0] = 0;
    if (n == 0 || n >= 1024) return;
    exe[n] = 0;
    slash = wcsrchr(exe, L'\\');
    if (!slash) return;
    slash[1] = 0;
    _snwprintf(out, cch, L"%sassets\\%s", exe, file);
    out[cch - 1] = 0;
}

static void open_device(const WCHAR *path)
{
    WCHAR buf[64];

    r_lenMs = 0;
    _snwprintf(r_cmd, 1024, L"open \"%s\" type mpegvideo alias " RING_ALIAS, path);
    r_cmd[1023] = 0;
    if (!mci(r_cmd, NULL, 0)) {
        _snwprintf(r_cmd, 1024, L"open \"%s\" alias " RING_ALIAS, path);
        r_cmd[1023] = 0;
        if (!mci(r_cmd, NULL, 0)) return;
    }
    mci(L"set " RING_ALIAS L" time format milliseconds", NULL, 0);
    if (mci(L"status " RING_ALIAS L" length", buf, 64))
        r_lenMs = (DWORD)_wtoi(buf);
    mci(L"play " RING_ALIAS L" from 0", NULL, 0);
}

void ringplay_start(const WCHAR *assetFile, DWORD ms)
{
    WCHAR path[1024], wav[1024];

    ringplay_stop();
    if (!assetFile || !assetFile[0] || !ms) return;
    asset_path(path, 1024, assetFile);
    if (!path[0] || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return;

    r_active = 1;
    r_deadline = now64() + (ULONGLONG)ms;
    r_lastPoll = 0;

    open_device(path);
    if (r_lenMs > 0) {
        r_fallback = 0;
        return;
    }

    /* MCI 无 MP3 解码器：退回系统 WAV 循环音，仍按同一到点时长收尾 */
    mci(L"close " RING_ALIAS, NULL, 0);
    asset_path(wav, 1024, NOTIFY_SOUND_FILE);
    if (wav[0] && GetFileAttributesW(wav) != INVALID_FILE_ATTRIBUTES) {
        PlaySoundW(wav, NULL, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT);
        r_fallback = 1;
    } else {
        r_active = 0;
    }
}

void ringplay_tick(void)
{
    ULONGLONG now;
    if (!r_active) return;
    now = now64();
    if (now >= r_deadline) { ringplay_stop(); return; }
    if (r_fallback) return;
    if (r_lastPoll && now - r_lastPoll < RING_POLL_MS) return;
    r_lastPoll = now;
    if (mode_stopped() || position_at_end()) replay();
}

void ringplay_stop(void)
{
    if (!r_active) return;
    if (r_fallback)
        PlaySoundW(NULL, NULL, 0);
    else {
        mci(L"stop " RING_ALIAS, NULL, 0);
        mci(L"close " RING_ALIAS, NULL, 0);
    }
    r_active = 0;
    r_fallback = 0;
    r_lenMs = 0;
    r_lastPoll = 0;
}

int ringplay_active(void) { return r_active; }
