#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../../common/cache_store.h"

namespace {

int g_failures = 0;

constexpr unsigned long long kMiB = 1024ull * 1024ull;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "[PASS]" : "[FAIL]", what);
  if (!ok) ++g_failures;
}

std::wstring Join(const std::wstring& dir, const wchar_t* name) {
  return dir + L"\\" + name;
}

bool WriteFileOfSize(const std::wstring& path, unsigned long long size) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  std::vector<char> buffer(64 * 1024, 'x');
  unsigned long long written_total = 0;
  bool ok = true;
  while (written_total < size) {
    DWORD chunk = static_cast<DWORD>(
        (size - written_total) < buffer.size() ? (size - written_total)
                                               : buffer.size());
    DWORD written = 0;
    if (!WriteFile(file, buffer.data(), chunk, &written, nullptr) ||
        written != chunk) {
      ok = false;
      break;
    }
    written_total += written;
  }
  CloseHandle(file);
  return ok;
}

// minutes_ago = 0 keeps the current time.
bool SetAge(const std::wstring& path, unsigned long long minutes_ago) {
  HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  FILETIME now = {};
  GetSystemTimeAsFileTime(&now);
  ULARGE_INTEGER value = {};
  value.LowPart = now.dwLowDateTime;
  value.HighPart = now.dwHighDateTime;
  value.QuadPart -= minutes_ago * 60ull * 10000000ull;
  FILETIME stamp = {};
  stamp.dwLowDateTime = value.LowPart;
  stamp.dwHighDateTime = value.HighPart;
  const BOOL ok = SetFileTime(file, nullptr, nullptr, &stamp);
  CloseHandle(file);
  return ok != FALSE;
}

bool Exists(const std::wstring& path) {
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void RemoveTree(const std::wstring& dir) {
  WIN32_FIND_DATAW data = {};
  HANDLE find = FindFirstFileW(Join(dir, L"*").c_str(), &data);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      if (data.cFileName[0] == L'.' &&
          (data.cFileName[1] == L'\0' ||
           (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) {
        continue;
      }
      std::wstring path = Join(dir, data.cFileName);
      if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        RemoveTree(path);
      } else {
        DeleteFileW(path.c_str());
      }
    } while (FindNextFileW(find, &data));
    FindClose(find);
  }
  RemoveDirectoryW(dir.c_str());
}

std::wstring MakeDir(const std::wstring& parent, const wchar_t* name) {
  std::wstring path = Join(parent, name);
  CreateDirectoryW(path.c_str(), nullptr);
  return path;
}

}  // namespace

