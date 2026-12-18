#pragma once
#include <string>

void LogInit(const std::string& path);
void Log(const char* fmt, ...);
