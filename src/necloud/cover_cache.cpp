#include "cover_cache.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

#include "../common/cache_store.h"
#include "../common/config.h"
#include "http_client.h"
#include "util.h"

namespace necloud {
namespace {

constexpr size_t kMaxCoverBytes = 4 * 1024 * 1024;

// [cache] cover_max_mb / cover_max_age_days。0 表示强制执行。
void PruneCoverCache(const std::wstring& directory,
                     unsigned long long min_interval_ms) {
  if (directory.empty()) return;
  auto settings = config::Current();
  const unsigned long long max_bytes =
      static_cast<unsigned long long>(settings->cover_max_mb) * 1024ull *
      1024ull;
  cache::PruneStats stats =
      cache::PruneDirectory(directory, L"*.bin", max_bytes,
                            settings->cover_max_age_days, min_interval_ms);
  if (!stats.ran) return;
  if (stats.deleted_expired || stats.deleted_oversize || stats.delete_failed) {
    Log("[cover] pruned expired=%u oversize=%u failed=%u %llu->%llu bytes",
        stats.deleted_expired, stats.deleted_oversize, stats.delete_failed,
        stats.bytes_before, stats.bytes_after);
  }
}

std::wstring CoverCacheDirectory() {
  static const std::wstring directory = [] {
    std::wstring base = AppDataWinampDirectory();
    if (base.empty()) return std::wstring();
    std::wstring path = base + L"\\necloud_covers";
    CreateDirectoryW(path.c_str(), nullptr);
    PruneCoverCache(path, 0);
    return path;
  }();
  return directory;
}

std::wstring CoverPathFor(long long song_id) {
  if (song_id <= 0) return std::wstring();
  std::wstring directory = CoverCacheDirectory();
  if (directory.empty()) return std::wstring();
  wchar_t name[48];
  std::swprintf(name, _countof(name), L"\\%lld.bin", song_id);
  return directory + name;
}

bool ParseCoverFile(const std::string& raw, CoverBlob* cover) {
  if (!cover || raw.size() < 12 || raw.compare(0, 8, "NCCOVER1") != 0) {
    return false;
  }
  size_t first_newline = raw.find('\n', 8);
  if (first_newline == std::string::npos) return false;
  size_t second_newline = raw.find('\n', first_newline + 1);
  if (second_newline == std::string::npos) return false;
  std::string mime = raw.substr(first_newline + 1,
                                second_newline - first_newline - 1);
  if (mime.empty() || mime.size() > 64) return false;
  size_t data_size = raw.size() - second_newline - 1;
  if (data_size == 0 || data_size > kMaxCoverBytes) return false;
  cover->mime = std::move(mime);
  cover->data.assign(raw, second_newline + 1, std::string::npos);
  return true;
}

}  // namespace

std::string CoverUrlForSize(const std::string& url, int size) {
  if (url.empty()) return std::string();
  return url + (url.find('?') == std::string::npos ? "?" : "&") +
         "param=" + std::to_string(size) + "y" + std::to_string(size);
}

std::string SniffImageMime(const std::string& data) {
  if (data.size() >= 8 &&
      static_cast<unsigned char>(data[0]) == 0x89 &&
      data.compare(1, 3, "PNG") == 0) {
    return "image/png";
  }
  if (data.size() >= 3 && data.compare(0, 3, "GIF") == 0) {
    return "image/gif";
  }
  if (data.size() >= 2 &&
      static_cast<unsigned char>(data[0]) == 0xFF &&
      static_cast<unsigned char>(data[1]) == 0xD8) {
    return "image/jpeg";
  }
  return std::string();
}

bool LoadCachedCover(long long song_id, CoverBlob* cover) {
  if (!cover) return false;
  *cover = CoverBlob();
  std::wstring path = CoverPathFor(song_id);
  if (path.empty()) return false;
  std::string raw;
  if (!ReadFileUtf8(path, &raw)) return false;
  return ParseCoverFile(raw, cover);
}

bool StoreCachedCover(long long song_id, const CoverBlob& cover) {
  if (song_id <= 0 || cover.mime.empty() || cover.data.empty() ||
      cover.data.size() > kMaxCoverBytes) {
    return false;
  }
  std::wstring path = CoverPathFor(song_id);
  if (path.empty()) return false;
  char header[48];
  int header_len =
      std::snprintf(header, sizeof(header), "NCCOVER1 %lld\n",
                    static_cast<long long>(std::time(nullptr)));
  if (header_len <= 0) return false;
  std::string raw(header, static_cast<size_t>(header_len));
  raw += cover.mime;
  raw.push_back('\n');
  raw += cover.data;

  static std::atomic<unsigned long long> sequence{0};
  std::wstring temp =
      path + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
      std::to_wstring(GetTickCount64()) + L"." +
      std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
  if (!WriteFileUtf8(temp, raw)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  if (!MoveFileExW(temp.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  PruneCoverCache(CoverCacheDirectory(), 60ull * 1000ull);
  return true;
}

bool GetOrFetchCover(
    long long song_id, const std::string& cover_url,
    const std::vector<std::pair<std::wstring, std::wstring>>& headers,
    CoverBlob* cover, bool* from_cache, std::string* error) {
  if (from_cache) *from_cache = false;
  if (LoadCachedCover(song_id, cover)) {
    if (from_cache) *from_cache = true;
    return true;
  }
  if (cover_url.empty()) {
    if (error) *error = "cover url missing";
    return false;
  }

  HttpResponse response;
  if (!HttpRequest(L"GET", Utf8ToWide(CoverUrlForSize(cover_url, 500)),
                   headers, std::string(), &response, error)) {
    return false;
  }
  if (response.status != 200 || response.body.empty()) {
    if (error) {
      *error = "cover HTTP " + std::to_string(response.status);
    }
    return false;
  }
  if (response.body.size() > kMaxCoverBytes) {
    if (error) *error = "cover larger than 4 MiB";
    return false;
  }
  CoverBlob fetched;
  fetched.mime = SniffImageMime(response.body);
  if (fetched.mime.empty()) {
    if (error) *error = "cover is not a supported image";
    return false;
  }
  fetched.data = std::move(response.body);
  if (!StoreCachedCover(song_id, fetched)) {
    Log("[cover] store failed id=%lld", song_id);
  }
  *cover = std::move(fetched);
  return true;
}

}  // namespace necloud
