#ifndef NXGM_LOGGER_H
#define NXGM_LOGGER_H

#include <stddef.h>
#include <stdbool.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LOG_LEVEL_INFO  = 0,
    LOG_LEVEL_WARN  = 1,
    LOG_LEVEL_ERROR = 2
} LogLevel;

/* Initializes the thread-safe file logger.
 * Detects the .nro parent directory from argv0 (fallback: sdmc:/switch/NXXCIConverter/)
 * and opens <dir>/nx_xci_converter.log. Flushes after every entry. */
bool logger_init(const char *argv0);

/* Flushes and closes the log file cleanly. */
void logger_exit(void);

/* Returns the full resolved log file path (e.g. "sdmc:/switch/NXXCIConverter/nx_xci_converter.log"). */
const char *logger_get_path(void);

/* Returns the detected .nro base directory without trailing slash. */
const char *logger_get_base_dir(void);

/* Core printf-style logging functions (thread-safe, immediate fflush). */
void logger_log(LogLevel level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* Diagnostic log with monotonic tick-ms, immediate fflush, and fsdevCommitDevice("sdmc"). */
void logger_diag(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void logger_log_result(LogLevel level, const char *context, Result rc);
void logger_log_errno(LogLevel level, const char *context, int err_no);

#define LOG_INFO(...)           logger_log(LOG_LEVEL_INFO,  __VA_ARGS__)
#define LOG_WARN(...)           logger_log(LOG_LEVEL_WARN,  __VA_ARGS__)
#define LOG_ERROR(...)          logger_log(LOG_LEVEL_ERROR, __VA_ARGS__)
#define LOG_DIAG(...)           logger_diag(__VA_ARGS__)
#define LOG_RC_WARN(ctx, rc)    logger_log_result(LOG_LEVEL_WARN,  (ctx), (rc))
#define LOG_RC_ERR(ctx, rc)     logger_log_result(LOG_LEVEL_ERROR, (ctx), (rc))
#define LOG_ERRNO(ctx, e)       logger_log_errno(LOG_LEVEL_ERROR,  (ctx), (e))

#ifdef __cplusplus
}
#endif

#endif /* NXGM_LOGGER_H */
