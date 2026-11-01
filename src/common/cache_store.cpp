#include "cache_store.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <vector>

namespace necloud {
namespace cache {
namespace {

constexpr unsigned long long kFiletimePerDay = 24ull * 60ull * 60ull * 10000000ull;

struct CacheFile {
  std::wstring path;
  unsigned long long written = 0;
  unsigned long long size = 0;
};

std::mutex g_prune_mutex;
std::map<std::wstring, unsigned long long> g_last_pass;

bool CollectFiles(const std::wstring& directory, const wchar_t* pattern,
                  std::vector<CacheFile>* files, unsigned long long* total) {
  files->clear();
  *total = 0;
  WIN32_FIND_DATAW data = {};
  std::wstring query = directory + L"\\" + pattern;
  HANDLE find = FindFirstFileW(query.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return false;
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    ULARGE_INTEGER written = {};
    written.LowPart = data.ftLastWriteTime.dwLowDateTime;
    written.HighPart = data.ftLastWriteTime.dwHighDateTime;
    CacheFile file;
    file.path = directory + L"\\" + data.cFileName;
    file.written = written.QuadPart;
    file.size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
                data.nFileSizeLow;
    *total += file.size;
    files->push_back(std::move(file));
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return true;
}

unsigned long long NowFiletime() {
  FILETIME now = {};
  GetSystemTimeAsFileTime(&now);
  ULARGE_INTEGER value = {};
  value.LowPart = now.dwLowDateTime;
  value.HighPart = now.dwHighDateTime;
  return value.QuadPart;
}

}  // namespace

PruneStats PruneDirectory(const std::wstring& directory, const wchar_t* pattern,
                          unsigned long long max_bytes, int max_age_days,
                          unsigned long long min_interval_ms) {
  PruneStats stats;
  if (directory.empty() || !pattern || !*pattern) return stats;

  const unsigned long long now_tick = GetTickCount64();
  std::lock_guard<std::mutex> lock(g_prune_mutex);
  auto last = g_last_pass.find(directory);
  if (min_interval_ms > 0 && last != g_last_pass.end() &&
      now_tick - last->second < min_interval_ms) {
    return stats;
  }
  g_last_pass[directory] = now_tick;

  std::vector<CacheFile> files;
  unsigned long long total = 0;
  if (!CollectFiles(directory, pattern, &files, &total)) {
    stats.ran = true;
    return stats;
  }
  stats.ran = true;
  stats.bytes_before = total;
  stats.files_before = static_cast<unsigned>(files.size());

  std::vector<CacheFile> kept;
  kept.reserve(files.size());
  const unsigned long long now = NowFiletime();
  const unsigned long long max_age =
      max_age_days > 0 ? static_cast<unsigned long long>(max_age_days) *
                             kFiletimePerDay
                       : 0;
  for (const CacheFile& file : files) {
    const bool expired = max_age > 0 && now > file.written &&
                         now - file.written > max_age;
    if (!expired) {
      kept.push_back(file);
      continue;
    }
    if (DeleteFileW(file.path.c_str())) {
      total -= file.size;
      ++stats.deleted_expired;
    } else {
      ++stats.delete_failed;
      kept.push_back(file);
    }
  }

  if (max_bytes > 0 && total > max_bytes) {
    std::sort(kept.begin(), kept.end(),
              [](const CacheFile& a, const CacheFile& b) {
                return a.written < b.written;
              });
    for (const CacheFile& file : kept) {
      if (total <= max_bytes) break;
      if (DeleteFileW(file.path.c_str())) {
        total -= file.size;
        ++stats.deleted_oversize;
      } else {
        ++stats.delete_failed;
      }
    }
  }

  stats.bytes_after = total;
  stats.files_after =
      stats.files_before - stats.deleted_expired - stats.deleted_oversize;
  return stats;
}

unsigned long long DirectoryBytes(const std::wstring& directory,
                                  const wchar_t* pattern) {
  unsigned long long total = 0;
  if (directory.empty() || !pattern || !*pattern) return 0;
  WIN32_FIND_DATAW data = {};
  std::wstring query = directory + L"\\" + pattern;
  HANDLE find = FindFirstFileW(query.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return 0;
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    total += (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
             data.nFileSizeLow;
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return total;
}

}  // namespace cache
}  // namespace necloud
