#include "netease.h"
#include "account_state.h"
#include "util.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <map>
#include <set>

#include "../common/cache_store.h"
#include "../common/config.h"
#include "../common/url_cache.h"
#include "../third_party/cjson/cJSON.h"
#include "crypto.h"
#include "http_client.h"
#include "util.h"
#include "session.h"

namespace necloud {
namespace {

constexpr wchar_t kApiBase[] = L"https://music.163.com";
constexpr wchar_t kUserAgent[] =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    L"(KHTML, like Gecko) Chrome/126.0 Safari/537.36";

std::string JsonString(cJSON* object, const char* name) {
  cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

long long JsonInt64(cJSON* object, const char* name) {
  cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
  return cJSON_IsNumber(item) ? static_cast<long long>(item->valuedouble) : 0;
}

std::string NormalizeCookie(const std::string& raw) {
  std::string text = Trim(raw);
  if (text.rfind("cookie:", 0) == 0) {
    text = Trim(text.substr(7));
  }
  for (size_t pos = 0; (pos = text.find('\n', pos)) != std::string::npos;) {
    text.replace(pos, 1, "; ");
  }
  std::string out;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(';', start);
    std::string part =
        Trim(text.substr(start, end == std::string::npos ? std::string::npos
                                                         : end - start));
    if (!part.empty() && part.find('=') != std::string::npos) {
      if (!out.empty()) out += "; ";
      out += part;
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return out;
}

void FillSong(cJSON* song, SongInfo* result) {
  if (!cJSON_IsObject(song) || !result) return;
  result->id = JsonInt64(song, "id");
  result->name = JsonString(song, "name");

  cJSON* artists = cJSON_GetObjectItemCaseSensitive(song, "ar");
  if (!cJSON_IsArray(artists)) {
    artists = cJSON_GetObjectItemCaseSensitive(song, "artists");
  }
  if (cJSON_IsArray(artists)) {
    cJSON* artist = nullptr;
    cJSON_ArrayForEach(artist, artists) {
      std::string name = JsonString(artist, "name");
      if (name.empty()) continue;
      if (!result->artist.empty()) result->artist += "/";
      result->artist += name;
    }
  }

  cJSON* album = cJSON_GetObjectItemCaseSensitive(song, "al");
  if (!cJSON_IsObject(album)) {
    album = cJSON_GetObjectItemCaseSensitive(song, "album");
  }
  if (cJSON_IsObject(album)) {
    result->album = JsonString(album, "name");
    result->album_id = JsonInt64(album, "id");
    result->cover_url = JsonString(album, "picUrl");
    if (result->cover_url.empty()) {
      result->cover_url = JsonString(album, "blurPicUrl");
    }
  }
  result->track_number = static_cast<int>(JsonInt64(song, "no"));
  const auto released = static_cast<time_t>(JsonInt64(song, "publishTime") / 1000);
  std::tm date{};
  if (released > 0 && gmtime_s(&date, &released) == 0) result->year = date.tm_year + 1900;
  long long duration_ms = JsonInt64(song, "dt");
  if (!duration_ms) duration_ms = JsonInt64(song, "duration");
  result->duration_seconds =
      static_cast<int>(std::lround(static_cast<double>(duration_ms) / 1000.0));
}

std::wstring BuildUrl(const std::string& path) {
  return std::wstring(kApiBase) + Utf8ToWide(path);
}

uint64_t Fnv1a64(const std::string& text) {
  uint64_t hash = 1469598103934665603ull;
  for (unsigned char c : text) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return hash;
}

int CacheTtlSeconds(const std::string& path) {
  if (path == "/weapi/user/playlist") return 300;
  // 歌词基本不变，按 30 天缓存；翻译与原文一起缓存。
  if (path.rfind("/weapi/song/lyric", 0) == 0) return 30 * 24 * 3600;
  if (path == "/weapi/v6/playlist/detail") return 300;
  if (path == "/weapi/v3/song/detail") return 3600;
  if (path == "/weapi/v1/play/record") return 60;
  if (path == "/weapi/play-record/song/list") return 60;
  if (path == "/weapi/album/sublist") return 300;
  if (path.rfind("/weapi/v1/album/", 0) == 0) return 300;
  return 0;
}

// [cache] max_mb / max_age_days，min_interval_ms=0 表示强制执行。
void PruneApiCache(const std::wstring& directory,
                   unsigned long long min_interval_ms) {
  if (directory.empty()) return;
  auto settings = config::Current();
  const unsigned long long max_bytes =
      static_cast<unsigned long long>(settings->cache_max_mb) * 1024ull * 1024ull;
  cache::PruneStats stats =
      cache::PruneDirectory(directory, L"*.bin", max_bytes,
                            settings->cache_max_age_days, min_interval_ms);
  if (!stats.ran) return;
  if (stats.deleted_expired || stats.deleted_oversize || stats.delete_failed) {
    Log("[cache] api pruned expired=%u oversize=%u failed=%u %llu->%llu bytes "
        "files=%u",
        stats.deleted_expired, stats.deleted_oversize, stats.delete_failed,
        stats.bytes_before, stats.bytes_after, stats.files_after);
  }
}

std::wstring CacheDirectory() {
  static const std::wstring directory = [] {
    std::wstring base = AppDataWinampDirectory();
    if (base.empty()) return std::wstring();
    std::wstring path = base + L"\\necloud_cache";
    CreateDirectoryW(path.c_str(), nullptr);
    PruneApiCache(path, 0);
    return path;
  }();
  return directory;
}

std::wstring CachePathFor(const std::string& path, const std::string& json,
                          const std::string& cookie) {
  std::wstring directory = CacheDirectory();
  if (directory.empty()) return std::wstring();
  std::string key = path;
  key += '\n';
  key += json;
  key += '\n';
  key += cookie;
  wchar_t name[48];
  std::swprintf(name, _countof(name), L"\\%016llx.bin",
                static_cast<unsigned long long>(Fnv1a64(key)));
  return directory + name;
}

bool CacheableResponse(const std::string& body) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) return false;
  cJSON* code = cJSON_GetObjectItemCaseSensitive(parsed, "code");
  bool ok = !cJSON_IsNumber(code) ||
            static_cast<int>(code->valuedouble) == 200;
  cJSON_Delete(parsed);
  return ok;
}

bool ReadCache(const std::wstring& file, int ttl_seconds, std::string* body) {
  if (file.empty() || !body || ttl_seconds <= 0) return false;
  std::string data;
  if (!ReadFileUtf8(file, &data)) return false;
  size_t newline = data.find('\n');
  if (newline == std::string::npos || data.compare(0, 8, "NECLOUD1") != 0) {
    return false;
  }
  long long saved_at = std::strtoll(data.c_str() + 8, nullptr, 10);
  if (saved_at <= 0) return false;
  long long now = static_cast<long long>(std::time(nullptr));
  if (now < saved_at || now - saved_at > ttl_seconds) return false;
  body->assign(data, newline + 1, std::string::npos);
  return !body->empty();
}

void WriteCache(const std::wstring& file, const std::string& body) {
  if (file.empty() || body.empty()) return;
  char header[40];
  int len = std::snprintf(header, sizeof(header), "NECLOUD1 %lld\n",
                          static_cast<long long>(std::time(nullptr)));
  std::string data(header, static_cast<size_t>(len));
  data += body;
  static std::atomic<unsigned long long> sequence{0};
  std::wstring temp =
      file + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
      std::to_wstring(GetTickCount64()) + L"." +
      std::to_wstring(sequence.fetch_add(1, std::memory_order_relaxed));
  if (!WriteFileUtf8(temp, data)) {
    DeleteFileW(temp.c_str());
    return;
  }
  if (!MoveFileExW(temp.c_str(), file.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return;
  }
  // 写入后按 60 秒节流回收，避免一周运行后撑满磁盘；预算本身由
  // [cache] max_mb 控制。
  PruneApiCache(CacheDirectory(), 60ull * 1000ull);
}

}  // namespace

bool NeteaseClient::SetCookie(const std::string& raw_cookie) {
  std::string normalized = NormalizeCookie(raw_cookie);
  if (normalized.find("MUSIC_U=") == std::string::npos) return false;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(cookie_mutex_);
    changed = cookie_ != normalized;
    cookie_ = normalized;
  }
  // Resolved URLs are bound to the account/VIP that produced them.
  if (changed) urlcache::Clear();
  return true;
}

std::string NeteaseClient::cookie() const {
  std::lock_guard<std::mutex> lock(cookie_mutex_);
  return cookie_;
}

bool NeteaseClient::LoadCookie(std::string* error) {
  std::wstring appdata = AppDataWinampDirectory();
  std::wstring exe_dir = ExecutableDirectory();

  wchar_t env_cookie[32768] = {};
  DWORD env_len =
      GetEnvironmentVariableW(L"NECLOUD_COOKIE", env_cookie, _countof(env_cookie));
  if (env_len > 0 && env_len < _countof(env_cookie)) {
    if (SetCookie(WideToUtf8(env_cookie))) {
      Log("[netease] cookie from NECLOUD_COOKIE");
      return true;
    }
  }

  // 1) DPAPI 会话
  std::string session;
  if (LoadSession(&session) && SetCookie(session)) {
    Log("[netease] cookie loaded from encrypted session");
    return true;
  }

  // 2) 旧的明文 cookie：迁移到 DPAPI 后删除明文
  std::vector<std::wstring> candidates;
  if (!appdata.empty()) candidates.push_back(appdata + L"\\necloud.cookie");
  if (!exe_dir.empty()) {
    candidates.push_back(exe_dir + L"\\Plugins\\necloud.cookie");
    candidates.push_back(exe_dir + L"\\..\\ne-proxy\\cookie.txt");
    candidates.push_back(exe_dir + L"\\..\\..\\..\\ne-proxy\\cookie.txt");
  }
  for (const auto& path : candidates) {
    std::string text;
    if (!ReadFileUtf8(path, &text)) continue;
    if (!SetCookie(text)) continue;
    if (SaveSession(cookie())) {
      DeleteFileW(path.c_str());
      Log("[netease] migrated plaintext cookie to DPAPI session");
    } else {
      Log("[netease] session save failed, keeping plaintext cookie");
    }
    Log("[netease] cookie loaded from legacy file");
    return true;
  }
  if (error) *error = "no cookie file with MUSIC_U";
  return false;
}

bool NeteaseClient::PostWeApi(const std::string& path,
                              const std::string& json,
                              std::string* response_body,
                              std::string* error,
                              bool allow_cache) const {
  const std::string auth_cookie = cookie();
  const int ttl_seconds = allow_cache ? CacheTtlSeconds(path) : 0;
  const std::wstring cache_file =
      ttl_seconds > 0 ? CachePathFor(path, json, auth_cookie)
                      : std::wstring();
  if (ttl_seconds > 0 && ReadCache(cache_file, ttl_seconds, response_body)) {
    LogDebug("[cache] hit %s ttl=%d", path.c_str(), ttl_seconds);
    return true;
  }

  std::string body;
  if (!WeApiBody(json, &body, error)) return false;
  std::vector<HttpHeader> headers = {
      {L"Content-Type", L"application/x-www-form-urlencoded"},
      {L"Referer", L"https://music.163.com/"},
      {L"User-Agent", kUserAgent},
  };
  if (!auth_cookie.empty()) {
    headers.emplace_back(L"Cookie", Utf8ToWide(auth_cookie));
  }
  HttpResponse response;
  if (!HttpRequest(L"POST", BuildUrl(path), headers, body, &response, error)) {
    return false;
  }
  if (response.status != 200) {
    if (error) {
      char text[96];
      std::snprintf(text, sizeof(text), "HTTP %lu from %s", response.status,
                    path.c_str());
      *error = text;
    }
    return false;
  }
  *response_body = std::move(response.body);
  if (ttl_seconds > 0 && CacheableResponse(*response_body)) {
    WriteCache(cache_file, *response_body);
    LogDebug("[cache] store %s ttl=%d", path.c_str(), ttl_seconds);
  }
  return true;
}

bool NeteaseClient::ResolveUrlV1(long long song_id, const std::string& level,
                                 ResolvedUrl* result,
                                 std::string* error) const {
  if (!result) return false;
  *result = ResolvedUrl();
  result->code = -1;

  {
    auto settings = config::Current();
    urlcache::Entry cached;
    if (urlcache::Lookup(
            song_id, level, settings->url_cache_ttl_seconds,
            static_cast<std::size_t>(settings->url_cache_entries), &cached)) {
      result->url = std::move(cached.url);
      result->level = std::move(cached.level);
      result->bitrate = cached.bitrate;
      result->size = cached.size;
      result->type = std::move(cached.type);
      result->code = cached.code;
      LogDebug("[resolve] hit id=%lld level=%s", song_id, level.c_str());
      return true;
    }
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  char ids[64];
  std::snprintf(ids, sizeof(ids), "[%lld]", song_id);
  cJSON_AddStringToObject(root, "ids", ids);
  cJSON_AddStringToObject(root, "level", level.c_str());
  cJSON_AddStringToObject(root, "encodeType",
                          level == "lossless" || level == "hires" ? "flac"
                                                                  : "mp3");
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool encoded = json && WeApiBody(json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!encoded) return false;

  std::vector<HttpHeader> headers = {
      {L"Content-Type", L"application/x-www-form-urlencoded"},
      {L"Referer", L"https://music.163.com/"},
      {L"User-Agent", kUserAgent},
  };
  const std::string auth_cookie = cookie();
  if (!auth_cookie.empty()) {
    headers.emplace_back(L"Cookie", Utf8ToWide(auth_cookie));
  }
  HttpResponse response;
  if (!HttpRequest(L"POST",
                   BuildUrl("/weapi/song/enhance/player/url/v1"), headers,
                   body, &response, error)) {
    return false;
  }
  if (response.status != 200) {
    if (error) {
      char text[96];
      std::snprintf(text, sizeof(text), "HTTP %lu from player/url/v1",
                    response.status);
      *error = text;
    }
    return false;
  }
  cJSON* parsed = cJSON_ParseWithLength(response.body.data(),
                                        response.body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from player/url/v1";
    return false;
  }
  cJSON* data = cJSON_GetObjectItemCaseSensitive(parsed, "data");
  cJSON* first = cJSON_IsArray(data) ? cJSON_GetArrayItem(data, 0) : nullptr;
  if (!cJSON_IsObject(first)) {
    result->code =
        static_cast<int>(JsonInt64(parsed, "code"));
    cJSON_Delete(parsed);
    if (error) *error = "empty data";
    return false;
  }
  result->url = JsonString(first, "url");
  result->level = JsonString(first, "level");
  result->bitrate = static_cast<int>(JsonInt64(first, "br"));
  result->size = JsonInt64(first, "size");
  result->type = JsonString(first, "type");
  result->code = static_cast<int>(JsonInt64(first, "code"));
  if (result->url.empty()) {
    result->reason =
        cJSON_GetObjectItemCaseSensitive(first, "freeTrialInfo") ? "trial"
                                                                : "unavailable";
    if (result->code == -110) result->reason = "need-login";
    cJSON_Delete(parsed);
    if (error) *error = result->reason;
    return false;
  }
  cJSON_Delete(parsed);

  {
    auto settings = config::Current();
    urlcache::Entry entry;
    entry.url = result->url;
    entry.level = result->level;
    entry.bitrate = result->bitrate;
    entry.size = result->size;
    entry.type = result->type;
    entry.code = result->code;
    urlcache::Store(song_id, level, settings->url_cache_ttl_seconds,
                    static_cast<std::size_t>(settings->url_cache_entries),
                    entry);
    LogDebug("[resolve] miss id=%lld level=%s", song_id, level.c_str());
  }
  return true;
}

bool NeteaseClient::SongDetail(long long song_id, SongInfo* result,
                               std::string* error) const {
  if (!result) return false;
  *result = SongInfo();
  result->id = song_id;

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON* list = cJSON_CreateArray();
  cJSON* item = cJSON_CreateObject();
  cJSON_AddNumberToObject(item, "id", static_cast<double>(song_id));
  cJSON_AddItemToArray(list, item);
  char* c_json = cJSON_PrintUnformatted(list);
  cJSON_Delete(list);
  cJSON_AddStringToObject(root, "c", c_json ? c_json : "[]");
  if (c_json) cJSON_free(c_json);
  char ids[64];
  std::snprintf(ids, sizeof(ids), "[%lld]", song_id);
  cJSON_AddStringToObject(root, "ids", ids);
  char* json = cJSON_PrintUnformatted(root);
  std::string response_body;
  bool ok = json && PostWeApi("/weapi/v3/song/detail", json, &response_body,
                             error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed =
      cJSON_ParseWithLength(response_body.data(), response_body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from song/detail";
    return false;
  }
  cJSON* songs = cJSON_GetObjectItemCaseSensitive(parsed, "songs");
  cJSON* song = cJSON_IsArray(songs) ? cJSON_GetArrayItem(songs, 0) : nullptr;
  if (!cJSON_IsObject(song)) {
    cJSON_Delete(parsed);
    if (error) *error = "song not found";
    return false;
  }
  FillSong(song, result);
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::RawWeApi(const std::string& path, const std::string& json,
                             std::string* body, std::string* error) const {
  if (!body) return false;
  body->clear();
  return PostWeApi(path, json, body, error, /*allow_cache=*/false);
}

bool NeteaseClient::Lyric(long long song_id, std::string* lrc,
                          std::string* tlyric, std::string* yrc,
                          std::string* ytlyric, bool* nolyric,
                          std::string* error) const {
  if (lrc) lrc->clear();
  if (tlyric) tlyric->clear();
  if (yrc) yrc->clear();
  if (ytlyric) ytlyric->clear();
  if (nolyric) *nolyric = false;
  if (song_id <= 0) {
    if (error) *error = "invalid song id";
    return false;
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "id", static_cast<double>(song_id));
  cJSON_AddNumberToObject(root, "lv", -1);
  cJSON_AddNumberToObject(root, "kv", -1);
  cJSON_AddNumberToObject(root, "tv", -1);
  cJSON_AddNumberToObject(root, "yv", -1);
  cJSON_AddNumberToObject(root, "ytv", -1);
  cJSON_AddNumberToObject(root, "yrv", -1);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  const bool ok =
      json && PostWeApi(
                  "/weapi/song/lyric?lv=-1&kv=-1&tv=-1&yv=-1&ytv=-1&yrv=-1",
                  json, &body, error, /*allow_cache=*/true);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from song/lyric";
    return false;
  }
  const int code = static_cast<int>(JsonInt64(parsed, "code"));
  if (code != 0 && code != 200) {
    if (error) *error = "song/lyric code " + std::to_string(code);
    cJSON_Delete(parsed);
    return false;
  }

  std::string lrc_text;
  std::string tlyric_text;
  std::string yrc_text;
  std::string ytlyric_text;
  cJSON* lrc_object = cJSON_GetObjectItemCaseSensitive(parsed, "lrc");
  cJSON* lrc_value =
      lrc_object ? cJSON_GetObjectItemCaseSensitive(lrc_object, "lyric")
                 : nullptr;
  if (cJSON_IsString(lrc_value)) lrc_text = lrc_value->valuestring;

  cJSON* tlyric_object = cJSON_GetObjectItemCaseSensitive(parsed, "tlyric");
  cJSON* tlyric_value =
      tlyric_object
          ? cJSON_GetObjectItemCaseSensitive(tlyric_object, "lyric")
          : nullptr;
  if (cJSON_IsString(tlyric_value)) tlyric_text = tlyric_value->valuestring;

  cJSON* yrc_object = cJSON_GetObjectItemCaseSensitive(parsed, "yrc");
  cJSON* yrc_value =
      yrc_object ? cJSON_GetObjectItemCaseSensitive(yrc_object, "yrc")
                 : nullptr;
  if (cJSON_IsString(yrc_value)) yrc_text = yrc_value->valuestring;

  cJSON* ytlyric_object =
      cJSON_GetObjectItemCaseSensitive(parsed, "ytlyric");
  cJSON* ytlyric_value =
      ytlyric_object
          ? cJSON_GetObjectItemCaseSensitive(ytlyric_object, "lyric")
          : nullptr;
  if (cJSON_IsString(ytlyric_value)) {
    ytlyric_text = ytlyric_value->valuestring;
  }

  bool no_lyric = lrc_text.empty();
  cJSON* nolyric_value = cJSON_GetObjectItemCaseSensitive(parsed, "nolyric");
  cJSON* uncollected_value =
      cJSON_GetObjectItemCaseSensitive(parsed, "uncollected");
  if (cJSON_IsTrue(nolyric_value) || cJSON_IsTrue(uncollected_value)) {
    no_lyric = true;
  }

  if (lrc) *lrc = std::move(lrc_text);
  if (tlyric) *tlyric = std::move(tlyric_text);
  if (yrc) *yrc = std::move(yrc_text);
  if (ytlyric) *ytlyric = std::move(ytlyric_text);
  if (nolyric) *nolyric = no_lyric;
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::Account(AccountInfo* result, std::string* error) const {
  if (!result) return false;
  *result = AccountInfo();
  std::string body;
  if (!PostWeApi("/weapi/w/nuser/account/get", "{\"csrf_token\":\"\"}", &body,
                 error)) {
    return false;
  }
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from account/get";
    return false;
  }
  cJSON* profile = cJSON_GetObjectItemCaseSensitive(parsed, "profile");
  const auto state = ClassifyAccount(parsed);
  if (state == AccountState::Unknown) {
    cJSON_Delete(parsed);
    if (error) *error = "unexpected response from account/get";
    return false;
  }
  if (state == AccountState::SignedIn) {
    result->logged_in = true;
    result->nickname = JsonString(profile, "nickname");
    result->user_id = JsonInt64(profile, "userId");
    result->vip = static_cast<int>(JsonInt64(profile, "vipType"));
    result->level = static_cast<int>(JsonInt64(profile, "level"));
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::Playlists(long long user_id,
                              std::vector<PlaylistInfo>* result,
                              std::string* error, bool allow_cache) const {
  if (!result || user_id <= 0) {
    if (error) *error = "invalid user id";
    return false;
  }
  result->clear();
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "uid", static_cast<double>(user_id));
  cJSON_AddNumberToObject(root, "limit", 1000);
  cJSON_AddNumberToObject(root, "offset", 0);
  cJSON_AddBoolToObject(root, "includeVideo", 1);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/user/playlist", json, &body, error,
                              allow_cache);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from user/playlist";
    return false;
  }
  cJSON* playlists = cJSON_GetObjectItemCaseSensitive(parsed, "playlist");
  cJSON* item = nullptr;
  if (cJSON_IsArray(playlists)) {
    cJSON_ArrayForEach(item, playlists) {
      if (!cJSON_IsObject(item)) continue;
      PlaylistInfo playlist;
      playlist.id = JsonInt64(item, "id");
      playlist.name = JsonString(item, "name");
      playlist.cover_url = JsonString(item, "coverImgUrl");
      playlist.creator_id = JsonInt64(item, "userId");
      playlist.track_count = static_cast<int>(JsonInt64(item, "trackCount"));
      playlist.special_type = static_cast<int>(JsonInt64(item, "specialType"));
      // `subscribed` 是音乐平台区分「我收藏的歌单」与「我创建的歌单」的权威字段。
      // 老响应可能缺该字段，此时退化为比较 creator.userId。
      cJSON* subscribed =
          cJSON_GetObjectItemCaseSensitive(item, "subscribed");
      if (cJSON_IsBool(subscribed)) {
        playlist.subscribed = cJSON_IsTrue(subscribed) != 0;
      } else if (playlist.creator_id > 0 && user_id > 0) {
        playlist.subscribed = playlist.creator_id != user_id;
      }
      if (playlist.id > 0) result->push_back(std::move(playlist));
    }
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::SongsDetail(const std::vector<long long>& song_ids,
                                std::vector<SongInfo>* result,
                                std::string* error) const {
  if (!result) return false;
  result->clear();
  constexpr size_t kBatchSize = 500;
  for (size_t offset = 0; offset < song_ids.size(); offset += kBatchSize) {
    size_t end = std::min(offset + kBatchSize, song_ids.size());
    cJSON* root = cJSON_CreateObject();
    cJSON* c = cJSON_CreateArray();
    std::string ids_json = "[";
    if (!root || !c) {
      if (c) cJSON_Delete(c);
      if (root) cJSON_Delete(root);
      return false;
    }
    for (size_t i = offset; i < end; ++i) {
      cJSON* entry = cJSON_CreateObject();
      if (!entry) continue;
      cJSON_AddNumberToObject(entry, "id", static_cast<double>(song_ids[i]));
      cJSON_AddItemToArray(c, entry);
      if (ids_json.size() > 1) ids_json += ",";
      ids_json += std::to_string(song_ids[i]);
    }
    ids_json += "]";
    char* c_text = cJSON_PrintUnformatted(c);
    cJSON_Delete(c);
    cJSON_AddStringToObject(root, "c", c_text ? c_text : "[]");
    if (c_text) cJSON_free(c_text);
    cJSON_AddStringToObject(root, "ids", ids_json.c_str());
    cJSON_AddStringToObject(root, "csrf_token", "");
    char* json = cJSON_PrintUnformatted(root);
    std::string body;
    bool ok = json && PostWeApi("/weapi/v3/song/detail", json, &body, error);
    if (json) cJSON_free(json);
    cJSON_Delete(root);
    if (!ok) return false;

    cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
    if (!parsed) {
      if (error) *error = "invalid JSON from song/detail";
      return false;
    }
    std::map<long long, SongInfo> by_id;
    cJSON* songs = cJSON_GetObjectItemCaseSensitive(parsed, "songs");
    cJSON* song = nullptr;
    if (cJSON_IsArray(songs)) {
      cJSON_ArrayForEach(song, songs) {
        SongInfo info;
        FillSong(song, &info);
        if (info.id > 0) by_id[info.id] = std::move(info);
      }
    }
    cJSON_Delete(parsed);
    for (size_t i = offset; i < end; ++i) {
      auto found = by_id.find(song_ids[i]);
      if (found != by_id.end()) result->push_back(std::move(found->second));
    }
  }
  return true;
}

bool NeteaseClient::PlaylistDetail(long long playlist_id,
                                   std::vector<SongInfo>* result,
                                   std::string* error,
                                   bool allow_cache) const {
  if (!result || playlist_id <= 0) {
    if (error) *error = "invalid playlist id";
    return false;
  }
  result->clear();
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "id", static_cast<double>(playlist_id));
  cJSON_AddNumberToObject(root, "n", 100000);
  cJSON_AddNumberToObject(root, "s", 8);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/v6/playlist/detail", json, &body, error,
                              allow_cache);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from playlist/detail";
    return false;
  }
  cJSON* playlist = cJSON_GetObjectItemCaseSensitive(parsed, "playlist");
  cJSON* track_ids =
      cJSON_IsObject(playlist)
          ? cJSON_GetObjectItemCaseSensitive(playlist, "trackIds")
          : nullptr;
  std::vector<long long> ids;
  cJSON* track_id = nullptr;
  if (cJSON_IsArray(track_ids)) {
    cJSON_ArrayForEach(track_id, track_ids) {
      long long id = JsonInt64(track_id, "id");
      if (id > 0) ids.push_back(id);
    }
  }
  cJSON_Delete(parsed);
  if (!ids.empty()) {
    return SongsDetail(ids, result, error);
  }

  parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from playlist/detail";
    return false;
  }
  playlist = cJSON_GetObjectItemCaseSensitive(parsed, "playlist");
  cJSON* tracks =
      cJSON_IsObject(playlist)
          ? cJSON_GetObjectItemCaseSensitive(playlist, "tracks")
          : nullptr;
  cJSON* track = nullptr;
  if (cJSON_IsArray(tracks)) {
    cJSON_ArrayForEach(track, tracks) {
      if (!cJSON_IsObject(track)) continue;
      SongInfo song;
      FillSong(track, &song);
      if (song.id > 0) result->push_back(std::move(song));
    }
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::LikedPlaylistId(long long* result,
                                    std::string* error) const {
  if (!result) return false;
  *result = 0;
  AccountInfo account;
  if (!Account(&account, error) || !account.logged_in) {
    if (error && error->empty()) *error = "not logged in";
    return false;
  }
  std::vector<PlaylistInfo> playlists;
  if (!Playlists(account.user_id, &playlists, error)) return false;
  long long liked_id = 0;
  for (const PlaylistInfo& playlist : playlists) {
    if (playlist.special_type == 5) {
      liked_id = playlist.id;
      break;
    }
  }
  if (!liked_id) {
    for (const PlaylistInfo& playlist : playlists) {
      if (playlist.name.find("喜欢") != std::string::npos) {
        liked_id = playlist.id;
        break;
      }
    }
  }
  if (!liked_id) {
    if (error) *error = "liked playlist not found";
    return false;
  }
  *result = liked_id;
  return true;
}

bool NeteaseClient::LikedSongs(std::vector<SongInfo>* result,
                               std::string* error) const {
  if (!result) return false;
  long long liked_id = 0;
  if (!LikedPlaylistId(&liked_id, error)) return false;
  return PlaylistDetail(liked_id, result, error, /*allow_cache=*/false);
}

bool NeteaseClient::LikedTrackIds(std::vector<long long>* result,
                                  std::string* error) const {
  if (!result) return false;
  result->clear();
  long long liked_id = 0;
  if (!LikedPlaylistId(&liked_id, error)) return false;

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "id", static_cast<double>(liked_id));
  cJSON_AddNumberToObject(root, "n", 100000);
  cJSON_AddNumberToObject(root, "s", 8);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/v6/playlist/detail", json, &body, error,
                              /*allow_cache=*/false);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from playlist/detail";
    return false;
  }
  cJSON* playlist = cJSON_GetObjectItemCaseSensitive(parsed, "playlist");
  cJSON* track_ids =
      cJSON_IsObject(playlist)
          ? cJSON_GetObjectItemCaseSensitive(playlist, "trackIds")
          : nullptr;
  bool have_track_ids = false;
  cJSON* track_id = nullptr;
  if (cJSON_IsArray(track_ids)) {
    have_track_ids = true;
    cJSON_ArrayForEach(track_id, track_ids) {
      const long long id = JsonInt64(track_id, "id");
      if (id > 0) result->push_back(id);
    }
  }
  cJSON_Delete(parsed);
  if (!have_track_ids) {
    if (error) *error = "liked playlist has no trackIds";
    return false;
  }
  return true;
}

