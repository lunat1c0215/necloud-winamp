#pragma once

#include <mutex>
#include <string>
#include <vector>

namespace necloud {

struct SongInfo {
  long long id = 0;
  std::string name;
  std::string artist;
  std::string album;
  long long album_id = 0;
  std::string cover_url;
  int duration_seconds = 0;
  int year = 0;
  int track_number = 0;
};

struct PlaylistInfo {
  long long id = 0;
  std::string name;
  std::string cover_url;
  long long creator_id = 0;
  std::string creator_name;
  int track_count = 0;
  int special_type = 0;
  // true = 收藏（订阅）的歌单；false = 自己创建的歌单。
  bool subscribed = false;
};

struct AlbumInfo {
  long long id = 0;
  std::string name;
  std::string artist;
  std::string cover_url;
  int size = 0;
};

struct ResolvedUrl {
  std::string url;
  std::string level;  // 服务端实际生效的档位（可能低于请求档位）
  int bitrate = 0;
  long long size = 0;
  std::string type;
  int code = -1;
  std::string reason;
};

struct AccountInfo {
  bool logged_in = false;
  std::string nickname;
  long long user_id = 0;
  int vip = 0;
  int level = 0;
};

struct SearchResult {
  std::vector<SongInfo> songs;
  std::vector<AlbumInfo> albums;
  std::vector<PlaylistInfo> playlists;
  int total = 0;
  bool has_more = false;
};

class NeteaseClient {
 public:
  bool SetCookie(const std::string& raw_cookie);
  bool LoadCookie(std::string* error);
  // 返回副本：客户端对象被多个连接线程共享，不能把内部字符串暴露出去。
  std::string cookie() const;

  bool ResolveUrlV1(long long song_id, const std::string& level,
                    ResolvedUrl* result, std::string* error) const;
  bool SongDetail(long long song_id, SongInfo* result, std::string* error) const;
  // 歌词：原文 LRC/翻译 LRC + YRC 词级时间轴；nolyric 同时覆盖纯音乐与无版权歌词。
  bool Lyric(long long song_id, std::string* lrc, std::string* tlyric,
             std::string* yrc, std::string* ytlyric, bool* nolyric,
             std::string* error) const;
  bool Account(AccountInfo* result, std::string* error) const;
  // 调试用：原样返回某个 weapi 端点的响应体，便于确认字段语义。
  bool RawWeApi(const std::string& path, const std::string& json,
                std::string* body, std::string* error) const;
  bool Playlists(long long user_id, std::vector<PlaylistInfo>* result,
                 std::string* error, bool allow_cache = true) const;
  bool PlaylistDetail(long long playlist_id, std::vector<SongInfo>* result,
                      std::string* error, bool allow_cache = true) const;
  bool LikedSongs(std::vector<SongInfo>* result, std::string* error) const;
  // 只取「我喜欢的音乐」的曲目 id，不拉歌曲详情，用于收藏状态预取。
  bool LikedTrackIds(std::vector<long long>* result, std::string* error) const;
  // 收藏 / 取消收藏单曲（红心）。
  bool SetSongLiked(long long song_id, bool liked, std::string* error) const;
  bool RecentSongs(std::vector<SongInfo>* result, std::string* error,
                   bool last_week = false) const;
  // 每日推荐（登录后可用），返回 data.dailySongs。
  bool DailySongs(std::vector<SongInfo>* result, std::string* error) const;
  // 私人 FM，返回 data[]；一次通常只有少量歌曲，由 server 负责凑批与去重。
  bool FmSongs(std::vector<SongInfo>* result, std::string* error) const;
  bool FavoriteAlbums(std::vector<AlbumInfo>* result,
                      std::string* error) const;
  bool AlbumDetail(long long album_id, std::vector<SongInfo>* result,
                   std::string* error) const;
  bool SearchSongs(const std::string& query, int offset, int limit,
                   SearchResult* result, std::string* error) const;
  // type: 1 单曲 / 10 专辑 / 1000 歌单（音乐平台 cloudsearch 类型码）。
  bool Search(const std::string& query, int type, int offset, int limit,
              SearchResult* result, std::string* error) const;
  // 歌单写操作：仅供本地测试/管理工具使用，插件运行时不调用。
  bool CreatePlaylist(const std::string& name, long long* playlist_id,
                      std::string* error) const;
  bool RenamePlaylist(long long playlist_id, const std::string& name,
                      std::string* error) const;
  bool DeletePlaylist(long long playlist_id, std::string* error) const;
  bool ReorderPlaylists(const std::vector<long long>& ids,
                        std::string* error) const;
  bool AddPlaylistTracks(long long playlist_id,
                         const std::vector<long long>& song_ids,
                         std::string* error) const;

 private:
  bool LikedPlaylistId(long long* result, std::string* error) const;
  bool PostWeApi(const std::string& path, const std::string& json,
                 std::string* response_body, std::string* error,
                 bool allow_cache = true) const;
  bool SongsDetail(const std::vector<long long>& song_ids,
                   std::vector<SongInfo>* result, std::string* error) const;

  mutable std::mutex cookie_mutex_;
  std::string cookie_ =
      "os=pc; appver=8.9.70; osver=Microsoft-Windows-10";
};

}  // namespace necloud
