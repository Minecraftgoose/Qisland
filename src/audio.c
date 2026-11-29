/* audio.c — 系统混音环回捕获，按频谱驱动胶囊右侧圆形缩放 */
#include "audio.h"
#include "config.h"
#include <stddef.h>
#include <audioclient.h>
#include <mmreg.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

DEFINE_GUID(kSubPCM,   0x00000001, 0x0000, 0x0010,
            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);
DEFINE_GUID(kSubFloat, 0x00000003, 0x0000, 0x0010,
            0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);

#define N AUD_FFT_N

typedef struct {
    float   re[N], im[N], win[N], ring[N];
    float   twR[N / 2], twI[N / 2];
    int     rev[N];
    int     have, chans, bits, isFloat, ready;
    double  rate, target;
} An;

static volatile float g_scale = 1.0f;
static volatile LONG  g_stop = 0;
static volatile DWORD g_lastSound = 0;
static HANDLE g_thread = NULL;

static void an_init(An *an, double rate)
{
    int i, j, bit;
    an->rate = rate;
    an->have = 0;
    an->target = 1.0;
    for (i = 0; i < N; i++) {
        an->win[i] = (float)(0.5 - 0.5 * cos(2.0 * M_PI * i / N));
        j = 0;
        for (bit = 0; bit < AUD_FFT_LOG2; bit++)
            if (i & (1 << bit)) j |= 1 << (AUD_FFT_LOG2 - 1 - bit);
        an->rev[i] = j;
    }
    for (i = 0; i < N / 2; i++) {
        an->twR[i] = (float)cos(2.0 * M_PI * i / N);
        an->twI[i] = (float)sin(2.0 * M_PI * i / N);
    }
}

static void fft_run(An *an)
{
    int i, j, len, k;
    for (i = 0; i < N; i++) {
        j = an->rev[i];
        if (j > i) {
            float t = an->re[i]; an->re[i] = an->re[j]; an->re[j] = t;
            t = an->im[i]; an->im[i] = an->im[j]; an->im[j] = t;
        }
    }
    for (len = 2; len <= N; len <<= 1) {
        int half = len >> 1, step = N / len;
        for (i = 0; i < N; i += len) {
            for (k = 0; k < half; k++) {
                int a = i + k, b = a + half, tw = k * step;
                float wr = an->twR[tw], wi = -an->twI[tw];
                float vr = an->re[b] * wr - an->im[b] * wi;
                float vi = an->re[b] * wi + an->im[b] * wr;
                an->re[b] = an->re[a] - vr; an->im[b] = an->im[a] - vi;
                an->re[a] += vr;            an->im[a] += vi;
            }
        }
    }
}

/* 三频段能量占比决定胀大幅度，时域 RMS 决定当前强度 */
static void an_analyze(An *an)
{
    int i, lowB, midB;
    double rms = 0.0, lo = 0.0, md = 0.0, hi = 0.0, tot;
    double binHz, e, wl, wm, wh, amp;
    for (i = 0; i < N; i++) {
        an->re[i] = an->ring[i] * an->win[i];
        an->im[i] = 0.0f;
        rms += (double)an->ring[i] * an->ring[i];
    }
    rms = sqrt(rms / N);
    fft_run(an);
    binHz = an->rate / N;
    lowB = (int)(AUD_LOW_HZ / binHz);
    midB = (int)(AUD_MID_HZ / binHz);
    if (lowB < 2) lowB = 2;
    if (midB <= lowB) midB = lowB + 1;
    for (i = 1; i < N / 2; i++) {
        double m = (double)an->re[i] * an->re[i] + (double)an->im[i] * an->im[i];
        if (i < lowB) lo += m;
        else if (i < midB) md += m;
        else hi += m;
    }
    lo /= (lowB - 1);
    md /= (midB - lowB);
    hi /= (N / 2 - midB);
    tot = lo + md + hi + 1e-12;
    wl = lo / tot; wm = md / tot; wh = hi / tot;
    amp = wl * AUD_AMP_LOW + wm * AUD_AMP_MID + wh * AUD_AMP_HIGH;
    e = qs_clamp((rms - AUD_GATE) / (AUD_SAT - AUD_GATE), 0.0, 1.0);
    e = pow(e, 0.65);
    an->target = 1.0 + e * amp;
    if (e > 0.01) g_lastSound = GetTickCount();
}

static int an_setup(An *an, WAVEFORMATEX *w)
{
    WORD tag = w->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && w->cbSize >= 22) {
        GUID sub;
        memcpy(&sub, (const BYTE *)w + offsetof(WAVEFORMATEXTENSIBLE, SubFormat),
               sizeof(sub));
        if (memcmp(&sub, &kSubFloat, sizeof(sub)) == 0)
            tag = WAVE_FORMAT_IEEE_FLOAT;
        else if (memcmp(&sub, &kSubPCM, sizeof(sub)) == 0)
            tag = WAVE_FORMAT_PCM;
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT && w->wBitsPerSample == 32) an->isFloat = 1;
    else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 16) an->isFloat = 0;
    else return 0;
    an->chans = w->nChannels;
    an->bits = w->wBitsPerSample;
    if (an->chans < 1 || an->chans > 8 || w->nSamplesPerSec < 8000) return 0;
    an_init(an, (double)w->nSamplesPerSec);
    an->ready = 1;
    return 1;
}

