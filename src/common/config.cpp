#include "config.h"

#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "../necloud/util.h"

namespace necloud {
namespace config {
namespace {

constexpr wchar_t kIniFileName[] = L"necloud.ini";
constexpr wchar_t kWriteMutexName[] = L"Local\\NECloud.Ini.Write";

constexpr char kDefaultIni[] =
    "; NECloud for Winamp\r\n"
    "; 0/1 switches are integers (0 = off, 1 = on).\r\n"
    "; Edited by the in-app settings page; safe to edit by hand.\r\n"
    "\r\n"
    "[server]\r\n"
    "; HTTP source port on 127.0.0.1. 0 = pick a free port.\r\n"
    "port=8787\r\n"
    "; Worker pool size, 2..64.\r\n"
    "max_conns=16\r\n"
    "\r\n"
    "[ml]\r\n"
    "; Playlist tree auto-sync interval in seconds, 5..86400.\r\n"
    "refresh_seconds=300\r\n"
    "; 1 = log UI-thread stalls (diagnostics only).\r\n"
    "stall_probe=0\r\n"
    "; 1 = do not expose the song list to UI Automation clients.\r\n"
    "; Turning this off lets screen readers see the list, but comctl32 rebuilds\r\n"
    "; every visible row/column object on each poll (~190 ms per poll).\r\n"
    "uia_opt_out=1\r\n"
    "; Media library snapshot retention, 1..3650 days.\r\n"
    "snapshot_max_age_days=7\r\n"
    "\r\n"
    "[log]\r\n"
    "; 0 = debug, 1 = info, 2 = warn, 3 = error.\r\n"
    "level=1\r\n"
    "\r\n"
    "[cache]\r\n"
    "; API response cache budget and retention.\r\n"
    "max_mb=128\r\n"
    "max_age_days=7\r\n"
    "; Album-art cache budget and retention.\r\n"
    "cover_max_mb=256\r\n"
    "cover_max_age_days=30\r\n"
    "\r\n"
    "[playback]\r\n"
    "; standard | higher | exhigh | lossless | hires\r\n"
    "quality=exhigh\r\n"
    "; Resolved CDN URL memory cache: ttl 30..3600 s, entries 0..4096 (0 = off)\r\n"
    "url_cache_ttl_seconds=300\r\n"
    "url_cache_entries=256\r\n"
    "; Whole-track prefetch: 1 = on, 0 = stream only.\r\n"
    "prefetch=1\r\n"
    "; Start fetching the next track when this many seconds remain.\r\n"
    "prefetch_lead_seconds=90\r\n"
    "; LRU cache for prefetched tracks (oldest-played evicted first).\r\n"
    "prefetch_cache_mb=512\r\n";

struct FileStamp {
  bool valid = false;
  unsigned long long size = 0;
  FILETIME write = {};
};

struct Entry {
  std::string section;
  std::string key;
  std::string value;
};

std::mutex g_mutex;
std::shared_ptr<const Settings> g_settings;
FileStamp g_stamp;

const std::wstring& ResolveIniPath() {
  static const std::wstring path = [] {
    wchar_t override_path[32768] = {};
    DWORD override_len = GetEnvironmentVariableW(
        L"NECLOUD_INI_PATH", override_path, _countof(override_path));
    if (override_len > 0 && override_len < _countof(override_path)) {
      return std::wstring(override_path, override_len);
    }
    std::wstring base = AppDataWinampDirectory();
    if (base.empty()) return std::wstring();
    CreateDirectoryW(base.c_str(), nullptr);
    return base + L"\\" + kIniFileName;
  }();
  return path;
}

FileStamp StatIni(const std::wstring& path) {
  FileStamp stamp;
  if (path.empty()) return stamp;
  WIN32_FILE_ATTRIBUTE_DATA data = {};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
    return stamp;
  }
  if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return stamp;
  stamp.valid = true;
  stamp.size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
               data.nFileSizeLow;
  stamp.write = data.ftLastWriteTime;
  return stamp;
}

bool SameStamp(const FileStamp& a, const FileStamp& b) {
  return a.valid == b.valid && a.size == b.size &&
         a.write.dwLowDateTime == b.write.dwLowDateTime &&
         a.write.dwHighDateTime == b.write.dwHighDateTime;
}

bool IEquals(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool IsValidUtf8(const std::string& text) {
  if (text.empty()) return true;
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                             static_cast<int>(text.size()), nullptr, 0) > 0;
}

// Accepts UTF-8 (with or without BOM), UTF-16LE (BOM) and ANSI.
std::string ToUtf8Text(const std::string& raw) {
  if (raw.size() >= 2 && static_cast<unsigned char>(raw[0]) == 0xFF &&
      static_cast<unsigned char>(raw[1]) == 0xFE) {
    const size_t count = (raw.size() - 2) / sizeof(wchar_t);
    std::wstring wide(count, L'\0');
    if (count) std::memcpy(wide.data(), raw.data() + 2, count * sizeof(wchar_t));
    return WideToUtf8(wide);
  }
  if (IsValidUtf8(raw)) return raw;
  int len = MultiByteToWideChar(CP_ACP, 0, raw.data(),
                                static_cast<int>(raw.size()), nullptr, 0);
  if (len <= 0) return std::string();
  std::wstring wide(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_ACP, 0, raw.data(), static_cast<int>(raw.size()),
                      wide.data(), len);
  return WideToUtf8(wide);
}

void ParseEntries(const std::string& text, std::vector<Entry>* entries) {
  std::string section;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find('\n', pos);
    std::string line =
        text.substr(pos, end == std::string::npos ? std::string::npos
                                                  : end - pos);
    pos = end == std::string::npos ? text.size() + 1 : end + 1;
    line = Trim(line);
    if (line.empty() || line[0] == ';' || line[0] == '#') continue;
    if (line[0] == '[') {
      size_t close = line.find(']');
      if (close != std::string::npos) section = Trim(line.substr(1, close - 1));
      continue;
    }
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    Entry entry;
    entry.section = section;
    entry.key = Trim(line.substr(0, eq));
    entry.value = Trim(line.substr(eq + 1));
    if (!entry.key.empty()) entries->push_back(std::move(entry));
  }
}

std::string Lookup(const std::vector<Entry>& entries, const char* section,
                   const char* key) {
  for (const Entry& entry : entries) {
    if (IEquals(entry.section, section) && IEquals(entry.key, key)) {
      return entry.value;
    }
  }
  return std::string();
}

int ParseInt(const std::string& text, int fallback) {
  if (text.empty()) return fallback;
  char* end = nullptr;
  long value = std::strtol(text.c_str(), &end, 10);
  if (!end || *end != '\0') return fallback;
  return static_cast<int>(value);
}

int Clamp(int value, int low, int high) {
  if (value < low) return low;
  if (value > high) return high;
  return value;
}

Settings Load() {
  Settings settings;
  std::string raw;
  if (!ReadFileUtf8(ResolveIniPath(), &raw)) return settings;
  std::vector<Entry> entries;
  ParseEntries(ToUtf8Text(raw), &entries);
  if (entries.empty()) return settings;

  int port = ParseInt(Lookup(entries, "server", "port"), settings.port);
  if (port < 0 || port > 65535) port = settings.port;
  settings.port = port;
  settings.max_conns =
      Clamp(ParseInt(Lookup(entries, "server", "max_conns"), settings.max_conns),
            2, 64);

  settings.refresh_seconds = Clamp(
      ParseInt(Lookup(entries, "ml", "refresh_seconds"),
               settings.refresh_seconds),
      5, 86400);
  settings.stall_probe = ParseInt(Lookup(entries, "ml", "stall_probe"), 0) != 0;
  settings.uia_opt_out =
      ParseInt(Lookup(entries, "ml", "uia_opt_out"), 0) != 0;
  settings.snapshot_max_age_days = Clamp(
      ParseInt(Lookup(entries, "ml", "snapshot_max_age_days"),
               settings.snapshot_max_age_days),
      1, 3650);

  settings.log_level =
      Clamp(ParseInt(Lookup(entries, "log", "level"), settings.log_level), 0, 3);

  settings.cache_max_mb = Clamp(
      ParseInt(Lookup(entries, "cache", "max_mb"), settings.cache_max_mb), 1,
      8192);
  settings.cache_max_age_days = Clamp(
      ParseInt(Lookup(entries, "cache", "max_age_days"),
               settings.cache_max_age_days),
      1, 3650);
  settings.cover_max_mb = Clamp(
      ParseInt(Lookup(entries, "cache", "cover_max_mb"), settings.cover_max_mb),
      16, 8192);
  settings.cover_max_age_days = Clamp(
      ParseInt(Lookup(entries, "cache", "cover_max_age_days"),
               settings.cover_max_age_days),
      1, 3650);

  std::string quality = Lookup(entries, "playback", "quality");
  if (IsKnownQuality(quality)) settings.quality = quality;
  settings.url_cache_ttl_seconds = Clamp(
      ParseInt(Lookup(entries, "playback", "url_cache_ttl_seconds"),
               settings.url_cache_ttl_seconds),
      30, 3600);
  settings.url_cache_entries = Clamp(
      ParseInt(Lookup(entries, "playback", "url_cache_entries"),
               settings.url_cache_entries),
      0, 4096);
  settings.prefetch =
      ParseInt(Lookup(entries, "playback", "prefetch"), 1) != 0;
  settings.prefetch_lead_seconds = Clamp(
      ParseInt(Lookup(entries, "playback", "prefetch_lead_seconds"),
               settings.prefetch_lead_seconds),
      10, 600);
  settings.prefetch_cache_mb = Clamp(
      ParseInt(Lookup(entries, "playback", "prefetch_cache_mb"),
               settings.prefetch_cache_mb),
      32, 16384);
  return settings;
}

bool SectionHeader(const std::string& line, std::string* name) {
  std::string text = Trim(line);
  if (text.size() < 2 || text[0] != '[') return false;
  size_t close = text.find(']');
  if (close == std::string::npos) return false;
  *name = Trim(text.substr(1, close - 1));
  return true;
}

bool KeyLine(const std::string& line, std::string* key) {
  std::string text = Trim(line);
  if (text.empty() || text[0] == ';' || text[0] == '#' || text[0] == '[') {
    return false;
  }
  size_t eq = text.find('=');
  if (eq == std::string::npos) return false;
  *key = Trim(text.substr(0, eq));
  return !key->empty();
}

std::string LowerAscii(const std::string& text) {
  std::string out = text;
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// Older builds wrote through WritePrivateProfileString, which can leave
// duplicated [section] blocks behind. Merge the extra blocks into the first
// one so values cannot diverge depending on the reader.
void MergeDuplicateSections(std::vector<std::string>* lines,
                            const std::string& section) {
  for (;;) {
    std::vector<size_t> headers;
    std::vector<size_t> hits;
    for (size_t i = 0; i < lines->size(); ++i) {
      std::string name;
      if (!SectionHeader((*lines)[i], &name)) continue;
      headers.push_back(i);
      if (IEquals(name, section)) hits.push_back(i);
    }
    if (hits.size() < 2) return;

    auto next_header = [&headers](size_t index) {
      for (size_t candidate : headers) {
        if (candidate > index) return candidate;
      }
      return static_cast<size_t>(-1);
    };

    const size_t first = hits[0];
    const size_t first_end_index = next_header(first);
    const size_t first_end =
        first_end_index == static_cast<size_t>(-1) ? lines->size()
                                                   : first_end_index;
    const size_t dup_start = hits[1];
    const size_t dup_end_index = next_header(dup_start);
    const size_t dup_end = dup_end_index == static_cast<size_t>(-1)
                               ? lines->size()
                               : dup_end_index;

    std::vector<std::string> existing;
    for (size_t i = first + 1; i < first_end; ++i) {
      std::string key;
      if (KeyLine((*lines)[i], &key)) existing.push_back(LowerAscii(key));
    }

    std::vector<std::string> moved;
    for (size_t i = dup_start + 1; i < dup_end; ++i) {
      std::string key;
      if (!KeyLine((*lines)[i], &key)) continue;
      const std::string lower = LowerAscii(key);
      bool duplicate = false;
      for (const std::string& seen : existing) {
        if (seen == lower) {
          duplicate = true;
          break;
        }
      }
      if (duplicate) continue;
      existing.push_back(lower);
      moved.push_back(Trim((*lines)[i]));
    }

    lines->erase(lines->begin() + static_cast<ptrdiff_t>(dup_start),
                 lines->begin() + static_cast<ptrdiff_t>(dup_end));
    lines->insert(lines->begin() + static_cast<ptrdiff_t>(first_end),
                  moved.begin(), moved.end());
  }
}

std::vector<std::string> SplitLines(const std::string& text) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) {
      lines.push_back(text.substr(pos));
      break;
    }
    std::string line = text.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(line);
    pos = end + 1;
  }
  return lines;
}

