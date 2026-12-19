#include "log.h"

#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

// Lines are collected in memory and written by a background thread every 200 ms, so a log line never waits for
// the disk (or a virus scanner looking at the file) on the game thread. LogFlush writes them out at once (quitting).
static FILE* g_log = nullptr;
static std::mutex g_logMutex;   // g_pending
static std::mutex g_fileMutex;  // g_log
static std::string g_pending;

// tryOnly: at process exit (other threads already gone, one may have died holding a lock): skip instead of waiting.
void LogFlush(bool tryOnly) {
    std::string out;
    {
        std::unique_lock lock(g_logMutex, std::defer_lock);
        if (tryOnly ? !lock.try_lock() : (lock.lock(), false)) return;
        out.swap(g_pending);
    }
    if (out.empty() || !g_log) return;
    std::unique_lock lock(g_fileMutex, std::defer_lock);
    if (tryOnly ? !lock.try_lock() : (lock.lock(), false)) return;
    std::fwrite(out.data(), 1, out.size(), g_log);
    std::fflush(g_log);
}

static DWORD WINAPI LogThread(LPVOID) {
    for (;;) {
        Sleep(200);
        LogFlush();
    }
}

void LogInit(const std::string& path) {
    g_log = std::fopen(path.c_str(), "w");
    if (g_log)
        if (HANDLE t = CreateThread(nullptr, 0, LogThread, nullptr, 0, nullptr)) CloseHandle(t);
}

void Log(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2048];
    int n = std::snprintf(line, sizeof line, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    int m = std::vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    size_t len = std::min<size_t>(n + (size_t)m, sizeof line - 2);
    if (n + m > (int)sizeof line - 2) {   // longer than the buffer: format again into a string of the right size
        std::string big(n + m + 1, '\0');
        std::memcpy(&big[0], line, n);
        va_start(ap, fmt);
        std::vsnprintf(&big[n], m + 1, fmt, ap);
        va_end(ap);
        big.back() = '\n';
        std::lock_guard lock(g_logMutex);
        g_pending += big;
        return;
    }
    line[len++] = '\n';
    std::lock_guard lock(g_logMutex);
    g_pending.append(line, len);
}
