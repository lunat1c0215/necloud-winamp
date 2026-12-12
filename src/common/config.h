#pragma once

#include <windows.h>

#include <memory>
#include <string>

namespace necloud {
namespace config {

// Runtime settings shared by gen_necloud.dll and ml_necloud.dll.
// Source of truth: %APPDATA%\Winamp\necloud.ini (override: NECLOUD_INI_PATH).
// Defaults must stay identical to the values previously hard-coded in each
// module so that an untouched install keeps its current behaviour.
struct Settings {
  // [server]
  int port = 8787;
  int max_conns = 16;
  // [ml]
  int refresh_seconds = 300;
  bool stall_probe = false;
  bool uia_opt_out = false;
  int snapshot_max_age_days = 7;
  // [log]
  int log_level = 1;
  // [cache]
  int cache_max_mb = 128;
  int cache_max_age_days = 7;
  int cover_max_mb = 256;
  int cover_max_age_days = 30;
  // [playback]
  std::string quality = "exhigh";
  int url_cache_ttl_seconds = 300;
  int url_cache_entries = 256;
  // 整曲预取（栈式 LRU 缓存）
  bool prefetch = true;
  int prefetch_lead_seconds = 90;
  int prefetch_cache_mb = 512;
};

// Returns a process-wide snapshot. The snapshot is refreshed automatically
// when the ini file's size or last-write time changes, so a settings dialog in
// one DLL is visible to the other without explicit plumbing.
std::shared_ptr<const Settings> Current();

// Forces a re-read. Call after writing values programmatically.
void Reload();

const std::wstring& IniPath();

// Creates the ini with documented defaults when it does not exist yet.
bool EnsureFile();

// Rewrites a single key atomically (temp file + rename) while preserving
// comments, unknown keys and section order. Cross-process serialised.
bool SetValue(const wchar_t* section, const wchar_t* key,
              const std::wstring& value);

// Reads a key from the UTF-8 ini, returning default_value when missing.
std::wstring GetValue(const wchar_t* section, const wchar_t* key,
                      const std::wstring& default_value);

bool IsKnownQuality(const std::string& quality);

// Broadcast when settings change, so the general-purpose plugin can refresh
// its copy of the ini (log level is cached inside each DLL).
inline UINT ConfigChangedMessage() {
  static const UINT message = RegisterWindowMessageW(L"NECloud.ConfigChanged");
  return message;
}

}  // namespace config
}  // namespace necloud
