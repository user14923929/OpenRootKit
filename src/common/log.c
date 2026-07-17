/*
 * OpenRootKit - common/log.c
 * Logging subsystem: writes to file + Android logcat
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ork.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>
#include <android/log.h>

#define ORK_LOG_TAG "OpenRootKit"

static FILE          *g_log_file  = NULL;
static int            g_min_level = LOG_INFO;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

static const char *level_str(int level)
{
    switch (level) {
    case LOG_DEBUG: return "D";
    case LOG_INFO:  return "I";
    case LOG_WARN:  return "W";
    case LOG_ERROR: return "E";
    default:        return "?";
    }
}

static int level_to_android(int level)
{
    switch (level) {
    case LOG_DEBUG: return ANDROID_LOG_DEBUG;
    case LOG_INFO:  return ANDROID_LOG_INFO;
    case LOG_WARN:  return ANDROID_LOG_WARN;
    case LOG_ERROR: return ANDROID_LOG_ERROR;
    default:        return ANDROID_LOG_DEFAULT;
    }
}

void ork_log_init(const char *path, int min_level)
{
    pthread_mutex_lock(&g_log_lock);
    g_min_level = min_level;
    if (path) {
        g_log_file = fopen(path, "a");
        if (!g_log_file)
            __android_log_print(ANDROID_LOG_WARN, ORK_LOG_TAG,
                                "Cannot open log file: %s", path);
    }
    pthread_mutex_unlock(&g_log_lock);
}

void ork_log_close(void)
{
    pthread_mutex_lock(&g_log_lock);
    if (g_log_file) {
        fclose(g_log_file);
        g_log_file = NULL;
    }
    pthread_mutex_unlock(&g_log_lock);
}

void ork_log(int level, const char *fmt, ...)
{
    if (level < g_min_level)
        return;

    va_list ap;
    char buf[1024];

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    /* Always write to Android logcat */
    __android_log_print(level_to_android(level), ORK_LOG_TAG, "%s", buf);

    pthread_mutex_lock(&g_log_lock);
    if (g_log_file) {
        /* Timestamp: YYYY-MM-DD HH:MM:SS */
        time_t now = time(NULL);
        struct tm tm_buf;
        localtime_r(&now, &tm_buf);
        char ts[32];
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_buf);

        fprintf(g_log_file, "[%s] [%s] (pid=%d) %s\n",
                ts, level_str(level), (int)getpid(), buf);
        fflush(g_log_file);
    }
    pthread_mutex_unlock(&g_log_lock);
}