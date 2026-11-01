// 歌单写操作测试工具：create / rename / delete / list
// 仅用于本地回归，插件运行时不调用。

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "../netease.h"

namespace {

std::string WideToUtf8(const std::wstring& text) {
  if (text.empty()) return {};
  int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                 static_cast<int>(text.size()), nullptr, 0,
                                 nullptr, nullptr);
  std::string out(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                      out.data(), size, nullptr, nullptr);
  return out;
}

void Usage() {
  std::printf(
      "usage:\n"
      "  playlist_mutate create <name>\n"
      "  playlist_mutate rename <playlistId> <name>\n"
      "  playlist_mutate delete <playlistId>\n"
      "  playlist_mutate swap <playlistIdA> <playlistIdB>\n"
      "  playlist_mutate add <playlistId> <songId,songId,...>\n"
      "  playlist_mutate list\n");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  if (argc < 2) {
    Usage();
    return 2;
  }

  necloud::NeteaseClient client;
  std::string error;
  if (!client.LoadCookie(&error)) {
    std::printf("COOKIE_FAIL %s\n", error.c_str());
    return 1;
  }

  std::wstring command = argv[1];
  if (command == L"create" && argc >= 3) {
    std::string name = WideToUtf8(argv[2]);
    long long id = 0;
    if (!client.CreatePlaylist(name, &id, &error)) {
      std::printf("CREATE_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("CREATE_OK id=%lld name=%s\n", id, name.c_str());
    return 0;
  }
  if (command == L"rename" && argc >= 4) {
    long long id = _wtoi64(argv[2]);
    std::string name = WideToUtf8(argv[3]);
    if (!client.RenamePlaylist(id, name, &error)) {
      std::printf("RENAME_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("RENAME_OK id=%lld name=%s\n", id, name.c_str());
    return 0;
  }
  if (command == L"delete" && argc >= 3) {
    long long id = _wtoi64(argv[2]);
    if (!client.DeletePlaylist(id, &error)) {
      std::printf("DELETE_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("DELETE_OK id=%lld\n", id);
    return 0;
  }
  if (command == L"swap" && argc >= 4) {
    long long a = _wtoi64(argv[2]);
    long long b = _wtoi64(argv[3]);
    necloud::AccountInfo account;
    if (!client.Account(&account, &error)) {
      std::printf("ACCOUNT_FAIL %s\n", error.c_str());
      return 1;
    }
    std::vector<necloud::PlaylistInfo> playlists;
    if (!client.Playlists(account.user_id, &playlists, &error)) {
      std::printf("PLAYLISTS_FAIL %s\n", error.c_str());
      return 1;
    }
    std::vector<long long> ids;
    ids.reserve(playlists.size());
    for (const auto& playlist : playlists) ids.push_back(playlist.id);
    size_t index_a = ids.size();
    size_t index_b = ids.size();
    for (size_t i = 0; i < ids.size(); ++i) {
      if (ids[i] == a) index_a = i;
      if (ids[i] == b) index_b = i;
    }
    if (index_a == ids.size() || index_b == ids.size()) {
      std::printf("SWAP_FAIL playlist not found a=%lld b=%lld\n", a, b);
      return 1;
    }
    std::swap(ids[index_a], ids[index_b]);
    if (!client.ReorderPlaylists(ids, &error)) {
      std::printf("SWAP_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("SWAP_OK indexA=%zu indexB=%zu\n", index_a, index_b);
    return 0;
  }
  if (command == L"list") {
    necloud::AccountInfo account;
    if (!client.Account(&account, &error)) {
      std::printf("ACCOUNT_FAIL %s\n", error.c_str());
      return 1;
    }
    std::vector<necloud::PlaylistInfo> playlists;
    if (!client.Playlists(account.user_id, &playlists, &error)) {
      std::printf("PLAYLISTS_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("PLAYLISTS count=%zu\n", playlists.size());
    for (const auto& playlist : playlists) {
      std::printf("PLAYLIST id=%lld tracks=%d special=%d name=%s\n",
                  playlist.id, playlist.track_count, playlist.special_type,
                  playlist.name.c_str());
    }
    return 0;
  }
  if (command == L"add" && argc >= 4) {
    long long playlist_id = _wtoi64(argv[2]);
    std::vector<long long> song_ids;
    std::wstring list = argv[3];
    size_t start = 0;
    while (start <= list.size()) {
      size_t comma = list.find(L',', start);
      std::wstring piece = list.substr(
          start, comma == std::wstring::npos ? std::wstring::npos
                                             : comma - start);
      if (!piece.empty()) song_ids.push_back(_wtoi64(piece.c_str()));
      if (comma == std::wstring::npos) break;
      start = comma + 1;
    }
    if (!client.AddPlaylistTracks(playlist_id, song_ids, &error)) {
      std::printf("ADD_FAIL %s\n", error.c_str());
      return 1;
    }
    std::printf("ADD_OK playlist=%lld songs=%zu\n", playlist_id,
                song_ids.size());
    return 0;
  }
  Usage();
  return 2;
}