bool NeteaseClient::RecentSongs(std::vector<SongInfo>* result,
                                std::string* error,
                                bool last_week) const {
  if (!result) return false;
  result->clear();
  AccountInfo account;
  if (!Account(&account, error) || !account.logged_in) {
    if (error && error->empty()) *error = "not logged in";
    return false;
  }

  // 真正的「最近播放」：按时间倒序的播放记录，不是听歌排行。
  {
    cJSON* root = cJSON_CreateObject();
    if (!root) return false;
    cJSON_AddNumberToObject(root, "limit", 100);
    cJSON_AddStringToObject(root, "csrf_token", "");
    char* json = cJSON_PrintUnformatted(root);
    std::string body;
    bool ok = json && PostWeApi("/weapi/play-record/song/list", json, &body,
                                error);
    if (json) cJSON_free(json);
    cJSON_Delete(root);
    if (ok) {
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      if (parsed) {
        cJSON* data = cJSON_GetObjectItemCaseSensitive(parsed, "data");
        cJSON* list = nullptr;
        if (cJSON_IsObject(data)) {
          list = cJSON_GetObjectItemCaseSensitive(data, "list");
        }
        if (!cJSON_IsArray(list)) {
          list = cJSON_GetObjectItemCaseSensitive(parsed, "list");
        }
        if (!cJSON_IsArray(list) && cJSON_IsArray(data)) list = data;
        std::vector<std::pair<long long, SongInfo>> recent;
        cJSON* item = nullptr;
        if (cJSON_IsArray(list)) {
          cJSON_ArrayForEach(item, list) {
            cJSON* type =
                cJSON_GetObjectItemCaseSensitive(item, "resourceType");
            if (cJSON_IsString(type) && type->valuestring &&
                std::string(type->valuestring) != "SONG") {
              continue;
            }
            cJSON* song = cJSON_GetObjectItemCaseSensitive(item, "song");
            if (!cJSON_IsObject(song)) {
              song = cJSON_GetObjectItemCaseSensitive(item, "songInfo");
            }
            if (!cJSON_IsObject(song)) {
              song = cJSON_GetObjectItemCaseSensitive(item, "resource");
            }
            if (!cJSON_IsObject(song)) {
              song = cJSON_GetObjectItemCaseSensitive(item, "data");
            }
            if (!cJSON_IsObject(song) &&
                cJSON_GetObjectItemCaseSensitive(item, "name")) {
              song = item;
            }
            if (!cJSON_IsObject(song)) continue;
            SongInfo info;
            FillSong(song, &info);
            if (info.id > 0) {
              recent.emplace_back(JsonInt64(item, "playTime"), std::move(info));
            }
          }
        }
        // playTime 是毫秒时间戳；按时间倒序，避免依赖服务端顺序。
        std::stable_sort(recent.begin(), recent.end(),
                         [](const auto& a, const auto& b) {
                           return a.first > b.first;
                         });
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now()
                                    .time_since_epoch())
                                .count();
        const long long week_ago_ms = now_ms - 7LL * 24 * 60 * 60 * 1000;
        for (auto& entry : recent) {
          if (last_week && (entry.first < week_ago_ms || entry.first > now_ms)) {
            continue;
          }
          result->push_back(std::move(entry.second));
        }
        cJSON_Delete(parsed);
        if (!result->empty()) {
          Log("[netease] recent source=play-record week=%d count=%zu",
              last_week ? 1 : 0, result->size());
          return true;
        }
        if (last_week) {
          cJSON_Delete(parsed);
          Log("[netease] recent source=play-record week=1 count=0");
          return true;
        }
      }
      Log("[netease] recent play-record empty raw=%.400s", body.c_str());
    }
    result->clear();
  }

  // 周视图必须使用带 playTime 的真实播放记录；周排行不能代表最近播放顺序。
  if (last_week) return true;

  // 回退：近 7 天听歌排行（按播放次数，并非时间顺序）。
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "uid", static_cast<double>(account.user_id));
  cJSON_AddNumberToObject(root, "type", 0);
  cJSON_AddNumberToObject(root, "limit", 100);
  cJSON_AddNumberToObject(root, "offset", 0);
  cJSON_AddBoolToObject(root, "total", 1);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/v1/play/record", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from play/record";
    return false;
  }
  cJSON* list = cJSON_GetObjectItemCaseSensitive(parsed, "weekData");
  if (!cJSON_IsArray(list)) {
    list = cJSON_GetObjectItemCaseSensitive(parsed, "allData");
  }
  cJSON* item = nullptr;
  if (cJSON_IsArray(list)) {
    cJSON_ArrayForEach(item, list) {
      cJSON* song = cJSON_GetObjectItemCaseSensitive(item, "song");
      if (!cJSON_IsObject(song)) continue;
      SongInfo info;
      FillSong(song, &info);
      if (info.id > 0) result->push_back(std::move(info));
    }
  }
  Log("[netease] recent source=week-ranking count=%zu", result->size());
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::DailySongs(std::vector<SongInfo>* result,
                               std::string* error) const {
  if (!result) return false;
  result->clear();
  AccountInfo account;
  if (!Account(&account, error) || !account.logged_in) {
    if (error && error->empty()) *error = "not logged in";
    return false;
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  // 每日推荐按天变化，不能走 5 分钟通用缓存。
  bool ok = json && PostWeApi("/weapi/v3/discovery/recommend/songs", json,
                              &body, error, /*allow_cache=*/false);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from recommend/songs";
    return false;
  }
  cJSON* data = cJSON_GetObjectItemCaseSensitive(parsed, "data");
  cJSON* songs =
      cJSON_IsObject(data)
          ? cJSON_GetObjectItemCaseSensitive(data, "dailySongs")
          : nullptr;
  if (!cJSON_IsArray(songs)) {
    cJSON_Delete(parsed);
    if (error) *error = "dailySongs missing in recommend/songs";
    return false;
  }
  cJSON* entry = nullptr;
  cJSON_ArrayForEach(entry, songs) {
    if (!cJSON_IsObject(entry)) continue;
    SongInfo info;
    FillSong(entry, &info);
    if (info.id > 0) result->push_back(std::move(info));
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::FmSongs(std::vector<SongInfo>* result,
                            std::string* error) const {
  if (!result) return false;
  result->clear();
  AccountInfo account;
  if (!Account(&account, error) || !account.logged_in) {
    if (error && error->empty()) *error = "not logged in";
    return false;
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/v1/radio/get", json, &body, error,
                              /*allow_cache=*/false);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from radio/get";
    return false;
  }
  cJSON* data = cJSON_GetObjectItemCaseSensitive(parsed, "data");
  if (!cJSON_IsArray(data)) {
    cJSON_Delete(parsed);
    if (error) *error = "data missing in radio/get";
    return false;
  }
  cJSON* entry = nullptr;
  cJSON_ArrayForEach(entry, data) {
    if (!cJSON_IsObject(entry)) continue;
    // 公开实现返回的是歌曲对象；兼容少数返回 {song:{...}} 的变体。
    cJSON* song = entry;
    if (!cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(entry, "id"))) {
      cJSON* nested = cJSON_GetObjectItemCaseSensitive(entry, "song");
      if (cJSON_IsObject(nested)) song = nested;
    }
    SongInfo info;
    FillSong(song, &info);
    if (info.id > 0) result->push_back(std::move(info));
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::FavoriteAlbums(std::vector<AlbumInfo>* result,
                                   std::string* error) const {
  if (!result) return false;
  result->clear();
  AccountInfo account;
  if (!Account(&account, error) || !account.logged_in) {
    if (error && error->empty()) *error = "not logged in";
    return false;
  }

  constexpr int kPageSize = 100;
  constexpr int kMaxPages = 50;
  long long offset = 0;
  int total = -1;
  std::set<long long> seen;
  for (int page = 0; page < kMaxPages; ++page) {
    cJSON* root = cJSON_CreateObject();
    if (!root) return false;
    cJSON_AddNumberToObject(root, "limit", kPageSize);
    cJSON_AddNumberToObject(root, "offset", static_cast<double>(offset));
    cJSON_AddBoolToObject(root, "total", 1);
    cJSON_AddStringToObject(root, "csrf_token", "");
    char* json = cJSON_PrintUnformatted(root);
    std::string body;
    bool ok = json && PostWeApi("/weapi/album/sublist", json, &body, error);
    if (json) cJSON_free(json);
    cJSON_Delete(root);
    if (!ok) return false;

    cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
    if (!parsed) {
      if (error) *error = "invalid JSON from album/sublist";
      return false;
    }
    cJSON* code = cJSON_GetObjectItemCaseSensitive(parsed, "code");
    if (cJSON_IsNumber(code) && code->valueint != 200) {
      if (error) {
        *error = "album/sublist code " + std::to_string(code->valueint);
      }
      cJSON_Delete(parsed);
      return false;
    }
    cJSON* count = cJSON_GetObjectItemCaseSensitive(parsed, "count");
    if (cJSON_IsNumber(count)) total = count->valueint;
    cJSON* albums = cJSON_GetObjectItemCaseSensitive(parsed, "data");
    if (!cJSON_IsArray(albums)) {
      if (error) *error = "album/sublist missing data";
      cJSON_Delete(parsed);
      return false;
    }
    const int page_count = cJSON_GetArraySize(albums);
    cJSON* item = nullptr;
    cJSON_ArrayForEach(item, albums) {
      if (!cJSON_IsObject(item)) continue;
      AlbumInfo album;
      album.id = JsonInt64(item, "id");
      album.name = JsonString(item, "name");
      album.cover_url = JsonString(item, "picUrl");
      album.size = static_cast<int>(JsonInt64(item, "size"));
      cJSON* artists = cJSON_GetObjectItemCaseSensitive(item, "artists");
      cJSON* artist = nullptr;
      if (cJSON_IsArray(artists)) {
        cJSON_ArrayForEach(artist, artists) {
          std::string name = JsonString(artist, "name");
          if (name.empty()) continue;
          if (!album.artist.empty()) album.artist += "/";
          album.artist += name;
        }
      }
      if (album.id > 0 && seen.insert(album.id).second) {
        result->push_back(std::move(album));
      }
    }
    cJSON* has_more = cJSON_GetObjectItemCaseSensitive(parsed, "hasMore");
    const bool more = cJSON_IsBool(has_more) && cJSON_IsTrue(has_more);
    cJSON_Delete(parsed);
    offset += page_count;
    if (page_count == 0 || !more) break;
    if (total >= 0 && static_cast<long long>(result->size()) >= total) break;
  }
  return true;
}

bool NeteaseClient::AlbumDetail(long long album_id,
                                std::vector<SongInfo>* result,
                                std::string* error) const {
  if (!result || album_id <= 0) {
    if (error) *error = "invalid album id";
    return false;
  }
  result->clear();
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "id", static_cast<double>(album_id));
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  const std::string path = "/weapi/v1/album/" + std::to_string(album_id);
  bool ok = json && PostWeApi(path, json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from album detail";
    return false;
  }
  cJSON* code = cJSON_GetObjectItemCaseSensitive(parsed, "code");
  if (cJSON_IsNumber(code) && code->valueint != 200) {
    if (error) *error = "album detail code " + std::to_string(code->valueint);
    cJSON_Delete(parsed);
    return false;
  }
  cJSON* album = cJSON_GetObjectItemCaseSensitive(parsed, "album");
  const std::string album_name =
      cJSON_IsObject(album) ? JsonString(album, "name") : "";
  std::string cover_url =
      cJSON_IsObject(album) ? JsonString(album, "picUrl") : "";
  cJSON* songs = cJSON_GetObjectItemCaseSensitive(parsed, "songs");
  if (!cJSON_IsArray(songs)) {
    if (error) *error = "album detail missing songs";
    cJSON_Delete(parsed);
    return false;
  }
  cJSON* song = nullptr;
  cJSON_ArrayForEach(song, songs) {
    SongInfo info;
    FillSong(song, &info);
    if (info.album.empty()) info.album = album_name;
    if (info.album_id == 0) info.album_id = album_id;
    if (info.cover_url.empty()) info.cover_url = cover_url;
    if (info.id > 0) result->push_back(std::move(info));
  }
  cJSON_Delete(parsed);
  return true;
}

bool NeteaseClient::SearchSongs(const std::string& query, int offset,
                                int limit, SearchResult* result,
                                std::string* error) const {
  return Search(query, 1, offset, limit, result, error);
}

bool NeteaseClient::Search(const std::string& query, int type, int offset,
                           int limit, SearchResult* result,
                           std::string* error) const {
  if (!result) return false;
  *result = SearchResult();
  std::string text = Trim(query);
  if (text.empty()) {
    if (error) *error = "empty search query";
    return false;
  }
  if (text.size() > 512) {
    if (error) *error = "search query too long";
    return false;
  }
  if (type != 1 && type != 10 && type != 1000) {
    if (error) *error = "unsupported search type";
    return false;
  }
  offset = std::max(0, std::min(offset, 10000));
  limit = std::max(1, std::min(limit, 100));

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "s", text.c_str());
  cJSON_AddNumberToObject(root, "type", type);
  cJSON_AddNumberToObject(root, "limit", limit);
  cJSON_AddNumberToObject(root, "offset", offset);
  cJSON_AddBoolToObject(root, "total", 1);
  cJSON_AddStringToObject(root, "csrf_token", "");
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/cloudsearch/get/web", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from cloudsearch";
    return false;
  }
  cJSON* code = cJSON_GetObjectItemCaseSensitive(parsed, "code");
  if (cJSON_IsNumber(code) && code->valueint != 200) {
    if (error) {
      *error = "cloudsearch code " + std::to_string(code->valueint);
    }
    cJSON_Delete(parsed);
    return false;
  }
  cJSON* search = cJSON_GetObjectItemCaseSensitive(parsed, "result");
  const bool has_result = cJSON_IsObject(search);
  const char* array_name =
      type == 1 ? "songs" : (type == 10 ? "albums" : "playlists");
  const char* count_name = type == 1
                               ? "songCount"
                               : (type == 10 ? "albumCount" : "playlistCount");
  cJSON* array =
      has_result ? cJSON_GetObjectItemCaseSensitive(search, array_name)
                 : nullptr;
  if (!cJSON_IsArray(array)) {
    array = cJSON_GetObjectItemCaseSensitive(parsed, array_name);
  }
  // 音乐平台在“0 条结果”时仍返回 result 对象，但省略 songs 数组。
  // 这不是协议错误，必须落成 200 + 空 tracks，而不是 502。
  if (!cJSON_IsArray(array) && !has_result) {
    if (error) {
      *error = std::string("cloudsearch missing result.") + array_name;
    }
    cJSON_Delete(parsed);
    return false;
  }

  long long total = 0;
  if (cJSON_IsObject(search)) {
    total = JsonInt64(search, count_name);
    if (total <= 0) total = JsonInt64(search, "total");
  }
  if (total <= 0) total = JsonInt64(parsed, count_name);
  const bool total_known = total > 0;
  std::set<long long> seen;
  cJSON* entry = nullptr;
  if (cJSON_IsArray(array)) {
    cJSON_ArrayForEach(entry, array) {
      if (!cJSON_IsObject(entry)) continue;
      if (type == 1) {
        SongInfo info;
        FillSong(entry, &info);
        if (info.id > 0 && seen.insert(info.id).second) {
          result->songs.push_back(std::move(info));
        }
      } else if (type == 10) {
        AlbumInfo info;
        info.id = JsonInt64(entry, "id");
        info.name = JsonString(entry, "name");
        info.cover_url = JsonString(entry, "picUrl");
        if (info.cover_url.empty()) {
          info.cover_url = JsonString(entry, "blurPicUrl");
        }
        info.size = static_cast<int>(JsonInt64(entry, "size"));
        if (info.size <= 0) {
          info.size = static_cast<int>(JsonInt64(entry, "songCount"));
        }
        cJSON* artists = cJSON_GetObjectItemCaseSensitive(entry, "artists");
        if (cJSON_IsArray(artists)) {
          cJSON* artist = nullptr;
          cJSON_ArrayForEach(artist, artists) {
            std::string name = JsonString(artist, "name");
            if (name.empty()) continue;
            if (!info.artist.empty()) info.artist += " / ";
            info.artist += name;
          }
        }
        if (info.artist.empty()) {
          info.artist = JsonString(entry, "artist");
        }
        if (info.id > 0 && seen.insert(info.id).second) {
          result->albums.push_back(std::move(info));
        }
      } else {
        PlaylistInfo info;
        info.id = JsonInt64(entry, "id");
        info.name = JsonString(entry, "name");
        info.cover_url = JsonString(entry, "coverImgUrl");
        info.track_count =
            static_cast<int>(JsonInt64(entry, "trackCount"));
        info.special_type =
            static_cast<int>(JsonInt64(entry, "specialType"));
        cJSON* creator =
            cJSON_GetObjectItemCaseSensitive(entry, "creator");
        if (cJSON_IsObject(creator)) {
          info.creator_name = JsonString(creator, "nickname");
          info.creator_id = JsonInt64(creator, "userId");
          if (info.creator_id <= 0) info.creator_id = JsonInt64(creator, "id");
        }
        if (info.id > 0 && seen.insert(info.id).second) {
          result->playlists.push_back(std::move(info));
        }
      }
    }
  }
  result->total = static_cast<int>(
      std::min<long long>(total, std::numeric_limits<int>::max()));
  const int returned = static_cast<int>(
      type == 1 ? result->songs.size()
                : (type == 10 ? result->albums.size()
                              : result->playlists.size()));
  result->has_more =
      total_known ? offset + returned < result->total : returned >= limit;
  LogDebug("[netease] search type=%d q=%s offset=%d limit=%d returned=%d "
           "total=%d",
           type, text.c_str(), offset, limit, returned, result->total);
  cJSON_Delete(parsed);
  return true;
}

