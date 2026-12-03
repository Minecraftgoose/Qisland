/* main.c — Qisland 入口：装配各模块、消息循环、退出清理 */
#include "app.h"
#include "config.h"
#include "window.h"
#include "canvas.h"
#include "font.h"
#include "sys.h"
#include "anim.h"
#include "countdown.h"
#include "note.h"
#include "perf.h"
#include "clip.h"
#include "cards.h"
#include "notify.h"
#include "balloon.h"
#include "tray.h"
#include "input.h"
#include "ui.h"
#include "update.h"
#include "audio.h"
#include "memopt.h"
#include "qrmark.h"
#include "font_dl.h"
#include "dl_engine.h"
#include "dlui.h"
#include "alarm.h"
#include "ringplay.h"

DWORD qs_now(void) { return GetTickCount(); }
double qs_clamp(double v, double a, double b) { return v < a ? a : (v > b ? b : v); }
int    qs_iclamp(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
void   qs_clock_w(WCHAR *out, size_t cap)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snwprintf(out, (int)cap, L"%02d:%02d", st.wHour, st.wMinute);
    out[cap - 1] = 0;
}
void   qs_clock_a(char *out, size_t cap)
{
    WCHAR w[16];
    qs_clock_w(w, 16);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
}

static int single_instance(void)
{
    HANDLE mx = CreateMutexW(NULL, TRUE, MUTEX_NAME);
    if (mx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND old = FindWindowW(WND_CLASS, NULL);
        if (old) {
            DWORD_PTR res = 0;
            LRESULT ok = SendMessageTimeoutW(old, WM_APP_SHOW, 0, 0,
                                             SMTO_ABORTIFHUNG | SMTO_BLOCK,
                                             400, &res);
            if (ok != 0) { CloseHandle(mx); return 1; }
        }
    }
    return 0;   /* 由调用方继续持有 mx（进程退出时系统回收） */
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    static App app;
    App *a = &app;
    int active = 0;
    int swAnim = 0;           /* 设置页开关弹簧是否未收敛，并入帧驱动 */

    (void)prev; (void)cmdline; (void)show;
    if (memopt_worker()) return 0;
    dl_engine_init();
    a->inst = inst;
    a->visible = 1;
    a->dirty = 1;

    if (single_instance()) return 0;

    ui_init(&a->ui);
    dlui_init(&a->dl);
    tooltip_init(&a->tooltip);
    settings_init(&a->settings);   /* 读收起偏好 + 同步注册表自启动真值 */
    if (!window_init(a)) {
        MessageBoxW(NULL, L"Qisland: window init failed", APP_NAME, MB_OK | MB_ICONERROR);
        goto cleanup;
    }
    if (!font_init(&a->fonts, a->u)) {
        MessageBoxW(NULL, L"Qisland: font init failed", APP_NAME, MB_OK | MB_ICONERROR);
        goto cleanup;
    }
    sys_init(&a->sys);
    countdown_init(&a->cd);
    alarm_init(&a->alarm);
    note_init(&a->note);
    perf_init(&a->perf);
    clip_init(&a->clip, a);       /* 需要 hwnd：注册剪贴板 listener */
    qrs_init(&a->qrscan);
    notify_init(&a->notify);
    balloon_init(a);            /* 需要 hwnd：注册 WinEvent 气泡监听（无后台线程） */
    tray_init(a);               /* 需要 hwnd：系统托盘图标 + 右键菜单（NIM_ADD） */
    input_init(a);
    audio_init();               /* 环回捕获在独立线程，窗口与 COM 已就绪 */
    font_dl_start(a->hwnd);     /* 缺 OPPO 字体时后台取回，旧版装过的直接用 */

    a->anim.lastTick = qs_now();
    a->lastRender = a->anim.lastTick;
    anim_intro_begin(&a->anim);
    a->dirty = 0;
    ui_render(a);

    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto cleanup;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        {
            DWORD now = qs_now();
            double dt = (double)(now - a->anim.lastTick) / 1000.0;
            if (dt < 0.0) dt = 0.0;
            if (dt > 0.05) dt = 0.05;
            a->anim.lastTick = now;
            anim_tick(&a->anim, dt, a->ui.view);
            {
                int act = anim_trans_action(&a->anim);
                if (act == ANIM_ACT_HIDE) { window_hide_now(a); continue; }
                if (act == ANIM_ACT_QUIT) { PostQuitMessage(0); continue; }
            }
            swAnim = settings_tick(&a->settings, dt);
            if (!a->qrscan.capturing) ui_poll(a);
            clip_poll(&a->clip, a);
            alarm_tick(&a->alarm, a, now);
            ringplay_tick();                 /* 音频播完即重播，满 60 秒收尾 */
            notify_tick(&a->notify, a, now);
            if (sys_poll(&a->sys, a->hwnd)) a->dirty = 1;

            if (a->visible && a->hover &&
                cards_draw(a->ui.view) == DRAW_PERF &&
                perf_tick(&a->perf, now))
                a->dirty = 1;

            
            if (a->visible && a->anim.exp > 0.02 &&
                !notify_active(&a->notify) &&
                cards_draw(a->ui.view) == DRAW_DATE) {
                SYSTEMTIME st;
                char cs[12];
                GetLocalTime(&st);
                _snprintf(cs, (int)sizeof(cs), "%02d:%02d:%02d",
                          st.wHour, st.wMinute, st.wSecond);
                cs[sizeof(cs) - 1] = 0;
                if (strcmp(cs, a->lastSecClock) != 0) {
                    memcpy(a->lastSecClock, cs, sizeof(cs));
                    a->dirty = 1;
                }
            }

            {
                char c[16];
                int changed, need, spinning, spinEnded = 0;
                int onPerf = a->visible &&
                             cards_draw(a->ui.view) == DRAW_PERF;
                qs_clock_a(c, sizeof(c));
                spinning = perf_spin_tick(&a->perf, now, &spinEnded);
                if (spinEnded) {
                    perf_force_sample(&a->perf);
                    a->dirty = 1;
                }
                if (spinning && onPerf) a->dirty = 1;
                active = anim_active(&a->anim, a->ui.view) || swAnim ||
                         audio_active() || dlui_editing(a) ||
                         (spinning && onPerf) || notify_shaking(&a->notify);
                changed = (strcmp(c, a->lastClock) != 0);
                need = active || a->dirty || changed;
                if (a->dirty) a->dirty = 0;
                if (need && a->visible && !a->qrscan.capturing) {
                    if (!active || now - a->lastRender >= 16) {
                        ui_render(a);
                        a->lastRender = now;
                    }
                }
            }
        }
        Sleep(active ? 8 : 24);
    }

cleanup:
    ringplay_stop();
    qrmark_hide();
    update_shutdown();          /* 先让检查更新的线程收手，别再往将销毁的窗口发消息 */
    font_dl_shutdown();
    dl_engine_shutdown();
    dlui_shutdown(a);
    audio_shutdown();           /* 环回线程不碰窗口，先收手再销毁画布 */
    input_shutdown(a);          /* 编辑中会先保存便签 */
    note_shutdown(&a->note);
    alarm_shutdown(&a->alarm);
    clip_shutdown(&a->clip, a);
    qrs_shutdown(&a->qrscan);
    balloon_shutdown(a);        /* UnhookWinEvent，退出前反注册 */
    tray_shutdown(a);           /* 必须在 window_shutdown 之前：NIM_DELETE 需要 hwnd */
    perf_shutdown(&a->perf);
    window_shutdown(a);
    font_shutdown(&a->fonts);
    sys_shutdown(&a->sys);
    canvas_shutdown(&a->canvas);
    update_launch_pending();
    return 0;
}
