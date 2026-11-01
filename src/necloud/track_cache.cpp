#include "track_cache.h"

#include <windows.h>

#include <cstdio>
#include <mutex>
#include <set>
#include <string>

#include "../common/cache_store.h"
#include "../common/config.h"
#include "util.h"

namespace necloud {
namespace tracks {
namespace {

std::mutex g_cancel_mutex;
std::set<std::string> g_cancelled;

std::string CancelKey(long long song_id, const std::string& level) {
  return std::to_string(song_id) + "|" + level;
}

std::wstring MakeName(long long song_id, const std::string& level,
                      const wchar_t* ext) {
  if (song_id <= 0 || level.empty()) return std::wstring();
  // level 只会是 standard/higher/exhigh/lossless/hires，可直接进文件名。
  return std::to_wstring(song_id) + L"_" + Utf8ToWide(level) + ext;
}

}  // namespace

std::wstring Directory() {
  static const std::wstring directory = [] {
    std::wstring base = AppDataWinampDirectory();
    if (base.empty()) return std::wstring();
    std::wstring path = base + L"\\necloud_tracks";
    CreateDirectoryW(path.c_str(), nullptr);
    return path;
  }();
  return directory;
}

std::wstring PartPath(long long song_id, const std::string& level) {
  const std::wstring dir = Directory();
  const std::wstring name = MakeName(song_id, level, L".part");
  if (dir.empty() || name.empty()) return std::wstring();
  return dir + L"\\" + name;
}

std::wstring FinalPath(long long song_id, const std::string& level) {
  const std::wstring dir = Directory();
  const std::wstring name = MakeName(song_id, level, L".bin");
  if (dir.empty() || name.empty()) return std::wstring();
  return dir + L"\\" + name;
}

unsigned long long FileSize(const std::wstring& path) {
  if (path.empty()) return 0;
  WIN32_FILE_ATTRIBUTE_DATA data = {};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
    return 0;
  }
  return (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
         data.nFileSizeLow;
}

std::wstring LookupPath(long long song_id, const std::string& level) {
  const std::wstring path = FinalPath(song_id, level);
  if (path.empty() || FileSize(path) == 0) return std::wstring();
  // 刷新 mtime：这就是「提到栈顶」。失败不影响命中。
  HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    FILETIME now = {};
    SYSTEMTIME st = {};
    GetSystemTime(&st);
    SystemTimeToFileTime(&st, &now);
    SetFileTime(file, nullptr, nullptr, &now);
    CloseHandle(file);
  }
  return path;
}

bool Commit(const std::wstring& part, const std::wstring& final_path) {
  if (part.empty() || final_path.empty()) return false;
  if (FileSize(part) == 0) {
    DeleteFileW(part.c_str());
    return false;
  }
  DeleteFileW(final_path.c_str());
  if (!MoveFileExW(part.c_str(), final_path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(part.c_str());
    return false;
  }
  return true;
}

bool LookupPartial(long long song_id, const std::string& level,
                   unsigned long long min_bytes, Partial* out) {
  if (!out) return false;
  out->path.clear();
  out->bytes = 0;
  const std::wstring path = PartPath(song_id, level);
  if (path.empty()) return false;
  const unsigned long long size = FileSize(path);
  if (size == 0 || size < min_bytes) return false;
  // 不许超过成品大小，避免脏数据参与拼接。
  out->path = path;
  out->bytes = size;
  return true;
}

void RequestCancel(long long song_id, const std::string& level) {
  std::lock_guard<std::mutex> lock(g_cancel_mutex);
  if (g_cancelled.size() > 512) g_cancelled.clear();
  g_cancelled.insert(CancelKey(song_id, level));
}

bool IsCancelled(long long song_id, const std::string& level) {
  std::lock_guard<std::mutex> lock(g_cancel_mutex);
  return g_cancelled.find(CancelKey(song_id, level)) != g_cancelled.end();
}

void ClearCancel(long long song_id, const std::string& level) {
  std::lock_guard<std::mutex> lock(g_cancel_mutex);
  g_cancelled.erase(CancelKey(song_id, level));
}

void Prune(unsigned long long min_interval_ms) {
  const std::wstring dir = Directory();
  if (dir.empty()) return;
  CleanStaleParts();
  auto settings = config::Current();
  const unsigned long long max_bytes =
      static_cast<unsigned long long>(settings->prefetch_cache_mb) * 1024ull *
      1024ull;
  // max_age_days = 0：不按时间淘汰，只按「最久没播放」挤出栈底。
  cache::PruneStats stats =
      cache::PruneDirectory(dir, L"*.bin", max_bytes, 0, min_interval_ms);
  if (!stats.ran) return;
  if (stats.deleted_oversize || stats.delete_failed) {
    Log("[tracks] pruned oversize=%u failed=%u %llu->%llu bytes",
        stats.deleted_oversize, stats.delete_failed, stats.bytes_before,
        stats.bytes_after);
  }
}

void CleanStaleParts() {
  const std::wstring dir = Directory();
  if (dir.empty()) return;
  WIN32_FIND_DATAW data = {};
  HANDLE find = FindFirstFileW((dir + L"\\*.part").c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return;
  const unsigned long long now = GetTickCount64();
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    ULARGE_INTEGER written = {};
    written.LowPart = data.ftLastWriteTime.dwLowDateTime;
    written.HighPart = data.ftLastWriteTime.dwHighDateTime;
    // FILETIME(100ns) -> 毫秒，粗略比较即可。
    const unsigned long long written_ms = written.QuadPart / 10000ull;
    FILETIME now_ft = {};
    GetSystemTimeAsFileTime(&now_ft);
    ULARGE_INTEGER now_ull = {};
    now_ull.LowPart = now_ft.dwLowDateTime;
    now_ull.HighPart = now_ft.dwHighDateTime;
    const unsigned long long now_ms = now_ull.QuadPart / 10000ull;
    (void)now;
    if (now_ms > written_ms && now_ms - written_ms > 6ull * 3600ull * 1000ull) {
      DeleteFileW((dir + L"\\" + data.cFileName).c_str());
    }
  } while (FindNextFileW(find, &data));
  FindClose(find);
}

}  // namespace tracks
}  // namespace necloud
