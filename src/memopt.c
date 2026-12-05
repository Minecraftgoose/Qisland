/* memopt.c — 提权后回收工作集、备用列表与系统缓存 */
#include "memopt.h"
#include "config.h"

/* 信息类与内存命令的数值取自 phnt 的 ntexapi.h */
#define SI_MEMORY_LIST         80
#define SI_FILE_CACHE_EX       81
#define SI_COMBINE_PHYSICAL    130
#define SI_REGISTRY_RECONCILE  155
#define MC_EMPTY_WORKING_SETS  2
#define MC_FLUSH_MODIFIED      3
#define MC_PURGE_STANDBY       4
#define MC_PURGE_LOW_STANDBY   5

typedef LONG (NTAPI *pNtSetSystemInformation)(ULONG, PVOID, ULONG);

typedef struct {
    SIZE_T CurrentSize;
    SIZE_T PeakSize;
    ULONG  PageFaultCount;
    SIZE_T MinimumWorkingSet;
    SIZE_T MaximumWorkingSet;
    SIZE_T CurrentSizeIncludingTransitionInPages;
    SIZE_T PeakSizeIncludingTransitionInPages;
    ULONG  TransitionRePurposeCount;
    ULONG  Flags;
} SysFileCacheInfo;

typedef struct {
    HANDLE Handle;
    SIZE_T PagesCombined;
    ULONG  Flags;
} MemCombineInfoEx;

/* 打开整理所需的两个特权，缺项时后续调用自行失败 */
static void enable_privileges(void)
{
    static const WCHAR *names[2] = {
        L"SeProfileSingleProcessPrivilege",
        L"SeIncreaseQuotaPrivilege"
    };
    HANDLE tok;
    TOKEN_PRIVILEGES tp;
    int i;

    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return;
    for (i = 0; i < 2; i++) {
        ZeroMemory(&tp, sizeof(tp));
        if (!LookupPrivilegeValueW(NULL, names[i], &tp.Privileges[0].Luid))
            continue;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), NULL, NULL);
    }
    CloseHandle(tok);
}

/* RtlGetVersion 不受清单兼容性层影响，返回真实版本号 */
static void os_version(DWORD *major, DWORD *minor)
{
    typedef LONG (WINAPI *pRtlGetVersion)(LPVOID);
    OSVERSIONINFOEXW os;
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    pRtlGetVersion fn;

    *major = 0; *minor = 0;
    ZeroMemory(&os, sizeof(os));
    os.dwOSVersionInfoSize = sizeof(os);
    if (nt) {
        fn = (pRtlGetVersion)(void *)GetProcAddress(nt, "RtlGetVersion");
        if (fn && fn(&os) == 0) {
            *major = os.dwMajorVersion;
            *minor = os.dwMinorVersion;
            return;
        }
    }
    if (GetVersionExW((LPOSVERSIONINFOW)&os)) {
        *major = os.dwMajorVersion;
        *minor = os.dwMinorVersion;
    }
}

/* 依次回收四类页面与文件缓存，高版本系统再补注册表与页合并 */
static void do_work(void)
{
    static const LONG cmds[4] = {
        MC_EMPTY_WORKING_SETS, MC_FLUSH_MODIFIED,
        MC_PURGE_STANDBY, MC_PURGE_LOW_STANDBY
    };
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    pNtSetSystemInformation fn;
    SysFileCacheInfo sfci;
    MemCombineInfoEx mci;
    DWORD major, minor;
    LONG cmd;
    HWND main;
    int i;

    enable_privileges();
    if (!nt) return;
    fn = (pNtSetSystemInformation)(void *)
         GetProcAddress(nt, "NtSetSystemInformation");
    if (!fn) return;

    for (i = 0; i < 4; i++) {
        cmd = cmds[i];
        fn(SI_MEMORY_LIST, &cmd, sizeof(cmd));
    }

    ZeroMemory(&sfci, sizeof(sfci));
    sfci.MinimumWorkingSet = (SIZE_T)-1;
    sfci.MaximumWorkingSet = (SIZE_T)-1;
    fn(SI_FILE_CACHE_EX, &sfci, sizeof(sfci));

    os_version(&major, &minor);
    if (major > 6 || (major == 6 && minor >= 3))
        fn(SI_REGISTRY_RECONCILE, NULL, 0);
    if (major >= 10) {
        ZeroMemory(&mci, sizeof(mci));
        fn(SI_COMBINE_PHYSICAL, &mci, sizeof(mci));
    }

    main = FindWindowW(WND_CLASS, NULL);
    if (main) PostMessageW(main, WM_APP_MEMOPT_DONE, 0, 0);
}

/* 返回 1 表示提权进程已拉起，调用方据此开始内存环加载动画 */
int memopt_run(HWND hwnd)
{
    static DWORD last = 0;
    WCHAR exe[MAX_PATH];
    HINSTANCE ret;
    DWORD now = qs_now(), n;

    if (last && (DWORD)(now - last) < MEMOPT_THROTTLE_MS) return 0;
    n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    exe[n] = 0;
    ret = ShellExecuteW(hwnd, L"runas", exe, MEMOPT_ARG, NULL, SW_HIDE);
    /* runas 未拉起时本进程已有管理员权限，直接整理并照常回报 */
    if ((INT_PTR)ret <= 32) do_work();
    last = now;
    return 1;
}

int memopt_worker(void)
{
    LPWSTR *argv;
    int argc, i, yes = 0;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 0;
    for (i = 1; i < argc; i++) {
        if (wcscmp(argv[i], MEMOPT_ARG) == 0) { yes = 1; break; }
    }
    LocalFree(argv);
    if (!yes) return 0;
    do_work();
    return 1;
}
