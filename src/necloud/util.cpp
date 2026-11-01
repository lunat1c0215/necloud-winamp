#include "util.h"

#include <shlobj.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "../common/config.h"

#pragma comment(lib, "shell32.lib")

namespace necloud {
namespace {

std::mutex g_log_mutex;
std::wstring g_log_path;

std::wstring ComputeLogPath() {
  wchar_t override_path[32768] = {};
  DWORD override_len = GetEnvironmentVariableW(
      L"NECLOUD_LOG_PATH", override_path, _countof(override_path));
  if (override_len > 0 && override_len < _countof(override_path)) {
    return std::wstring(override_path, override_len);
  }
  std::wstring appdata = AppDataWinampDirectory();
  if (!appdata.empty()) {
    CreateDirectoryW(appdata.c_str(), nullptr);
    return appdata + L"\\necloud.log";
  }
  wchar_t temp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, temp);
  return std::wstring(temp) + L"necloud.log";
}

}  // namespace

std::wstring Utf8ToWide(const std::string& text) {
  if (text.empty()) return std::wstring();
  int len = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                static_cast<int>(text.size()), nullptr, 0);
  if (len <= 0) return std::wstring();
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), len);
  return out;
}

std::string WideToUtf8(const std::wstring& text) {
  if (text.empty()) return std::string();
  int len = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                static_cast<int>(text.size()), nullptr, 0,
                                nullptr, nullptr);
  if (len <= 0) return std::string();
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), len, nullptr, nullptr);
  return out;
}

std::string Win32ErrorText(DWORD code) {
  wchar_t* buffer = nullptr;
  DWORD len = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  std::string text;
  if (len && buffer) {
    text = WideToUtf8(std::wstring(buffer, len));
  }
  if (buffer) LocalFree(buffer);
  if (text.empty()) {
    char raw[32];
    std::snprintf(raw, sizeof(raw), "Win32 error %lu", code);
    text = raw;
  }
  while (!text.empty() && (text.back() == '\r' || text.back() == '\n' ||
                           text.back() == ' ')) {
    text.pop_back();
  }
  return text;
}

std::wstring ExecutablePath() {
  std::vector<wchar_t> buffer(1024);
  for (;;) {
    DWORD len = GetModuleFileNameW(nullptr, buffer.data(),
                                   static_cast<DWORD>(buffer.size()));
    if (len == 0) return std::wstring();
    if (len + 1 < buffer.size()) return std::wstring(buffer.data(), len);
    buffer.resize(buffer.size() * 2);
  }
}

std::wstring ExecutableDirectory() {
  std::wstring path = ExecutablePath();
  size_t pos = path.find_last_of(L"\\/");
  return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

std::wstring AppDataWinampDirectory() {
  PWSTR roaming = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr,
                                  &roaming))) {
    return std::wstring();
  }
  std::wstring path = std::wstring(roaming) + L"\\Winamp";
  CoTaskMemFree(roaming);
  return path;
}

bool ReadFileUtf8(const std::wstring& path, std::string* out) {
  if (!out) return false;
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size = {};
  if (!GetFileSizeEx(file, &size) || size.QuadPart > 16 * 1024 * 1024) {
    CloseHandle(file);
    return false;
  }
  out->resize(static_cast<size_t>(size.QuadPart));
  DWORD read = 0;
  BOOL ok = out->empty() ||
            ReadFile(file, out->data(), static_cast<DWORD>(out->size()), &read,
                     nullptr);
  CloseHandle(file);
  if (!ok || read != out->size()) return false;
  if (out->size() >= 3 && static_cast<unsigned char>((*out)[0]) == 0xEF &&
      static_cast<unsigned char>((*out)[1]) == 0xBB &&
      static_cast<unsigned char>((*out)[2]) == 0xBF) {
    out->erase(0, 3);
  }
  return true;
}

bool WriteFileUtf8(const std::wstring& path, const std::string& data) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  BOOL ok = data.empty() ||
            WriteFile(file, data.data(), static_cast<DWORD>(data.size()),
                      &written, nullptr);
  CloseHandle(file);
  return ok && written == data.size();
}

