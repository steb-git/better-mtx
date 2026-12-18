#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

static FILE* g_log = nullptr;
static std::mutex g_logMutex;

void LogInit(const std::string& path) {
    g_log = std::fopen(path.c_str(), "w");
}

void Log(const char* fmt, ...) {
    if (!g_log) return;
    std::lock_guard lock(g_logMutex);
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_log, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}
