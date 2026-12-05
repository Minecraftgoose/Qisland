/* dl_engine.h — 统一多线程下载引擎：多源、动态分片、单线程自动降级 */
#ifndef QISLAND_DL_ENGINE_H
#define QISLAND_DL_ENGINE_H

#include "common.h"

#define DL_MAX_TASKS     8
#define DL_MAX_SOURCES   4
#define DL_URL_CHARS     1024
#define DL_LABEL_CHARS   128
#define DL_ERR_CHARS     1024
#define DL_TTF_MIN_BYTES 1048576        /* 有效 OPPO Sans 4.0 约 22.7 MB */

enum { DL_KIND_MANUAL = 0, DL_KIND_UPDATE = 1, DL_KIND_FONT = 2 };
enum { DL_VAL_NONE = 0, DL_VAL_PE = 1, DL_VAL_TTF = 2 };
enum { DL_ST_RUN = 0, DL_ST_OK = 1, DL_ST_FAIL = 2, DL_ST_CANCEL = 3 };

/* 文件下载的默认源，设置页「更新」里三选一；其余源按顺序回退 */
enum { DL_SRC_DIRECT = 0, DL_SRC_GHPROXY = 1, DL_SRC_KAIYUAN = 2, DL_SRC_COUNT = 3 };

void        dl_source_set(int src);
int         dl_source_get(void);
const char *dl_source_prefix(int src);   /* 直下返回空串 */
void        dl_source_order(int *out);   /* out[0] 为当前默认源，其余按序回退 */

typedef struct {
    int      id, kind, state;
    WCHAR    label[DL_LABEL_CHARS];
    WCHAR    dst[MAX_PATH];
    char     source[DL_URL_CHARS];
    LONGLONG total, done;
    int      permille, threads, speed;
} DlView;

typedef void (*DlProgress)(void *ctx, LONGLONG done, LONGLONG total, int threads);

void dl_engine_init(void);
void dl_engine_shutdown(void);

/* 注册并同步执行一个任务；调用方自带工作线程，函数内部分片并发 */
int  dl_fetch(const char *const *urls, int nsrc, const WCHAR *dst,
              int kind, int validate, const WCHAR *label,
              volatile LONG *abort, DlProgress progress, void *pctx,
              char *err, int errcap);

/* 下载相关事件统一追加到 %TEMP% 下日志，供各调用点记录 */
void dl_log_line(const char *fmt, ...);

/* TTF 有效性：sfnt 魔数 00 01 00 00 + 最小体积。
   引擎落盘校验与字体缓存存在性判断共用同一套标准，避免两处数值漂移。 */
int  dl_ttf_valid(const WCHAR *path);

int  dl_snapshot(DlView *out, int cap);
int  dl_busy(void);
void dl_cancel(int id);
void dl_clear_finished(void);

#endif /* QISLAND_DL_ENGINE_H */
