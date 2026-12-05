/* ringplay.c — 铃声资源扫描 + MCI 播放：按实际时长循环补满总响铃时间 */
#include "ringplay.h"
#include "config.h"
#include <mmsystem.h>      /* mciSendStringW / PlaySoundW； WIN32_LEAN_AND_MEAN 下需显式包含 */
#include <stdio.h>
#include <wchar.h>

#define RING_ALIAS      L"qiring"
#define RING_POLL_MS    80
#define RING_TAIL_MS    40
#define RING_MAX        32
#define RING_NAME_CHARS 64

typedef struct {
    WCHAR path[MAX_PATH];
    WCHAR name[RING_NAME_CHARS];
} RingEntry;

static RingEntry r_list[RING_MAX];
static int       r_count;

static int        r_active;
static int        r_fallback;      /* MCI 打不开音频时退回系统 WAV 循环音 */
static ULONGLONG  r_deadline;
static ULONGLONG  r_lastPoll;
static DWORD      r_lenMs;
static WCHAR      r_cmd[1024];

static int mci(const WCHAR *cmd, WCHAR *ret, DWORD retCch)
{
    if (ret && retCch) ret[0] = 0;
    return mciSendStringW(cmd, ret, retCch, NULL) == 0;
}

static ULONGLONG now64(void) { return (ULONGLONG)GetTickCount64(); }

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

/* ---------------------------------------------------------------- bell 目录 */

static const WCHAR *kExts[] = {
    L"mp3", L"wav", L"wma", L"m4a", L"aac", L"ogg", L"flac", L"mid", L"midi", NULL
};

static int sound_ext(const WCHAR *file)
{
    const WCHAR *dot = wcsrchr(file, L'.');
    int i;
    if (!dot || !dot[1]) return 0;
    for (i = 0; kExts[i]; i++)
        if (_wcsicmp(dot + 1, kExts[i]) == 0) return 1;
    return 0;
}

/* 显示名取文件名主干，内置 a1.mp3 显示为「新世界」 */
static void trim_name(const WCHAR *file, WCHAR *out, int cap)
{
    const WCHAR *dot = wcsrchr(file, L'.');
    int n = dot ? (int)(dot - file) : (int)wcslen(file);
    if (_wcsicmp(file, ALARM_BELL_FILE) == 0) {
        _snwprintf(out, cap, L"%s", ALARM_BELL_NAME);
        out[cap - 1] = 0;
        return;
    }
    if (n > cap - 1) n = cap - 1;
    memcpy(out, file, (size_t)n * sizeof(WCHAR));
    out[n] = 0;
}

void ringplay_scan(void)
{
    WCHAR exe[1024], dir[1024], pat[1024];
    WCHAR *slash;
    DWORD n;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int i, j;

    r_count = 0;
    n = GetModuleFileNameW(NULL, exe, 1024);
    if (!n || n >= 1024) return;
    exe[n] = 0;
    slash = wcsrchr(exe, L'\\');
    if (!slash) return;
    slash[1] = 0;
    _snwprintf(dir, 1024, L"%s%s", exe, ALARM_BELL_DIR);
    dir[1023] = 0;
    _snwprintf(pat, 1024, L"%s\\*", dir);
    pat[1023] = 0;

    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!sound_ext(fd.cFileName)) continue;
        if (r_count >= RING_MAX) break;
        _snwprintf(r_list[r_count].path, MAX_PATH,
                   L"%s\\%s", dir, fd.cFileName);
        r_list[r_count].path[MAX_PATH - 1] = 0;
        trim_name(fd.cFileName, r_list[r_count].name, RING_NAME_CHARS);
        r_count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    /* 内置铃声固定索引 0，其余按名称排序，旧 INI 的 ringtone=0 不漂移 */
    for (i = 1; i < r_count; i++) {
        if (_wcsicmp(r_list[i].name, ALARM_BELL_NAME) == 0) {
            RingEntry t = r_list[0];
            r_list[0] = r_list[i];
            r_list[i] = t;
            break;
        }
    }
    for (i = 2; i < r_count; i++) {
        RingEntry t = r_list[i];
        j = i;
        while (j > 1 && _wcsicmp(t.name, r_list[j - 1].name) < 0) {
            r_list[j] = r_list[j - 1];
            j--;
        }
        r_list[j] = t;
    }
}

int ringplay_count(void) { return r_count; }

int ringplay_clamp(int idx)
{
    if (r_count <= 0) return 0;
    if (idx < 0) return 0;
    if (idx >= r_count) return r_count - 1;
    return idx;
}

int ringplay_step(int idx, int step)
{
    int n = r_count;
    if (n <= 0) return 0;
    idx = ringplay_clamp(idx);
    return (idx + (step % n) + n) % n;
}

const WCHAR *ringplay_name(int idx)
{
    return (idx >= 0 && idx < r_count) ? r_list[idx].name : L"";
}

const WCHAR *ringplay_path(int idx)
{
    return (idx >= 0 && idx < r_count) ? r_list[idx].path : L"";
}

/* ---------------------------------------------------------------- 播放 */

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

/* 绝对路径直接用；纯文件名按 exe 同级 bell 目录解释 */
static int resolve_path(WCHAR *out, DWORD cch, const WCHAR *sound)
{
    WCHAR exe[1024];
    WCHAR *slash;
    DWORD n;

    out[0] = 0;
    if (!sound || !sound[0]) return 0;
    if (wcschr(sound, L':') || wcschr(sound, L'\\') || wcschr(sound, L'/')) {
        _snwprintf(out, cch, L"%s", sound);
        out[cch - 1] = 0;
        return 1;
    }
    n = GetModuleFileNameW(NULL, exe, 1024);
    if (!n || n >= 1024) return 0;
    exe[n] = 0;
    slash = wcsrchr(exe, L'\\');
    if (!slash) return 0;
    slash[1] = 0;
    _snwprintf(out, cch, L"%s%s\\%s", exe, ALARM_BELL_DIR, sound);
    out[cch - 1] = 0;
    return 1;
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

void ringplay_start(const WCHAR *sound, DWORD ms)
{
    WCHAR path[1024], wav[1024];

    ringplay_stop();
    if (!sound || !sound[0] || !ms) return;
    if (!resolve_path(path, 1024, sound)) return;
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return;

    r_active = 1;
    r_deadline = now64() + (ULONGLONG)ms;
    r_lastPoll = 0;

    open_device(path);
    if (r_lenMs > 0) {
        r_fallback = 0;
        return;
    }

    /* MCI 无对应解码器：退回系统 WAV 循环音，仍按同一到点时长收尾 */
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