namespace {

std::string CookieValue(const std::string& cookie, const char* name) {
  std::string key = std::string(name) + "=";
  size_t pos = cookie.find(key);
  if (pos == std::string::npos) return {};
  size_t start = pos + key.size();
  size_t end = cookie.find(';', start);
  if (end == std::string::npos) end = cookie.size();
  return cookie.substr(start, end - start);
}

bool CheckWeApiCode(const std::string& body, const char* what,
                    std::string* error) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = std::string("invalid JSON from ") + what;
    return false;
  }
  int code = static_cast<int>(JsonInt64(parsed, "code"));
  cJSON_Delete(parsed);
  if (code != 200) {
    if (error) {
      *error = std::string(what) + " failed, code=" + std::to_string(code) +
               ": " + body.substr(0, 300);
    }
    return false;
  }
  return true;
}

}  // namespace

bool NeteaseClient::SetSongLiked(long long song_id, bool liked,
                                 std::string* error) const {
  if (song_id <= 0) {
    if (error) *error = "invalid song id";
    return false;
  }
  if (cookie().find("MUSIC_U=") == std::string::npos) {
    if (error) *error = "not logged in";
    return false;
  }
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "trackId", std::to_string(song_id).c_str());
  cJSON_AddStringToObject(root, "like", liked ? "true" : "false");
  const std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  const bool ok = json && PostWeApi("/weapi/song/like", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;
  return CheckWeApiCode(body, "song/like", error);
}

