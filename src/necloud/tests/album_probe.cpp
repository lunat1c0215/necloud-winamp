#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../crypto.h"
#include "../http_client.h"
#include "../netease.h"
#include "../util.h"
#include "../../third_party/cjson/cJSON.h"

namespace {

bool PostWeApiWithCookie(const std::string& cookie, const std::string& path,
                         const std::string& json, std::string* body,
                         DWORD* status, std::string* error) {
  std::string encoded;
  if (!necloud::WeApiBody(json, &encoded, error)) return false;
  std::vector<necloud::HttpHeader> headers = {
      {L"Content-Type", L"application/x-www-form-urlencoded"},
      {L"Referer", L"https://music.163.com/"},
      {L"User-Agent",
       L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
       L"(KHTML, like Gecko) Chrome/126.0 Safari/537.36"},
  };
  if (!cookie.empty()) headers.emplace_back(L"Cookie", necloud::Utf8ToWide(cookie));
  necloud::HttpResponse response;
  if (!necloud::HttpRequest(L"POST",
                            L"https://music.163.com" + necloud::Utf8ToWide(path),
                            headers, encoded, &response, error)) {
    return false;
  }
  *status = response.status;
  *body = std::move(response.body);
  return true;
}

void PrintNames(const char* label, const std::string& body) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) {
    std::printf("%s PARSE_FAIL\n", label);
    return;
  }
  cJSON* code = cJSON_GetObjectItemCaseSensitive(parsed, "code");
  cJSON* albums = cJSON_GetObjectItemCaseSensitive(parsed, "data");
  cJSON* more = cJSON_GetObjectItemCaseSensitive(parsed, "hasMore");
  std::printf("%s code=%d hasMore=%d array=%d\n", label,
              cJSON_IsNumber(code) ? code->valueint : -999,
              cJSON_IsBool(more) ? (cJSON_IsTrue(more) ? 1 : 0) : -1,
              cJSON_IsArray(albums) ? 1 : 0);
  cJSON* key = nullptr;
  std::printf("  keys:");
  cJSON_ArrayForEach(key, parsed) {
    std::printf(" %s(type=%d,size=%d)", key->string ? key->string : "?",
                key->type, cJSON_GetArraySize(key));
  }
  std::printf("\n");
  if (!cJSON_IsArray(albums)) {
    std::printf("  raw=%.900s\n", body.c_str());
  }
  if (cJSON_IsArray(albums)) {
    cJSON* item = nullptr;
    int i = 0;
    cJSON_ArrayForEach(item, albums) {
      cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
      cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
      cJSON* size = cJSON_GetObjectItemCaseSensitive(item, "size");
      cJSON* pic = cJSON_GetObjectItemCaseSensitive(item, "picUrl");
      std::printf("  [%d] id=%lld size=%d name=%s pic=%s\n", i++,
                  cJSON_IsNumber(id) ? (long long)id->valuedouble : 0,
                  cJSON_IsNumber(size) ? size->valueint : -1,
                  cJSON_IsString(name) ? name->valuestring : "?",
                  cJSON_IsString(pic) ? pic->valuestring : "?");
      if (i >= 5) break;
    }
    std::printf("  total=%d\n", cJSON_GetArraySize(albums));
  }
  cJSON_Delete(parsed);
}

}  // namespace

int main() {
  SetConsoleOutputCP(CP_UTF8);
  necloud::NeteaseClient client;
  std::string error;
  if (!client.LoadCookie(&error)) {
    std::printf("COOKIE_FAIL %s\n", error.c_str());
    return 1;
  }
  const std::string cookie = client.cookie();
  std::printf("COOKIE len=%zu\n", cookie.size());

  std::string body;
  DWORD status = 0;
  if (!PostWeApiWithCookie(cookie, "/weapi/album/sublist",
                           "{\"limit\":25,\"offset\":0,\"total\":true,"
                           "\"csrf_token\":\"\"}",
                           &body, &status, &error)) {
    std::printf("SUBLIST_HTTP_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("SUBLIST status=%lu bytes=%zu\n", status, body.size());
  PrintNames("SUBLIST", body);

  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  cJSON* albums = parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "data")
                         : nullptr;
  cJSON* first = cJSON_IsArray(albums) ? cJSON_GetArrayItem(albums, 0) : nullptr;
  cJSON* id = first ? cJSON_GetObjectItemCaseSensitive(first, "id") : nullptr;
  long long album_id = cJSON_IsNumber(id) ? (long long)id->valuedouble : 0;
  if (parsed) cJSON_Delete(parsed);

  if (album_id > 0) {
    char json[128];
    std::snprintf(json, sizeof(json), "{\"id\":%lld,\"csrf_token\":\"\"}",
                  album_id);
    std::string detail;
    if (!PostWeApiWithCookie(cookie,
                             "/weapi/v1/album/" + std::to_string(album_id), json,
                             &detail, &status, &error)) {
      std::printf("ALBUM_DETAIL_HTTP_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("ALBUM_DETAIL status=%lu bytes=%zu\n", status, detail.size());
    cJSON* d = cJSON_ParseWithLength(detail.data(), detail.size());
    cJSON* code = d ? cJSON_GetObjectItemCaseSensitive(d, "code") : nullptr;
    cJSON* album = d ? cJSON_GetObjectItemCaseSensitive(d, "album") : nullptr;
    cJSON* songs = d ? cJSON_GetObjectItemCaseSensitive(d, "songs") : nullptr;
    cJSON* album_name =
        album ? cJSON_GetObjectItemCaseSensitive(album, "name") : nullptr;
    std::printf("DETAIL code=%d album=%s songs=%d\n",
                cJSON_IsNumber(code) ? code->valueint : -999,
                cJSON_IsString(album_name) ? album_name->valuestring : "?",
                cJSON_IsArray(songs) ? cJSON_GetArraySize(songs) : -1);
    if (d) cJSON_Delete(d);
  }

  std::vector<necloud::AlbumInfo> favorites;
  if (!client.FavoriteAlbums(&favorites, &error)) {
    std::printf("FAVORITE_ALBUMS_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("FAVORITE_ALBUMS count=%zu\n", favorites.size());
  for (size_t i = 0; i < favorites.size() && i < 5; ++i) {
    const auto& album = favorites[i];
    std::printf("  FAV[%zu] id=%lld size=%d artist=%s name=%s\n", i, album.id,
                album.size, album.artist.c_str(), album.name.c_str());
  }
  if (!favorites.empty()) {
    std::vector<necloud::SongInfo> songs;
    if (!client.AlbumDetail(favorites[0].id, &songs, &error)) {
      std::printf("ALBUM_TRACKS_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("ALBUM_TRACKS count=%zu\n", songs.size());
    for (size_t i = 0; i < songs.size() && i < 3; ++i) {
      std::printf("  SONG[%zu] id=%lld artist=%s name=%s album=%s cover=%s\n",
                  i, songs[i].id, songs[i].artist.c_str(),
                  songs[i].name.c_str(), songs[i].album.c_str(),
                  songs[i].cover_url.c_str());
    }
  }
  return 0;
}