int main(int argc, char** argv) {
  wchar_t temp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, temp);
  std::wstring root;
  if (argc > 1) {
    int len = MultiByteToWideChar(CP_ACP, 0, argv[1], -1, nullptr, 0);
    if (len > 1) {
      std::wstring wide(static_cast<size_t>(len), L'\0');
      MultiByteToWideChar(CP_ACP, 0, argv[1], -1, wide.data(), len);
      while (!wide.empty() && wide.back() == L'\0') wide.pop_back();
      root = wide;
    }
  }
  if (root.empty()) {
    root = std::wstring(temp) + L"necloud_cache_limit_" +
           std::to_wstring(GetCurrentProcessId());
  }
  CreateDirectoryW(root.c_str(), nullptr);

  // 1. API cache: 200 x 1 MiB, 128 MiB budget, 7 day retention.
  std::wstring api = MakeDir(root, L"api");
  for (int i = 0; i < 200; ++i) {
    wchar_t name[32];
    std::swprintf(name, _countof(name), L"a%03d.bin", i);
    std::wstring path = Join(api, name);
    if (!WriteFileOfSize(path, kMiB)) {
      std::printf("[FAIL] write %ls\n", path.c_str());
      ++g_failures;
      return 1;
    }
    // a000 is the oldest (200 min), a199 the newest (1 min): all inside the
    // 7 day retention window, so eviction here is purely budget driven.
    SetAge(path, static_cast<unsigned long long>(200 - i));
  }
  std::wstring keep = Join(api, L"keep.log");
  WriteFileOfSize(keep, 2 * kMiB);
  SetAge(keep, 30ull * 24ull * 60ull);

  const unsigned long long before = necloud::cache::DirectoryBytes(api, L"*.bin");
  Check(before >= 200 * kMiB && before <= 201 * kMiB,
        "seeded 200 MiB of *.bin files");

  necloud::cache::PruneStats stats = necloud::cache::PruneDirectory(
      api, L"*.bin", 128 * kMiB, 7, 0);
  Check(stats.ran, "prune ran");
  Check(stats.bytes_after <= 128 * kMiB, "api cache <= 128 MiB after prune");
  Check(necloud::cache::DirectoryBytes(api, L"*.bin") <= 128 * kMiB,
        "size on disk matches prune result");
  Check(stats.deleted_oversize > 0, "oldest files deleted for budget");
  Check(!Exists(Join(api, L"a000.bin")), "oldest file removed");
  Check(Exists(Join(api, L"a199.bin")), "newest file kept");
  Check(Exists(keep), "non-matching file untouched");
  std::printf("       api: %llu -> %llu bytes, files %u -> %u (expired=%u "
              "oversize=%u)\n",
              stats.bytes_before, stats.bytes_after, stats.files_before,
              stats.files_after, stats.deleted_expired,
              stats.deleted_oversize);

  necloud::cache::PruneStats throttled =
      necloud::cache::PruneDirectory(api, L"*.bin", 128 * kMiB, 7, 60000);
  Check(!throttled.ran, "second pass within 60 s is skipped");
  necloud::cache::PruneStats forced =
      necloud::cache::PruneDirectory(api, L"*.bin", 128 * kMiB, 7, 0);
  Check(forced.ran, "interval 0 forces a pass");
  Check(forced.bytes_after == stats.bytes_after, "no-op pass keeps size");

  // 2. Retention: 8 day old files expire, fresh ones stay.
  std::wstring expire = MakeDir(root, L"expire");
  for (int i = 0; i < 10; ++i) {
    wchar_t name[32];
    std::swprintf(name, _countof(name), L"e%02d.bin", i);
    std::wstring path = Join(expire, name);
    WriteFileOfSize(path, 64 * 1024);
    SetAge(path, i < 5 ? 8ull * 24ull * 60ull : 0);
  }
  necloud::cache::PruneStats age_stats =
      necloud::cache::PruneDirectory(expire, L"*.bin", 0, 7, 0);
  Check(age_stats.deleted_expired == 5, "5 files older than 7 days deleted");
  Check(!Exists(Join(expire, L"e00.bin")), "expired file removed");
  Check(Exists(Join(expire, L"e09.bin")), "fresh file kept");
  Check(necloud::cache::DirectoryBytes(expire, L"*.bin") == 5 * 64 * 1024,
        "remaining bytes are the fresh files");

  // 3. Budget is parameterised (cover cache uses 256 MiB / 30 days).
  std::wstring budget = MakeDir(root, L"budget");
  for (int i = 0; i < 40; ++i) {
    wchar_t name[32];
    std::swprintf(name, _countof(name), L"b%02d.bin", i);
    std::wstring path = Join(budget, name);
    WriteFileOfSize(path, kMiB);
    SetAge(path, static_cast<unsigned long long>(40 - i) * 60ull);
  }
  necloud::cache::PruneStats small =
      necloud::cache::PruneDirectory(budget, L"*.bin", 8 * kMiB, 3650, 0);
  Check(small.bytes_after <= 8 * kMiB, "8 MiB budget honoured");
  Check(Exists(Join(budget, L"b39.bin")), "newest kept under small budget");
  Check(!Exists(Join(budget, L"b00.bin")), "oldest removed under small budget");

  RemoveTree(root);
  std::printf("%s failures=%d\n",
              g_failures == 0 ? "CACHE_LIMIT_OK" : "CACHE_LIMIT_FAILED",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
