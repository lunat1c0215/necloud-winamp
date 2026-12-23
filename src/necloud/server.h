#pragma once

#include <winsock2.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "netease.h"
#include "track_cache.h"

namespace necloud {

class HttpServer {
 public:
  explicit HttpServer(NeteaseClient* client) : client_(client) {}
  ~HttpServer();

  bool Start(int preferred_port, std::string* error);
  void Stop();
  int port() const { return port_; }

 private:
  void AcceptLoop();
  void WorkerLoop();
  void ProcessClient(SOCKET client);
  void ConnectionDone();
  void HandleClient(SOCKET client);
  void ServeSong(SOCKET client, long long song_id, const std::string& level,
                 const std::string& range_header, bool head_only);
  // P2：用未下完的 .part 前缀 + CDN 尾部拼出完整响应。true 表示已处理。
  bool ServeSongFromPartial(SOCKET client, long long song_id,
                            const std::string& level,
                            const tracks::Partial& partial,
                            const std::string& range_header, bool head_only);
  void ServePrefetch(SOCKET client, long long song_id,
                     const std::string& level, bool head_only);
  void ServePlaylist(SOCKET client, const std::string& ids,
                     const std::string& playlist_id, bool liked, bool recent,
                     bool recent_week, bool daily, bool fm, bool fm_reset,
                     int fm_count,
                     const std::string& album_id, bool head_only);
  void ServeTracks(SOCKET client, const std::string& playlist_id, bool liked,
                   bool recent, bool recent_week, bool daily,
                   const std::string& album_id, bool force, bool head_only);
  void ServeFm(SOCKET client, int count, bool reset, bool head_only);
  bool CollectFmSongs(int count, std::vector<SongInfo>* songs,
                      std::string* error);
  void ServeSearch(SOCKET client, const std::string& query, int type,
                   int offset, int limit, bool head_only);
  void ServeLikedIds(SOCKET client, bool head_only);
  void ServeLike(SOCKET client, long long song_id, bool liked, bool head_only);
  void ServeCover(SOCKET client, long long song_id, const std::string& cover_url,
                  bool head_only);
  void ServeLyric(SOCKET client, long long song_id, bool head_only);
  void ServeUserPlaylists(SOCKET client, bool force, bool head_only);
  void ServePlaylistAdd(SOCKET client, long long playlist_id,
                        long long song_id, bool head_only);
  void ServeAlbums(SOCKET client, bool head_only);
  void ServeStatus(SOCKET client, bool head_only);
  void ServeAccountRaw(SOCKET client, bool head_only);
  void ServeQualityProbe(SOCKET client, long long song_id, bool head_only);
  void ServeQualityCapabilities(SOCKET client, const std::string& ids,
                                bool head_only);
  void CloseTrackedSockets();
  void UntrackSocket(SOCKET socket);

  NeteaseClient* client_ = nullptr;
  std::atomic<bool> stop_{false};
  std::atomic<SOCKET> listen_socket_{INVALID_SOCKET};
  int port_ = 0;
  std::thread accept_thread_;
  // 已连接（含排队）的客户端数，用于限流。
  std::atomic<int> active_connections_{0};
  std::atomic<bool> stopped_{false};
  int max_connections_ = 16;
  std::deque<SOCKET> pending_clients_;
  std::mutex pending_mutex_;
  std::condition_variable pending_cv_;
  std::vector<std::thread> workers_;
  std::mutex sockets_mutex_;
  std::unordered_set<SOCKET> sockets_;
  // 私人 FM 会话内去重；只在用户重新开始 FM 时清空。
  std::mutex fm_mutex_;
  std::unordered_set<long long> fm_seen_;

  // 音质能力探测结果，10 分钟内复用，避免每次打开设置页都打一轮接口。
  std::mutex caps_mutex_;
  // 预取单飞：同一个 id 不会被两个请求同时下载。
  std::mutex prefetch_mutex_;
  std::set<long long> prefetch_running_;
  long long caps_user_id_ = -1;
  bool caps_valid_ = false;
  unsigned long long caps_expires_ = 0;
  bool caps_logged_in_ = false;
  bool caps_vip_ = false;
  bool caps_music_package_ = false;
  bool caps_hires_ = false;
  std::string caps_vip_expire_;
  long long caps_sample_id_ = 0;
  long long caps_sample_maxbr_ = 0;
  std::string caps_hires_played_;
};

}  // namespace necloud
