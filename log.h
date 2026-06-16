#ifndef LOG_H
#define LOG_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
        LOG_LEVEL_ERROR = 0,
        LOG_LEVEL_WARN,
        LOG_LEVEL_INFO,
        LOG_LEVEL_MAP,
        LOG_LEVEL_EVENT,
} Log_Level;

void log_set_level(Log_Level level);
void log_set_color(bool enabled);

void log_error(const char *fmt, ...);
void log_warn (const char *fmt, ...);
void log_info (const char *fmt, ...);
void log_map  (const char *fmt, ...);
void log_event(const char *fmt, ...);

#endif /* LOG_H */

#ifdef LOG_IMPLEMENTATION

#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static Log_Level log_min_level = LOG_LEVEL_INFO;
static bool log_color = true;
static bool log_color_initialized = false;

void log_set_level(Log_Level level) {
        log_min_level = level;
}

void log_set_color(bool enabled) {
        log_color = enabled;
        log_color_initialized = true;
}

static bool log_use_color(void) {
        if (!log_color_initialized) {
                log_color = isatty(fileno(stderr));
                log_color_initialized = true;
        }
        return log_color;
}

static void log_write(Log_Level level, const char *fmt, va_list args) {
        if (level > log_min_level)
                return;

        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);

        struct tm *tm = localtime(&ts.tv_sec);

        char timebuf[16];
        strftime(timebuf, sizeof(timebuf), "%H:%M:%S", tm);

        bool color = log_use_color();

        const char *prefix;
        const char *color_on  = "";
        const char *color_off = "";

        switch (level) {
        case LOG_LEVEL_ERROR:
                prefix = "ERROR";
                if (color) { color_on = "\x1b[31m"; color_off = "\x1b[0m"; }
                break;
        case LOG_LEVEL_WARN:
                prefix = "WARN ";
                if (color) { color_on = "\x1b[33m"; color_off = "\x1b[0m"; }
                break;
        case LOG_LEVEL_INFO:
                prefix = "INFO ";
                if (color) { color_on = "\x1b[32m"; color_off = "\x1b[0m"; }
                break;
        case LOG_LEVEL_MAP:
                prefix = "MAP  ";
                if (color) { color_on = "\x1b[36m"; color_off = "\x1b[0m"; }
                break;
        case LOG_LEVEL_EVENT:
                prefix = "EVENT";
                if (color) { color_on = "\x1b[35m"; color_off = "\x1b[0m"; }
                break;
        default:
                prefix = "?????";
                break;
        }

        fprintf(stderr,
                "%s.%03ld %s[%s]%s ",
                timebuf,
                ts.tv_nsec / 1000000,
                color_on,
                prefix,
                color_off);

        vfprintf(stderr, fmt, args);
        fputc('\n', stderr);
}

void log_error(const char *fmt, ...) {
        va_list args;
        va_start(args, fmt);
        log_write(LOG_LEVEL_ERROR, fmt, args);
        va_end(args);
}

void log_warn(const char *fmt, ...) {
        va_list args;
        va_start(args, fmt);
        log_write(LOG_LEVEL_WARN, fmt, args);
        va_end(args);
}

void log_info(const char *fmt, ...) {
        va_list args;
        va_start(args, fmt);
        log_write(LOG_LEVEL_INFO, fmt, args);
        va_end(args);
}

void log_map(const char *fmt, ...) {
        va_list args;
        va_start(args, fmt);
        log_write(LOG_LEVEL_MAP, fmt, args);
        va_end(args);
}

void log_event(const char *fmt, ...) {
        va_list args;
        va_start(args, fmt);
        log_write(LOG_LEVEL_EVENT, fmt, args);
        va_end(args);
}

#endif /* LOG_IMPLEMENTATION */
