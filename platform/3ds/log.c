#include "log.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>

#ifndef INK_RIBBON_BUILD_ID
#define INK_RIBBON_BUILD_ID "unknown"
#endif

#define LOG_DIR  "sdmc:/3ds/ink-ribbon"
#define LOG_PATH LOG_DIR "/log.txt"
#define LOG_PREV LOG_DIR "/log.prev.txt"

static FILE *s_file;
static bool s_mirror;
static u64 s_start_ms;
static char s_buffer[512];

static const char *model_name(u8 model)
{
    switch (model) {
    case CFG_MODEL_3DS:    return "Old 3DS";
    case CFG_MODEL_3DSXL:  return "Old 3DS XL";
    case CFG_MODEL_2DS:    return "2DS";
    case CFG_MODEL_N3DS:   return "New 3DS";
    case CFG_MODEL_N3DSXL: return "New 3DS XL";
    case CFG_MODEL_N2DSXL: return "New 2DS XL";
    default:               return "unknown";
    }
}

void log_open(const char *app_name, bool mirror_to_stdout)
{
    s_mirror = mirror_to_stdout;
    s_start_ms = osGetTime();

    mkdir("sdmc:/3ds", 0777);
    mkdir(LOG_DIR, 0777);
    remove(LOG_PREV);
    rename(LOG_PATH, LOG_PREV);
    s_file = fopen(LOG_PATH, "w");
    if (s_file)
        setvbuf(s_file, s_buffer, _IOLBF, sizeof s_buffer);

    u8 model = 0xFF;
    bool is_new = false;
    if (R_SUCCEEDED(cfguInit())) {
        CFGU_GetSystemModel(&model);
        cfguExit();
    }
    APT_CheckNew3DS(&is_new);

    log_line("%s, build %s, compiled %s %s", app_name, INK_RIBBON_BUILD_ID,
             __DATE__, __TIME__);
    log_line("model: %s (%u), New 3DS CPU: %s", model_name(model), model,
             is_new ? "yes" : "no");
    log_line("kernel version: %lu.%lu.%lu",
             (unsigned long)GET_VERSION_MAJOR(osGetKernelVersion()),
             (unsigned long)GET_VERSION_MINOR(osGetKernelVersion()),
             (unsigned long)GET_VERSION_REVISION(osGetKernelVersion()));
    log_line("heap: %lu KiB, linear heap: %lu KiB",
             (unsigned long)(envGetHeapSize() / 1024),
             (unsigned long)(envGetLinearHeapSize() / 1024));
    log_line("app region: %lu KiB free of %lu KiB",
             (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024),
             (unsigned long)(osGetMemRegionSize(MEMREGION_APPLICATION) / 1024));
    log_line("log file: %s", s_file ? LOG_PATH : "NOT AVAILABLE (SD card?)");
}

void log_line(const char *fmt, ...)
{
    char line[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);

    unsigned long ms = (unsigned long)(osGetTime() - s_start_ms);
    if (s_file) {
        fprintf(s_file, "[%6lu.%03lu] %s\n", ms / 1000, ms % 1000, line);
        fflush(s_file);
    }
    if (s_mirror)
        printf("%s\n", line);
}

void log_close(void)
{
    if (s_file) {
        log_line("log closed");
        fclose(s_file);
        s_file = NULL;
    }
}
