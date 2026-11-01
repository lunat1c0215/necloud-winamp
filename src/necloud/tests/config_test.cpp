#include <windows.h>

#include <cstdio>
#include <string>

#include "../../common/config.h"
#include "../util.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "[PASS]" : "[FAIL]", what);
  if (!ok) ++g_failures;
}

std::string Narrow(const std::wstring& text) { return necloud::WideToUtf8(text); }

}  // namespace

int main() {
  wchar_t temp_root[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, temp_root);
  std::wstring dir = std::wstring(temp_root) + L"necloud_config_test_" +
                     std::to_wstring(GetCurrentProcessId());
  CreateDirectoryW(dir.c_str(), nullptr);
  std::wstring ini_path = dir + L"\\necloud.ini";
  SetEnvironmentVariableW(L"NECLOUD_INI_PATH", ini_path.c_str());

  // 1. Missing file -> EnsureFile writes documented defaults.
  Check(necloud::config::EnsureFile(), "EnsureFile creates missing ini");
  Check(GetFileAttributesW(ini_path.c_str()) != INVALID_FILE_ATTRIBUTES,
        "ini file exists on disk");

  {
    auto settings = necloud::config::Current();
    Check(settings->port == 8787, "default port=8787");
    Check(settings->max_conns == 16, "default max_conns=16");
    Check(settings->refresh_seconds == 300, "default refresh_seconds=300");
    Check(settings->log_level == 1, "default log level=1");
    Check(settings->cache_max_mb == 128, "default cache max_mb=128");
    Check(settings->cache_max_age_days == 7, "default cache max_age_days=7");
    Check(settings->cover_max_mb == 256, "default cover max_mb=256");
    Check(settings->quality == "exhigh", "default quality=exhigh");
  }

  // 2. Hand-edited file: comments, unknown keys, duplicate key, UTF-8 BOM.
  const std::string edited =
      "\xEF\xBB\xBF; user comment\r\n"
      "[server]\r\n"
      "port = 9001\r\n"
      "port=9002\r\n"
      "unknown_key=keepme\r\n"
      "\r\n"
      "[ml]\r\n"
      "refresh_seconds=1\r\n"
      "stall_probe=1\r\n"
      "\r\n"
      "[custom]\r\n"
      "note=hello=world\r\n"
      "\r\n"
      "[playback]\r\n"
      "quality=lossless\r\n";
  Check(necloud::WriteFileUtf8(ini_path, edited), "write hand-edited ini");

  {
    auto settings = necloud::config::Current();
    Check(settings->port == 9001, "first duplicate key wins (9001)");
    Check(settings->refresh_seconds == 5, "refresh_seconds clamped to 5");
    Check(settings->stall_probe, "stall_probe parsed as true");
    Check(settings->quality == "lossless", "quality parsed");
  }

  // 3. SetValue rewrites one key, preserves everything else.
  Check(necloud::config::SetValue(L"server", L"max_conns", L"1000"),
        "SetValue writes max_conns");
  Check(necloud::config::Current()->max_conns == 64, "max_conns clamped to 64");

  std::string text;
  Check(necloud::ReadFileUtf8(ini_path, &text), "read back ini");
  Check(text.find("user comment") != std::string::npos, "comment preserved");
  Check(text.find("unknown_key=keepme") != std::string::npos,
        "unknown key preserved");
  Check(text.find("note=hello=world") != std::string::npos,
        "value containing '=' preserved");
  Check(text.find("max_conns=1000") != std::string::npos, "new value present");

  Check(text.find("9001") != std::string::npos &&
            text.find("9002") == std::string::npos,
        "duplicate stale key removed");

  WIN32_FIND_DATAW leftover = {};
  HANDLE find = FindFirstFileW((dir + L"\\*.tmp.*").c_str(), &leftover);
  Check(find == INVALID_HANDLE_VALUE, "no temp files left behind");
  if (find != INVALID_HANDLE_VALUE) FindClose(find);

  // 4. External edit is picked up without an explicit Reload().
  std::string external = text;
  const std::string from = "quality=lossless";
  size_t quality_pos = external.find(from);
  Check(quality_pos != std::string::npos, "quality line located");
  if (quality_pos != std::string::npos) {
    external.replace(quality_pos, from.size(), "quality=hires");
  }
  Check(necloud::WriteFileUtf8(ini_path, external), "write external edit");
  Check(necloud::config::Current()->quality == "hires",
        "file change auto-reloaded");

  // 5. Invalid values fall back to defaults instead of breaking playback.
  Check(necloud::config::SetValue(L"playback", L"quality", L"ultra"),
        "SetValue accepts unknown quality text");
  Check(necloud::config::Current()->quality == "exhigh",
        "unknown quality falls back to exhigh");
  Check(necloud::config::SetValue(L"server", L"port", L"70000"),
        "SetValue accepts out-of-range port");
  Check(necloud::config::Current()->port == 8787,
        "out-of-range port falls back to 8787");

  // 6. Duplicate [section] blocks (seen in real profiles) are merged.
  const std::string duplicate_sections =
      "[server]\r\n"
      "port=9001\r\n"
      "\r\n"
      "[misc]\r\n"
      "x=1\r\n"
      "\r\n"
      "[server]\r\n"
      "max_conns=8\r\n";
  Check(necloud::WriteFileUtf8(ini_path, duplicate_sections),
        "write duplicate section ini");
  Check(necloud::config::SetValue(L"server", L"port", L"9003"),
        "write into duplicated section");
  std::string merged;
  Check(necloud::ReadFileUtf8(ini_path, &merged), "read merged ini");
  size_t header_count = 0;
  for (size_t pos = merged.find("[server]"); pos != std::string::npos;
       pos = merged.find("[server]", pos + 1)) {
    ++header_count;
  }
  Check(header_count == 1, "duplicate sections merged into one");
  Check(merged.find("max_conns=8") != std::string::npos,
        "unique key from duplicate block preserved");
  Check(merged.find("x=1") != std::string::npos, "other section preserved");
  Check(necloud::config::Current()->max_conns == 8,
        "merged value readable through config");

  DeleteFileW(ini_path.c_str());
  RemoveDirectoryW(dir.c_str());

  std::printf("%s failures=%d\n", g_failures == 0 ? "CONFIG_TEST_OK"
                                                  : "CONFIG_TEST_FAILED",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
