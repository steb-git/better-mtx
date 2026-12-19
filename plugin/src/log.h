#pragma once
#include <string>

void LogInit(const std::string& path);
void Log(const char* fmt, ...);
void LogFlush(bool tryOnly = false);   // write pending lines now (they are otherwise written every 200 ms)
