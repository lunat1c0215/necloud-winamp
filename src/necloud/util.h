#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace necloud {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

// 日志级别来自 necloud.ini 的 [log] level（0/1/2/3），默认 Info。
void SetLogLevel(LogLevel level);

std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);
std::string Win32ErrorText(DWORD code);
std::wstring ExecutablePath();
std::wstring ExecutableDirectory();
std::wstring AppDataWinampDirectory();
bool ReadFileUtf8(const std::wstring& path, std::string* out);
bool WriteFileUtf8(const std::wstring& path, const std::string& data);
void Log(const char* fmt, ...);
void LogDebug(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);
void LogW(const wchar_t* fmt, ...);
std::string Trim(std::string value);

}  // namespace necloud