static void an_feed(An *an, const BYTE *p, UINT32 frames)
{
    UINT32 i;
    int ch;
    if (!an->ready) return;
    for (i = 0; i < frames; i++) {
        double v = 0.0;
        if (an->isFloat) {
            for (ch = 0; ch < an->chans; ch++) {
                float f;
                memcpy(&f, p + ((size_t)i * an->chans + ch) * 4, 4);
                v += f;
            }
        } else {
            for (ch = 0; ch < an->chans; ch++) {
                short s;
                memcpy(&s, p + ((size_t)i * an->chans + ch) * 2, 2);
                v += (double)s / 32768.0;
            }
        }
        an->ring[an->have++] = (float)(v / an->chans);
        if (an->have == N) { an->have = 0; an_analyze(an); }
    }
}

static DWORD WINAPI audio_thread(LPVOID unused)
{
    An an;
    IMMDeviceEnumerator *pe = NULL;
    IMMDevice *pd = NULL;
    IAudioClient *ac = NULL;
    IAudioCaptureClient *cap = NULL;
    WAVEFORMATEX *wfx = NULL;
    HRESULT hr;
    int comOwn = 0, dead = 0;
    (void)unused;

    ZeroMemory(&an, sizeof(an));
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    if (hr == RPC_E_CHANGED_MODE) comOwn = 0;
    else if (SUCCEEDED(hr)) comOwn = 1;
    else goto out;

    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &IID_IMMDeviceEnumerator, (void **)&pe);
    if (FAILED(hr) || !pe) goto out;
    hr = pe->lpVtbl->GetDefaultAudioEndpoint(pe, eRender, eConsole, &pd);
    if (FAILED(hr) || !pd) goto out;
    hr = pd->lpVtbl->Activate(pd, &IID_IAudioClient, CLSCTX_ALL, NULL,
                              (void **)&ac);
    if (FAILED(hr) || !ac) goto out;
    hr = ac->lpVtbl->GetMixFormat(ac, &wfx);
    if (FAILED(hr) || !wfx || !an_setup(&an, wfx)) goto out;
    hr = ac->lpVtbl->Initialize(ac, AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_LOOPBACK,
                                200000, 0, wfx, NULL);
    if (FAILED(hr)) goto out;
    hr = ac->lpVtbl->GetService(ac, &IID_IAudioCaptureClient, (void **)&cap);
    if (FAILED(hr) || !cap) goto out;
    hr = ac->lpVtbl->Start(ac);
    if (FAILED(hr)) goto out;

    while (!InterlockedCompareExchange(&g_stop, 0, 0)) {
        for (;;) {
            BYTE *data = NULL;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = cap->lpVtbl->GetBuffer(cap, &data, &frames, &flags, NULL, NULL);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED ||
                hr == AUDCLNT_E_SERVICE_NOT_RUNNING) { dead = 1; break; }
            if (hr == AUDCLNT_S_BUFFER_EMPTY || FAILED(hr)) break;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data && frames)
                an_feed(&an, data, frames);
            cap->lpVtbl->ReleaseBuffer(cap, frames);
        }
        if (dead) break;
        {
            DWORD now = GetTickCount();
            double cur = (double)g_scale, k;
            if (now - g_lastSound > AUD_HOLD_MS) an.target = 1.0;
            k = (an.target > cur) ? AUD_ATTACK : AUD_RELEASE;
            cur += (an.target - cur) * k;
            if (fabs(cur - 1.0) < 0.004) cur = 1.0;
            g_scale = (float)cur;
        }
        Sleep(8);
    }
    ac->lpVtbl->Stop(ac);

out:
    if (cap) cap->lpVtbl->Release(cap);
    if (ac)  ac->lpVtbl->Release(ac);
    if (pd)  pd->lpVtbl->Release(pd);
    if (pe)  pe->lpVtbl->Release(pe);
    if (wfx) CoTaskMemFree(wfx);
    if (comOwn) CoUninitialize();
    g_scale = 1.0f;
    return 0;
}

void audio_init(void)
{
    DWORD tid;
    g_scale = 1.0f;
    g_lastSound = 0;
    InterlockedExchange(&g_stop, 0);
    g_thread = CreateThread(NULL, 0, audio_thread, NULL, 0, &tid);
}

void audio_shutdown(void)
{
    if (!g_thread) return;
    InterlockedExchange(&g_stop, 1);
    WaitForSingleObject(g_thread, 2000);
    CloseHandle(g_thread);
    g_thread = NULL;
    g_scale = 1.0f;
}

double audio_scale(void) { return (double)g_scale; }

int audio_active(void)
{
    DWORD now = GetTickCount();
    if (fabs((double)g_scale - 1.0) > 0.003) return 1;
    return (now - g_lastSound) < AUD_HOLD_MS;
}