namespace {

// 单文件上限 2 MB，超限轮转一次并保留 necloud.log.1。
constexpr unsigned long long kMaxLogBytes = 2ull * 1024 * 1024;
HANDLE g_log_file = INVALID_HANDLE_VALUE;
std::atomic<int> g_log_level{-1};

int ReadConfiguredLevel() {
  return config::Current()->log_level;
}

bool ShouldLog(LogLevel level) {
  int configured = g_log_level.load(std::memory_order_relaxed);
  if (configured < 0) {
    configured = ReadConfiguredLevel();
    g_log_level.store(configured, std::memory_order_relaxed);
  }
  return static_cast<int>(level) >= configured;
}

void CloseLogLocked() {
  if (g_log_file != INVALID_HANDLE_VALUE) {
    CloseHandle(g_log_file);
    g_log_file = INVALID_HANDLE_VALUE;
  }
}

bool OpenLogLocked() {
  if (g_log_file != INVALID_HANDLE_VALUE) return true;
  if (g_log_path.empty()) g_log_path = ComputeLogPath();
  if (g_log_path.empty()) return false;
  g_log_file = CreateFileW(g_log_path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  return g_log_file != INVALID_HANDLE_VALUE;
}

void RotateIfNeededLocked(size_t extra_bytes) {
  LARGE_INTEGER size = {};
  if (!GetFileSizeEx(g_log_file, &size)) return;
  if (static_cast<unsigned long long>(size.QuadPart) + extra_bytes <=
      kMaxLogBytes) {
    return;
  }
  CloseLogLocked();
  std::wstring backup = g_log_path + L".1";
  MoveFileExW(g_log_path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
  OpenLogLocked();
}

void LogV(LogLevel level, const char* fmt, va_list ap) {
  if (!ShouldLog(level)) return;
  char line[2048];
  vsnprintf(line, sizeof(line), fmt, ap);
  OutputDebugStringA(line);
  OutputDebugStringA("\n");

  std::lock_guard<std::mutex> lock(g_log_mutex);
  if (!OpenLogLocked()) return;
  SYSTEMTIME st = {};
  GetLocalTime(&st);
  char prefix[64];
  int prefix_len = std::snprintf(prefix, sizeof(prefix), "%02u:%02u:%02u.%03u ",
                                 st.wHour, st.wMinute, st.wSecond,
                                 st.wMilliseconds);
  const size_t line_len = strlen(line);
  RotateIfNeededLocked(static_cast<size_t>(prefix_len) + line_len + 2);
  DWORD written = 0;
  WriteFile(g_log_file, prefix, static_cast<DWORD>(prefix_len), &written,
            nullptr);
  WriteFile(g_log_file, line, static_cast<DWORD>(line_len), &written, nullptr);
  WriteFile(g_log_file, "\r\n", 2, &written, nullptr);
}

}  // namespace

void SetLogLevel(LogLevel level) {
  g_log_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

void Log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  LogV(LogLevel::Info, fmt, ap);
  va_end(ap);
}

void LogDebug(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  LogV(LogLevel::Debug, fmt, ap);
  va_end(ap);
}

void LogWarn(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  LogV(LogLevel::Warn, fmt, ap);
  va_end(ap);
}

void LogError(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  LogV(LogLevel::Error, fmt, ap);
  va_end(ap);
}

void LogW(const wchar_t* fmt, ...) {
  wchar_t line[2048];
  va_list ap;
  va_start(ap, fmt);
  _vsnwprintf_s(line, _countof(line), _TRUNCATE, fmt, ap);
  va_end(ap);
  Log("%s", WideToUtf8(line).c_str());
}

std::string Trim(std::string value) {
  const char* spaces = " \t\r\n";
  size_t first = value.find_first_not_of(spaces);
  if (first == std::string::npos) return std::string();
  size_t last = value.find_last_not_of(spaces);
  return value.substr(first, last - first + 1);
}

}  // namespace necloud
