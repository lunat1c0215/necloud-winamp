#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../netease.h"

int main() {
  SetConsoleOutputCP(CP_UTF8);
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
  std::printf("ACCOUNT loggedIn=%d user=%lld nickname=%s vip=%d\n",
              account.logged_in ? 1 : 0, account.user_id,
              account.nickname.c_str(), account.vip);

  std::vector<necloud::PlaylistInfo> playlists;
  if (!client.Playlists(account.user_id, &playlists, &error)) {
    std::printf("PLAYLISTS_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("PLAYLISTS count=%zu\n", playlists.size());
  for (size_t i = 0; i < playlists.size() && i < 15; ++i) {
    const auto& playlist = playlists[i];
    std::printf("PLAYLIST %zu id=%lld tracks=%d special=%d name=%s\n", i,
                playlist.id, playlist.track_count, playlist.special_type,
                playlist.name.c_str());
  }

  std::vector<necloud::SongInfo> liked;
  if (!client.LikedSongs(&liked, &error)) {
    std::printf("LIKED_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("LIKED count=%zu\n", liked.size());
  for (size_t i = 0; i < liked.size() && i < 5; ++i) {
    const auto& song = liked[i];
    std::printf("LIKED_SONG %zu id=%lld artist=%s name=%s album=%s\n", i,
                song.id, song.artist.c_str(), song.name.c_str(),
                song.album.c_str());
  }

  std::vector<necloud::SongInfo> recent;
  if (!client.RecentSongs(&recent, &error)) {
    std::printf("RECENT_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("RECENT count=%zu\n", recent.size());
  for (size_t i = 0; i < recent.size() && i < 5; ++i) {
    const auto& song = recent[i];
    std::printf("RECENT_SONG %zu id=%lld artist=%s name=%s\n", i, song.id,
                song.artist.c_str(), song.name.c_str());
  }
  return 0;
}