bool NeteaseClient::CreatePlaylist(const std::string& name,
                                   long long* playlist_id,
                                   std::string* error) const {
  if (!playlist_id || name.empty()) {
    if (error) *error = "invalid create playlist arguments";
    return false;
  }
  *playlist_id = 0;
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "name", name.c_str());
  cJSON_AddStringToObject(root, "privacy", "0");
  cJSON_AddStringToObject(root, "type", "NORMAL");
  std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/playlist/create", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    if (error) *error = "invalid JSON from playlist/create";
    return false;
  }
  cJSON* playlist = cJSON_GetObjectItemCaseSensitive(parsed, "playlist");
  cJSON* id = cJSON_IsObject(playlist)
                  ? cJSON_GetObjectItemCaseSensitive(playlist, "id")
                  : cJSON_GetObjectItemCaseSensitive(parsed, "id");
  if (cJSON_IsNumber(id)) {
    *playlist_id = static_cast<long long>(id->valuedouble);
  }
  cJSON_Delete(parsed);
  if (*playlist_id <= 0) {
    if (error) {
      *error = "playlist/create returned no id: " + body.substr(0, 400);
    }
    return false;
  }
  return true;
}

bool NeteaseClient::RenamePlaylist(long long playlist_id,
                                   const std::string& name,
                                   std::string* error) const {
  if (playlist_id <= 0 || name.empty()) {
    if (error) *error = "invalid rename playlist arguments";
    return false;
  }
  cJSON* inner = cJSON_CreateObject();
  cJSON_AddNumberToObject(inner, "id", static_cast<double>(playlist_id));
  cJSON_AddStringToObject(inner, "name", name.c_str());
  char* inner_json = cJSON_PrintUnformatted(inner);
  cJSON_Delete(inner);
  if (!inner_json) return false;

  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "/api/playlist/update/name", inner_json);
  std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  cJSON_free(inner_json);
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/batch", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;
  return CheckWeApiCode(body, "playlist/update/name", error);
}