bool WriteTextAtomic(const std::wstring& path, const std::string& text) {
  static std::atomic<unsigned long long> sequence{0};
  std::wstring temp = path + L".tmp." +
                      std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(sequence.fetch_add(
                          1, std::memory_order_relaxed));
  if (!WriteFileUtf8(temp, text)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  if (!MoveFileExW(temp.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  return true;
}

class WriteGuard {
 public:
  WriteGuard() : handle_(CreateMutexW(nullptr, FALSE, kWriteMutexName)) {
    if (!handle_) return;
    DWORD wait = WaitForSingleObject(handle_, 3000);
    locked_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
  }
  ~WriteGuard() {
    if (!handle_) return;
    if (locked_) ReleaseMutex(handle_);
    CloseHandle(handle_);
  }
  bool locked() const { return locked_; }

 private:
  HANDLE handle_ = nullptr;
  bool locked_ = false;
};

}  // namespace

bool IsKnownQuality(const std::string& quality) {
  return quality == "standard" || quality == "higher" || quality == "exhigh" ||
         quality == "lossless" || quality == "hires";
}

const std::wstring& IniPath() { return ResolveIniPath(); }

std::shared_ptr<const Settings> Current() {
  const std::wstring& path = ResolveIniPath();
  FileStamp stamp = StatIni(path);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_settings || !SameStamp(stamp, g_stamp)) {
    g_settings = std::make_shared<Settings>(Load());
    g_stamp = stamp;
  }
  return g_settings;
}

void Reload() {
  const std::wstring& path = ResolveIniPath();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_settings = std::make_shared<Settings>(Load());
  g_stamp = StatIni(path);
}

bool EnsureFile() {
  const std::wstring& path = ResolveIniPath();
  if (path.empty()) return false;
  WriteGuard guard;
  if (!guard.locked()) return false;
  if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
  if (!WriteTextAtomic(path, kDefaultIni)) return false;
  Reload();
  return true;
}

bool SetValue(const wchar_t* section, const wchar_t* key,
              const std::wstring& value) {
  if (!section || !key || !*section || !*key) return false;
  const std::wstring& path = ResolveIniPath();
  if (path.empty()) return false;

  const std::string section_text = Trim(WideToUtf8(section));
  const std::string key_text = Trim(WideToUtf8(key));
  const std::string value_text = Trim(WideToUtf8(value));
  if (section_text.empty() || key_text.empty()) return false;
  if (value_text.find('\r') != std::string::npos ||
      value_text.find('\n') != std::string::npos) {
    return false;
  }

  WriteGuard guard;
  if (!guard.locked()) return false;

  std::string raw;
  ReadFileUtf8(path, &raw);
  std::vector<std::string> lines = SplitLines(ToUtf8Text(raw));
  MergeDuplicateSections(&lines, section_text);

  size_t header = lines.size();
  size_t section_end = lines.size();
  for (size_t i = 0; i < lines.size(); ++i) {
    std::string name;
    if (!SectionHeader(lines[i], &name)) continue;
    if (header == lines.size()) {
      if (IEquals(name, section_text)) header = i;
      continue;
    }
    section_end = i;
    break;
  }

  bool replaced = false;
  std::vector<std::string> seen_keys;
  if (header != lines.size()) {
    for (size_t i = header + 1; i < section_end; ++i) {
      std::string key;
      if (!KeyLine(lines[i], &key)) continue;
      const std::string lower = LowerAscii(key);
      const bool is_target = IEquals(key, key_text);
      bool duplicate = false;
      for (const std::string& seen : seen_keys) {
        if (seen == lower) {
          duplicate = true;
          break;
        }
      }
      if (duplicate) {
        // Drop stale duplicates left behind by older WritePrivateProfile*
        // calls so the file cannot keep growing.
        lines.erase(lines.begin() + static_cast<ptrdiff_t>(i));
        --i;
        --section_end;
        continue;
      }
      seen_keys.push_back(lower);
      if (!is_target) continue;
      lines[i] = key_text + "=" + value_text;
      replaced = true;
    }
  }

  if (!replaced) {
    if (header == lines.size()) {
      if (!lines.empty() && !Trim(lines.back()).empty()) {
        lines.push_back(std::string());
      }
      lines.push_back("[" + section_text + "]");
      lines.push_back(key_text + "=" + value_text);
    } else {
      lines.insert(lines.begin() + static_cast<ptrdiff_t>(section_end),
                   key_text + "=" + value_text);
    }
  }

  std::string output;
  output.reserve(raw.size() + 64);
  for (const std::string& line : lines) {
    output += line;
    output += "\r\n";
  }

  if (!WriteTextAtomic(path, output)) return false;
  Reload();
  return true;
}

std::wstring GetValue(const wchar_t* section, const wchar_t* key,
                      const std::wstring& default_value) {
  if (!section || !key || !*section || !*key) return default_value;
  std::string raw;
  if (!ReadFileUtf8(ResolveIniPath(), &raw)) return default_value;
  std::vector<Entry> entries;
  ParseEntries(ToUtf8Text(raw), &entries);
  const std::string section_text = Trim(WideToUtf8(section));
  const std::string key_text = Trim(WideToUtf8(key));
  for (const Entry& entry : entries) {
    if (IEquals(entry.section, section_text) &&
        IEquals(entry.key, key_text)) {
      return Utf8ToWide(entry.value);
    }
  }
  return default_value;
}

}  // namespace config
}  // namespace necloud
