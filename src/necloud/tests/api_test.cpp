#include <cstdio>
#include <string>

#include "../netease.h"

int main() {
  necloud::NeteaseClient client;
  std::string error;
  if (!client.LoadCookie(&error)) {
    std::printf("COOKIE_FAIL %s\n", error.c_str());
    return 1;
  }
  necloud::AccountInfo account;
  if (!client.Account(&account, &error)) {
    std::printf("ACCOUNT_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("ACCOUNT loggedIn=%d user=%lld vip=%d\n",
              account.logged_in ? 1 : 0, account.user_id, account.vip);

  necloud::ResolvedUrl resolved;
  if (!client.ResolveUrlV1(1901371647LL, "exhigh", &resolved, &error)) {
    std::printf("RESOLVE_FAIL %s code=%d reason=%s\n", error.c_str(),
                resolved.code, resolved.reason.c_str());
    return 1;
  }
  std::printf("RESOLVE ok=1 br=%d size=%lld type=%s\n", resolved.bitrate,
              resolved.size, resolved.type.c_str());

  necloud::SongInfo song;
  if (!client.SongDetail(1901371647LL, &song, &error)) {
    std::printf("DETAIL_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("DETAIL %s | %s | %s | %d\n", song.artist.c_str(),
              song.name.c_str(), song.album.c_str(), song.duration_seconds);
  return 0;
}
