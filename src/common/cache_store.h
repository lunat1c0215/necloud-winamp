#pragma once

#include <string>

namespace necloud {
namespace cache {

// Result of one prune pass. `ran == false` means the call was throttled.
struct PruneStats {
  bool ran = false;
  unsigned long long bytes_before = 0;
  unsigned long long bytes_after = 0;
  unsigned files_before = 0;
  unsigned files_after = 0;
  unsigned deleted_expired = 0;
  unsigned deleted_oversize = 0;
  unsigned delete_failed = 0;
};

// Deletes `pattern` files older than max_age_days (0 = never expire), then
// removes the oldest remaining files until the directory fits in max_bytes
// (0 = no size limit).
//
// Throttled per directory: when min_interval_ms > 0 and the previous pass for
// the same directory started less than that long ago, the call returns with
// ran == false. Pass 0 to force a pass.
//
// The pass is serialised inside the process so two threads writing cache files
// cannot walk and delete the same entries at once.
PruneStats PruneDirectory(const std::wstring& directory, const wchar_t* pattern,
                          unsigned long long max_bytes, int max_age_days,
                          unsigned long long min_interval_ms);

// Total size of `pattern` files, without deleting anything (diagnostics).
unsigned long long DirectoryBytes(const std::wstring& directory,
                                  const wchar_t* pattern);

}  // namespace cache
}  // namespace necloud