bool NeteaseClient::DeletePlaylist(long long playlist_id,
                                   std::string* error) const {
  if (playlist_id <= 0) {
    if (error) *error = "invalid delete playlist arguments";
    return false;
  }
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  std::string ids = "[" + std::to_string(playlist_id) + "]";
  cJSON_AddStringToObject(root, "ids", ids.c_str());
  std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/playlist/remove", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;
  return CheckWeApiCode(body, "playlist/remove", error);
}

bool NeteaseClient::ReorderPlaylists(const std::vector<long long>& ids,
                                     std::string* error) const {
  if (ids.empty()) {
    if (error) *error = "empty playlist order";
    return false;
  }
  std::string list = "[";
  for (size_t i = 0; i < ids.size(); ++i) {
    if (i) list += ',';
    list += std::to_string(ids[i]);
  }
  list += ']';
  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddStringToObject(root, "ids", list.c_str());
  std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok = json && PostWeApi("/weapi/playlist/order/update", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;
  return CheckWeApiCode(body, "playlist/order/update", error);
}

bool NeteaseClient::AddPlaylistTracks(long long playlist_id,
                                      const std::vector<long long>& song_ids,
                                      std::string* error) const {
  if (playlist_id <= 0 || song_ids.empty()) {
    if (error) *error = "invalid add tracks arguments";
    return false;
  }
  cJSON* tracks = cJSON_CreateArray();
  if (!tracks) return false;
  for (long long song_id : song_ids) {
    cJSON* item = cJSON_CreateObject();
    if (!item) continue;
    cJSON_AddNumberToObject(item, "type", 3);
    std::string id = std::to_string(song_id);
    cJSON_AddStringToObject(item, "id", id.c_str());
    cJSON_AddItemToArray(tracks, item);
  }
  char* tracks_json = cJSON_PrintUnformatted(tracks);
  cJSON_Delete(tracks);
  if (!tracks_json) return false;

  cJSON* root = cJSON_CreateObject();
  std::string playlist_text = std::to_string(playlist_id);
  cJSON_AddStringToObject(root, "id", playlist_text.c_str());
  cJSON_AddStringToObject(root, "tracks", tracks_json);
  std::string csrf = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(root, "csrf_token", csrf.c_str());
  cJSON_free(tracks_json);
  char* json = cJSON_PrintUnformatted(root);
  std::string body;
  bool ok =
      json && PostWeApi("/weapi/playlist/track/add", json, &body, error);
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  if (!ok) return false;
  if (CheckWeApiCode(body, "playlist/track/add", nullptr)) return true;

  // 新版接口对部分会话返回 401，回退到旧版 manipulate/tracks。
  std::string track_ids = "[";
  for (size_t i = 0; i < song_ids.size(); ++i) {
    if (i) track_ids += ',';
    track_ids += std::to_string(song_ids[i]);
  }
  track_ids += ']';
  cJSON* legacy = cJSON_CreateObject();
  if (!legacy) return false;
  cJSON_AddStringToObject(legacy, "op", "add");
  cJSON_AddStringToObject(legacy, "pid", playlist_text.c_str());
  cJSON_AddStringToObject(legacy, "trackIds", track_ids.c_str());
  std::string csrf2 = CookieValue(cookie(), "__csrf");
  cJSON_AddStringToObject(legacy, "csrf_token", csrf2.c_str());
  char* legacy_json = cJSON_PrintUnformatted(legacy);
  std::string legacy_body;
  bool legacy_ok = legacy_json &&
                   PostWeApi("/weapi/playlist/manipulate/tracks", legacy_json,
                             &legacy_body, error);
  if (legacy_json) cJSON_free(legacy_json);
  cJSON_Delete(legacy);
  if (!legacy_ok) return false;
  return CheckWeApiCode(legacy_body, "playlist/manipulate/tracks", error);
}

}  // namespace necloud
