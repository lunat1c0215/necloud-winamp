#include "server.h"

#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>

#include "../common/config.h"
#include "../common/url_cache.h"
#include "../third_party/cjson/cJSON.h"
#include "cover_cache.h"
#include "http_client.h"
#include "id3.h"
#include "track_cache.h"
#include "util.h"

#pragma comment(lib, "ws2_32.lib")

namespace necloud {
namespace {

constexpr wchar_t kCdnReferer[] = L"https://music.163.com/";
constexpr wchar_t kCdnUserAgent[] =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    L"(KHTML, like Gecko) Chrome/126.0 Safari/537.36";

std::string Lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool SendAll(SOCKET socket, const void* data, size_t size) {
  const char* cursor = static_cast<const char*>(data);
  while (size > 0) {
    int chunk = static_cast<int>(std::min<size_t>(size, 64 * 1024));
    int sent = send(socket, cursor, chunk, 0);
    if (sent <= 0) return false;
    cursor += sent;
    size -= static_cast<size_t>(sent);
  }
  return true;
}

bool SendString(SOCKET socket, const std::string& text) {
  return SendAll(socket, text.data(), text.size());
}

void SendSimple(SOCKET socket, int status, const std::string& reason,
                const std::string& body, const std::string& content_type,
                bool head_only) {
  char headers[512];
  std::snprintf(headers, sizeof(headers),
                "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                status, reason.c_str(), content_type.c_str(), body.size());
  SendString(socket, headers);
  if (!head_only) SendString(socket, body);
}

std::string QueryParam(const std::string& target, const std::string& key) {
  size_t question = target.find('?');
  if (question == std::string::npos) return std::string();
  std::string query = target.substr(question + 1);
  size_t start = 0;
  while (start <= query.size()) {
    size_t end = query.find('&', start);
    std::string part = query.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    size_t eq = part.find('=');
    if (eq != std::string::npos && part.substr(0, eq) == key) {
      return part.substr(eq + 1);
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return std::string();
}

std::string UrlDecode(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      int high = hex(value[i + 1]);
      int low = hex(value[i + 2]);
      if (high >= 0 && low >= 0) {
        out.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    out.push_back(value[i] == '+' ? ' ' : value[i]);
  }
  return out;
}

bool ParseRange(const std::string& header, unsigned long long total,
                unsigned long long* first, unsigned long long* last,
                bool* has_range) {
  *has_range = false;
  if (header.rfind("bytes=", 0) != 0 || total == 0) return true;
  std::string spec = header.substr(6);
  size_t dash = spec.find('-');
  if (dash == std::string::npos) return false;
  std::string left = Trim(spec.substr(0, dash));
  std::string right = Trim(spec.substr(dash + 1));
  if (left.empty() && right.empty()) return false;
  *has_range = true;
  if (left.empty()) {
    unsigned long long suffix = std::strtoull(right.c_str(), nullptr, 10);
    if (suffix == 0) return false;
    unsigned long long count = std::min(suffix, total);
    *first = total - count;
    *last = total - 1;
    return true;
  }
  *first = std::strtoull(left.c_str(), nullptr, 10);
  *last = right.empty() ? total - 1
                        : std::strtoull(right.c_str(), nullptr, 10);
  if (*first >= total) return false;
  *last = std::min(*last, total - 1);
  return *first <= *last;
}

std::string MimeForType(const std::string& type) {
  return type == "flac" ? "audio/flac" : "audio/mpeg";
}

int ReadPreferredPort() {
  return config::Current()->port;
}

void SavePort(int port) {
  config::SetValue(L"server", L"port", std::to_wstring(port));
}

std::vector<HttpHeader> CdnHeaders(const std::string& cookie) {
  std::vector<HttpHeader> headers = {
      {L"User-Agent", kCdnUserAgent},
      {L"Referer", kCdnReferer},
  };
  if (!cookie.empty()) headers.emplace_back(L"Cookie", Utf8ToWide(cookie));
  return headers;
}

}  // namespace

HttpServer::~HttpServer() { Stop(); }

bool HttpServer::Start(int preferred_port, std::string* error) {
  stop_ = false;
  stopped_ = false;
  WSADATA wsa = {};
  int wsa_result = WSAStartup(MAKEWORD(2, 2), &wsa);
  if (wsa_result != 0) {
    if (error) *error = "WSAStartup failed";
    return false;
  }
  if (preferred_port <= 0) preferred_port = ReadPreferredPort();

  auto try_bind = [&](int port) -> SOCKET {
    SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_handle == INVALID_SOCKET) return INVALID_SOCKET;
    BOOL exclusive = TRUE;
    setsockopt(socket_handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
               reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(socket_handle, reinterpret_cast<sockaddr*>(&address),
             sizeof(address)) == SOCKET_ERROR) {
      closesocket(socket_handle);
      return INVALID_SOCKET;
    }
    return socket_handle;
  };

  listen_socket_ = try_bind(preferred_port);
  if (listen_socket_.load() == INVALID_SOCKET) {
    listen_socket_ = try_bind(0);
  }
  if (listen_socket_.load() == INVALID_SOCKET) {
    if (error) *error = "bind 127.0.0.1 failed: " + Win32ErrorText(WSAGetLastError());
    WSACleanup();
    return false;
  }
  sockaddr_in actual = {};
  int actual_len = sizeof(actual);
  if (getsockname(listen_socket_.load(), reinterpret_cast<sockaddr*>(&actual),
                  &actual_len) == SOCKET_ERROR) {
    if (error) *error = "getsockname failed";
    closesocket(listen_socket_.load());
    listen_socket_ = INVALID_SOCKET;
    WSACleanup();
    return false;
  }
  port_ = ntohs(actual.sin_port);
  if (listen(listen_socket_.load(), SOMAXCONN) == SOCKET_ERROR) {
    if (error) *error = "listen failed: " + Win32ErrorText(WSAGetLastError());
    closesocket(listen_socket_.load());
    listen_socket_ = INVALID_SOCKET;
    WSACleanup();
    return false;
  }
  SavePort(port_);
  max_connections_ = config::Current()->max_conns;
  try {
    workers_.reserve(static_cast<size_t>(max_connections_));
    for (int i = 0; i < max_connections_; ++i) {
      workers_.emplace_back(&HttpServer::WorkerLoop, this);
    }
    accept_thread_ = std::thread(&HttpServer::AcceptLoop, this);
  } catch (const std::exception& e) {
    if (error) *error = std::string("thread pool start failed: ") + e.what();
    stop_ = true;
    stopped_ = true;
    if (listen_socket_.load() != INVALID_SOCKET) {
      closesocket(listen_socket_.load());
      listen_socket_ = INVALID_SOCKET;
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    CloseTrackedSockets();
    pending_cv_.notify_all();
    for (std::thread& worker : workers_) {
      if (worker.joinable()) worker.join();
    }
    workers_.clear();
    WSACleanup();
    return false;
  }
  Log("[server] listening 127.0.0.1:%d max_conns=%d workers=%d", port_,
      max_connections_, max_connections_);
  return true;
}

void HttpServer::Stop() {
  if (stopped_.exchange(true)) return;
  stop_.store(true);
  if (listen_socket_.load() != INVALID_SOCKET) {
    closesocket(listen_socket_.load());
    listen_socket_ = INVALID_SOCKET;
  }
  if (accept_thread_.joinable()) accept_thread_.join();

  // 尚未被 worker 取走的连接由 Stop() 统一回收；正在处理的连接用
  // shutdown 唤醒阻塞中的 recv/send，随后 join，确保 this 不会在
  // worker 仍运行时被析构。
  std::deque<SOCKET> abandoned;
  {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    abandoned.swap(pending_clients_);
  }
  for (SOCKET client : abandoned) {
    UntrackSocket(client);
    shutdown(client, SD_BOTH);
    closesocket(client);
    ConnectionDone();
  }
  CloseTrackedSockets();
  pending_cv_.notify_all();
  for (std::thread& worker : workers_) {
    if (worker.joinable()) worker.join();
  }
  workers_.clear();
  if (active_connections_.load() != 0) {
    LogWarn("[server] connection accounting mismatch: %d",
            active_connections_.load());
  }
  {
    std::lock_guard<std::mutex> lock(sockets_mutex_);
    sockets_.clear();
  }
  WSACleanup();
  Log("[server] stopped");
}

void HttpServer::AcceptLoop() {
  try {
    while (!stop_) {
      const SOCKET listener = listen_socket_.load();
      if (listener == INVALID_SOCKET) break;
      fd_set read_set;
      FD_ZERO(&read_set);
      FD_SET(listener, &read_set);
      timeval timeout = {0, 200000};
      int ready = select(static_cast<int>(listener) + 1, &read_set,
                         nullptr, nullptr, &timeout);
      if (ready <= 0) continue;
      SOCKET client = accept(listener, nullptr, nullptr);
      if (client == INVALID_SOCKET) continue;
      const int current = active_connections_.fetch_add(1) + 1;
      DWORD recv_timeout_ms = 3000;
      setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&recv_timeout_ms),
                 sizeof(recv_timeout_ms));
      DWORD send_timeout_ms = 10000;
      setsockopt(client, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&send_timeout_ms),
                 sizeof(send_timeout_ms));
      if (current > max_connections_) {
        ConnectionDone();
        static std::atomic<unsigned long long> last_limit_log{0};
        const unsigned long long now = GetTickCount64();
        unsigned long long previous = last_limit_log.load();
        if (now - previous >= 5000 &&
            last_limit_log.compare_exchange_strong(previous, now)) {
          LogWarn("[server] connection limit hit (%d), rejecting",
                  max_connections_);
        }
        SendSimple(client, 503, "Service Unavailable", "too many connections",
                   "text/plain; charset=utf-8", false);
        // 超限分支尚未读取请求；直接 close 会让 Windows 对未读数据发
        // RST，客户端可能收不到 503。先半关闭并短超时排空接收缓冲。
        shutdown(client, SD_SEND);
        DWORD drain_timeout = 250;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&drain_timeout),
                   sizeof(drain_timeout));
        char drain[4096];
        while (recv(client, drain, sizeof(drain), 0) > 0) {
        }
        closesocket(client);
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(sockets_mutex_);
        sockets_.insert(client);
      }
      if (stop_) {
        UntrackSocket(client);
        shutdown(client, SD_BOTH);
        closesocket(client);
        ConnectionDone();
        break;
      }
      {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        try {
          pending_clients_.push_back(client);
        } catch (...) {
          UntrackSocket(client);
          shutdown(client, SD_BOTH);
          closesocket(client);
          ConnectionDone();
          LogError("[fault] accept queue allocation failed");
          continue;
        }
      }
      pending_cv_.notify_one();
    }
  } catch (const std::exception& e) {
    LogError("[fault] accept loop: %s", e.what());
    stop_.store(true);
  } catch (...) {
    LogError("[fault] accept loop: unknown");
    stop_.store(true);
  }
}

void HttpServer::WorkerLoop() {
  for (;;) {
    SOCKET client = INVALID_SOCKET;
    {
      std::unique_lock<std::mutex> lock(pending_mutex_);
      pending_cv_.wait(lock, [this] {
        return stop_.load() || !pending_clients_.empty();
      });
      if (pending_clients_.empty()) {
        if (stop_.load()) return;
        continue;
      }
      client = pending_clients_.front();
      pending_clients_.pop_front();
    }
    if (stop_.load()) {
      UntrackSocket(client);
      shutdown(client, SD_BOTH);
      closesocket(client);
      ConnectionDone();
      continue;
    }
    ProcessClient(client);
  }
}

void HttpServer::ProcessClient(SOCKET client) {
  try {
    HandleClient(client);
  } catch (const std::exception& e) {
    LogError("[fault] client handler: %s", e.what());
  } catch (...) {
    LogError("[fault] client handler: unknown");
  }
  // 单一释放点：HandleClient 内部的任何 return 都不再直接 close。
  UntrackSocket(client);
  shutdown(client, SD_BOTH);
  closesocket(client);
  ConnectionDone();
}

void HttpServer::ConnectionDone() {
  active_connections_.fetch_sub(1);
}

void HttpServer::UntrackSocket(SOCKET socket_handle) {
  std::lock_guard<std::mutex> lock(sockets_mutex_);
  sockets_.erase(socket_handle);
}

void HttpServer::CloseTrackedSockets() {
  std::lock_guard<std::mutex> lock(sockets_mutex_);
  for (SOCKET socket_handle : sockets_) {
    shutdown(socket_handle, SD_BOTH);
  }
}

void HttpServer::HandleClient(SOCKET client) {
  std::string request;
  char buffer[4096];
  while (request.size() < 32 * 1024 &&
         request.find("\r\n\r\n") == std::string::npos) {
    int got = recv(client, buffer, sizeof(buffer), 0);
    if (got <= 0) return;
    request.append(buffer, got);
  }
  size_t header_end = request.find("\r\n\r\n");
  if (header_end == std::string::npos) {
    SendSimple(client, 400, "Bad Request", "bad request",
               "text/plain; charset=utf-8", false);
    return;
  }

  std::istringstream lines(request.substr(0, header_end));
  std::string request_line;
  std::getline(lines, request_line);
  if (!request_line.empty() && request_line.back() == '\r') request_line.pop_back();
  std::istringstream first(request_line);
  std::string method;
  std::string target;
  std::string version;
  first >> method >> target >> version;
  if (method != "GET" && method != "HEAD") {
    SendSimple(client, 405, "Method Not Allowed", "GET/HEAD only",
               "text/plain; charset=utf-8", false);
    return;
  }
  bool head_only = method == "HEAD";
  std::map<std::string, std::string> headers;
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    headers[Lower(Trim(line.substr(0, colon)))] = Trim(line.substr(colon + 1));
  }

  size_t question = target.find('?');
  std::string path = target.substr(0, question);
  auto range_it = headers.find("range");
  std::string range_header =
      range_it == headers.end() ? std::string() : range_it->second;

  if (path == "/status") {
    ServeStatus(client, head_only);
  } else if (path == "/api/account/raw") {
    ServeAccountRaw(client, head_only);
  } else if (path == "/api/quality/probe") {
    long long song_id =
        std::atoll(QueryParam(target, "id").c_str());
    if (song_id <= 0) {
      SendSimple(client, 400, "Bad Request", "{\"error\":\"missing id\"}",
                 "application/json; charset=utf-8", head_only);
    } else {
      ServeQualityProbe(client, song_id, head_only);
    }
  } else if (path == "/api/quality/capabilities") {
    ServeQualityCapabilities(client, QueryParam(target, "ids"), head_only);
  } else if (path == "/prefetch") {
    const long long song_id = std::atoll(QueryParam(target, "id").c_str());
    std::string level = QueryParam(target, "level");
    if (level.empty()) {
      level = client_->cookie().find("MUSIC_U=") != std::string::npos
                  ? config::Current()->quality
                  : "standard";
    }
    if (song_id <= 0) {
      SendSimple(client, 400, "Bad Request",
                 "{\"ok\":false,\"error\":\"missing id\"}",
                 "application/json; charset=utf-8", head_only);
    } else {
      ServePrefetch(client, song_id, level, head_only);
    }
  } else if (path == "/api/playlists") {
    ServeUserPlaylists(client, QueryParam(target, "force") == "1", head_only);
  } else if (path == "/api/playlist/add") {
    const long long playlist_id =
        std::atoll(QueryParam(target, "id").c_str());
    const long long song_id =
        std::atoll(QueryParam(target, "song").c_str());
    if (playlist_id <= 0 || song_id <= 0) {
      SendSimple(client, 400, "Bad Request",
                 "{\"ok\":false,\"error\":\"missing id or song\"}",
                 "application/json; charset=utf-8", head_only);
    } else {
      ServePlaylistAdd(client, playlist_id, song_id, head_only);
    }
  } else if (path == "/api/albums") {
    ServeAlbums(client, head_only);
  } else if (path == "/pl.m3u") {
    std::string ids = QueryParam(target, "ids");
    std::string playlist_id = QueryParam(target, "playlist");
    bool liked = QueryParam(target, "liked") == "1";
    bool recent = QueryParam(target, "recent") == "1";
    bool recent_week = QueryParam(target, "week") == "1";
    bool daily = QueryParam(target, "daily") == "1";
    bool fm = QueryParam(target, "fm") == "1";
    bool fm_reset = QueryParam(target, "reset") == "1";
    int fm_count = std::atoi(QueryParam(target, "count").c_str());
    if (fm_count <= 0) fm_count = 8;
    fm_count = std::max(1, std::min(fm_count, 50));
    std::string album_id = QueryParam(target, "album");
    ServePlaylist(client, ids, playlist_id, liked, recent, recent_week, daily,
                  fm, fm_reset, fm_count, album_id, head_only);
  } else if (path == "/api/tracks") {
    std::string playlist_id = QueryParam(target, "playlist");
    bool liked = QueryParam(target, "liked") == "1";
    bool recent = QueryParam(target, "recent") == "1";
    bool recent_week = QueryParam(target, "week") == "1";
    bool daily = QueryParam(target, "daily") == "1";
    std::string album_id = QueryParam(target, "album");
    ServeTracks(client, playlist_id, liked, recent, recent_week, daily, album_id,
                QueryParam(target, "force") == "1", head_only);
  } else if (path == "/api/fm") {
    int count = std::atoi(QueryParam(target, "count").c_str());
    if (count <= 0) count = 8;
    count = std::max(1, std::min(count, 50));
    bool reset = QueryParam(target, "reset") == "1";
    ServeFm(client, count, reset, head_only);
  } else if (path == "/api/search") {
    std::string query = UrlDecode(QueryParam(target, "q"));
    const std::string type_text = QueryParam(target, "type");
    int type = 1;
    if (type_text == "album" || type_text == "10") {
      type = 10;
    } else if (type_text == "playlist" || type_text == "1000") {
      type = 1000;
    }
    std::string limit_text = QueryParam(target, "limit");
    std::string offset_text = QueryParam(target, "offset");
    int limit = limit_text.empty() ? 100 : std::atoi(limit_text.c_str());
    int offset = offset_text.empty() ? 0 : std::atoi(offset_text.c_str());
    ServeSearch(client, query, type, offset, limit, head_only);
  } else if (path == "/api/liked/ids") {
    ServeLikedIds(client, head_only);
  } else if (path == "/api/like") {
    std::string id_text = QueryParam(target, "id");
    char* end = nullptr;
    long long song_id = std::strtoll(id_text.c_str(), &end, 10);
    const std::string like_text = QueryParam(target, "like");
    const bool liked = like_text == "1" || like_text == "true";
    if (end && *end == '\0' && song_id > 0) {
      ServeLike(client, song_id, liked, head_only);
    } else {
      SendSimple(client, 400, "Bad Request", "invalid song id",
                 "text/plain; charset=utf-8", head_only);
    }
  } else if (path == "/api/cover") {
    std::string id_text = QueryParam(target, "id");
    char* end = nullptr;
    long long song_id = std::strtoll(id_text.c_str(), &end, 10);
    if (end && *end == '\0' && song_id > 0) {
      std::string cover_url = UrlDecode(QueryParam(target, "url"));
      ServeCover(client, song_id, cover_url, head_only);
    } else {
      SendSimple(client, 400, "Bad Request", "invalid song id",
                 "text/plain; charset=utf-8", head_only);
    }
  } else if (path == "/api/lyric") {
    std::string id_text = QueryParam(target, "id");
    char* end = nullptr;
    long long song_id = std::strtoll(id_text.c_str(), &end, 10);
    if (end && *end == '\0' && song_id > 0) {
      ServeLyric(client, song_id, head_only);
    } else {
      SendSimple(client, 400, "Bad Request",
                 "{\"ok\":false,\"error\":\"invalid song id\"}",
                 "application/json; charset=utf-8", head_only);
    }
  } else if (path.rfind("/s/", 0) == 0 || path.rfind("/play/", 0) == 0) {
    size_t slash = path.rfind('/');
    std::string name = path.substr(slash + 1);
    size_t dot = name.find('.');
    if (dot != std::string::npos) name.resize(dot);
    char* end = nullptr;
    long long song_id = std::strtoll(name.c_str(), &end, 10);
    if (end && *end == '\0' && song_id > 0) {
      std::string level = QueryParam(target, "level");
      if (level.empty()) {
        level = client_->cookie().find("MUSIC_U=") != std::string::npos
                    ? config::Current()->quality
                    : "standard";
      }
      ServeSong(client, song_id, level, range_header, head_only);
    } else {
      SendSimple(client, 400, "Bad Request", "invalid song id",
                 "text/plain; charset=utf-8", head_only);
    }
  } else if (path == "/" || path == "/help") {
    std::string body =
        "NECloud native source\r\n"
        "GET /s/<songId>.mp3\r\n"
        "GET /pl.m3u?ids=1,2,3\r\n"
        "GET /pl.m3u?playlist=<playlistId>\r\n"
        "GET /pl.m3u?liked=1\r\n"
        "GET /pl.m3u?recent=1\r\n"
        "GET /pl.m3u?daily=1\r\n"
        "GET /pl.m3u?fm=1&count=8\r\n"
        "GET /pl.m3u?album=<albumId>\r\n"
        "GET /api/playlists\r\n"
        "GET /api/albums\r\n"
        "GET /api/tracks?album=<albumId>\r\n"
        "GET /api/tracks?daily=1\r\n"
        "GET /api/fm?count=8\r\n"
        "GET /api/search?q=<query>&limit=100&offset=0\r\n"
        "GET /api/liked/ids\r\n"
        "GET /api/like?id=<songId>&like=1\r\n"
        "GET /api/cover?id=<songId>&url=<coverUrl>\r\n"
        "GET /status\r\n";
    SendSimple(client, 200, "OK", body, "text/plain; charset=utf-8",
               head_only);
  } else {
    SendSimple(client, 404, "Not Found", "not found",
               "text/plain; charset=utf-8", head_only);
  }
}

// P2：把「已下载的前缀」和「CDN 上的剩余部分」拼成一条连续响应。
// 顺序很重要：先确认尾部能拿到 206，再发响应头，避免发了一半接不上。
bool HttpServer::ServeSongFromPartial(SOCKET client, long long song_id,
                                      const std::string& level,
                                      const tracks::Partial& partial,
                                      const std::string& range_header,
                                      bool head_only) {
  std::string error;
  ResolvedUrl resolved;
  if (!client_->ResolveUrlV1(song_id, level, &resolved, &error)) {
    return false;
  }
  unsigned long long file_size =
      resolved.size > 0 ? static_cast<unsigned long long>(resolved.size) : 0;
  if (file_size == 0) {
    HttpStream head;
    if (head.Open(L"HEAD", Utf8ToWide(resolved.url),
                  CdnHeaders(client_->cookie()), &error)) {
      file_size = head.content_length();
    }
  }
  if (file_size == 0 || partial.bytes == 0 || partial.bytes > file_size) {
    return false;
  }

  SongInfo song;
  std::string title = "song " + std::to_string(song_id);
  if (client_->SongDetail(song_id, &song, &error) &&
      (!song.artist.empty() || !song.name.empty())) {
    title = song.artist + " - " + song.name;
  }
  const std::string tag = BuildId3Tag(
      song.name.empty() ? title : song.name, song.artist, song.album);
  const unsigned long long total = file_size + tag.size();

  unsigned long long first = 0;
  unsigned long long last = total - 1;
  bool has_range = false;
  if (!ParseRange(range_header, total, &first, &last, &has_range)) {
    char body[96];
    std::snprintf(body, sizeof(body), "invalid range; total=%llu", total);
    SendSimple(client, 416, "Range Not Satisfiable", body,
               "text/plain; charset=utf-8", head_only);
    return true;
  }
  const unsigned long long file_first =
      first > tag.size() ? first - tag.size() : 0;
  const unsigned long long file_last =
      last >= tag.size() ? last - tag.size() : 0;
  const std::string mime =
      (level == "lossless" || level == "hires") ? "audio/flac" : "audio/mpeg";
  const std::string range_text =
      "bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" +
      std::to_string(total);

  if (head_only) {
    if (!has_range) {
      SendString(client, "HTTP/1.1 200 OK\r\nContent-Type: " + mime +
                             "\r\nContent-Length: " + std::to_string(total) +
                             "\r\nAccept-Ranges: bytes\r\n"
                             "Cache-Control: no-store\r\nConnection: close\r\n\r\n");
    } else {
      SendString(client, "HTTP/1.1 206 Partial Content\r\nContent-Type: " +
                             mime + "\r\nContent-Length: " +
                             std::to_string(last - first + 1) +
                             "\r\nAccept-Ranges: bytes\r\nContent-Range: " +
                             range_text +
                             "\r\nCache-Control: no-store\r\n"
                             "Connection: close\r\n\r\n");
    }
    return true;
  }

  // 从 file_first 开始：先吃 .part，再吃 CDN。
  const unsigned long long prefix_end = partial.bytes;
  unsigned long long cursor = file_first;
  const unsigned long long prefix_stop =
      cursor < prefix_end ? std::min(file_last + 1, prefix_end) : cursor;
  cursor = std::max(cursor, prefix_stop);

  std::unique_ptr<HttpStream> tail;
  if (cursor <= file_last) {
    std::vector<HttpHeader> headers = CdnHeaders(client_->cookie());
    char range[96];
    std::snprintf(range, sizeof(range), "bytes=%llu-%llu", cursor, file_last);
    headers.emplace_back(L"Range", Utf8ToWide(range));
    tail = std::make_unique<HttpStream>();
    if (!tail->Open(L"GET", Utf8ToWide(resolved.url), headers, &error) ||
        tail->status() != 206) {
      LogWarn("[partial] tail open failed id=%lld from=%llu: %s", song_id,
              cursor, error.c_str());
      return false;
    }
  }

  // 尾部已就绪，通知下载端停止，避免同一段字节被下载两次。
  tracks::RequestCancel(song_id, level);

  if (!has_range) {
    SendString(client, "HTTP/1.1 200 OK\r\nContent-Type: " + mime +
                           "\r\nContent-Length: " + std::to_string(total) +
                           "\r\nAccept-Ranges: bytes\r\n"
                           "Cache-Control: no-store\r\nConnection: close\r\n\r\n");
  } else if (!SendString(
                 client, "HTTP/1.1 206 Partial Content\r\nContent-Type: " +
                             mime + "\r\nContent-Length: " +
                             std::to_string(last - first + 1) +
                             "\r\nAccept-Ranges: bytes\r\nContent-Range: " +
                             range_text +
                             "\r\nCache-Control: no-store\r\n"
                             "Connection: close\r\n\r\n")) {
    return true;
  }

  const unsigned long long body_len = last - first + 1;
  unsigned long long sent = 0;
  char buffer[64 * 1024];

  if (first < tag.size()) {
    const unsigned long long tag_end =
        std::min<unsigned long long>(last + 1, tag.size());
    if (!SendAll(client, tag.data() + first, tag_end - first)) return true;
    sent += tag_end - first;
  }

  if (prefix_stop > file_first) {
    HANDLE file = CreateFileW(
        partial.path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      LogWarn("[partial] prefix open failed id=%lld", song_id);
      return true;
    }
    LARGE_INTEGER offset = {};
    offset.QuadPart = static_cast<LONGLONG>(file_first);
    SetFilePointerEx(file, offset, nullptr, FILE_BEGIN);
    unsigned long long remaining = prefix_stop - file_first;
    while (remaining > 0) {
      const DWORD want = static_cast<DWORD>(
          std::min<unsigned long long>(sizeof(buffer), remaining));
      DWORD read = 0;
      if (!ReadFile(file, buffer, want, &read, nullptr) || read == 0) break;
      if (!SendAll(client, buffer, read)) {
        CloseHandle(file);
        return true;
      }
      remaining -= read;
      sent += read;
    }
    CloseHandle(file);
  }

  if (tail) {
    while (sent < body_len) {
      DWORD read = 0;
      if (!tail->Read(buffer, sizeof(buffer), &read, &error) || read == 0) {
        break;
      }
      const unsigned long long room = body_len - sent;
      const DWORD keep =
          static_cast<DWORD>(std::min<unsigned long long>(read, room));
      if (keep == 0) break;
      if (!SendAll(client, buffer, keep)) return true;
      sent += keep;
    }
  }

  if (sent < body_len) {
    LogWarn("[partial] short id=%lld sent=%llu/%llu", song_id, sent, body_len);
  } else {
    LogDebug("[partial] ok id=%lld prefix=%llu bytes=%llu", song_id,
             prefix_stop - file_first, body_len);
  }
  return true;
}

void HttpServer::ServeSong(SOCKET client, long long song_id,
                           const std::string& level,
                           const std::string& range_header, bool head_only) {
#ifdef NECLOUD_FAULT_INJECT
  static std::atomic<bool> injected{false};
  if (!injected.exchange(true)) {
    throw std::runtime_error("injected ServeSong fault");
  }
#endif
  std::string error;
  ResolvedUrl resolved;
  // 命中整曲缓存就不必再解析 CDN 直链：这一步在缓存失效时要 200–400 ms。
  const std::wstring cached_path = tracks::LookupPath(song_id, level);
  if (cached_path.empty()) {
    // P2：下一首还没下完时，先播已下载的部分，尾部从 CDN 续。
    // 最小前缀按「≥2 秒音频」估算：320k ≈ 40 KB/s，无损 ≈ 240 KB/s。
    const unsigned long long min_head =
        (level == "lossless" || level == "hires") ? 512ull * 1024
                                                  : 256ull * 1024;
    tracks::Partial partial;
    if (tracks::LookupPartial(song_id, level, min_head, &partial) &&
        ServeSongFromPartial(client, song_id, level, partial, range_header,
                             head_only)) {
      return;
    }
  }
  if (cached_path.empty() &&
      !client_->ResolveUrlV1(song_id, level, &resolved, &error)) {
    LogWarn("[server] resolve %lld failed: %s", song_id, error.c_str());
    SendSimple(client, 404, "Not Found", "unavailable: " + error,
               "text/plain; charset=utf-8", head_only);
    return;
  }
  SongInfo song;
  std::string title = "song " + std::to_string(song_id);
  if (client_->SongDetail(song_id, &song, &error) &&
      (!song.artist.empty() || !song.name.empty())) {
    title = song.artist + " - " + song.name;
  }
  // Keep the audio response independent from cover networking. Native Album
  // Art resolves covers through /api/cover; range requests never wait on CDN.
  std::string tag = BuildId3Tag(song.name.empty() ? title : song.name,
                                song.artist, song.album);
  unsigned long long file_size =
      resolved.size > 0 ? static_cast<unsigned long long>(resolved.size) : 0;
  if (!cached_path.empty()) {
    file_size = tracks::FileSize(cached_path);
  }
  if (file_size == 0) {
    HttpStream head;
    if (head.Open(L"HEAD", Utf8ToWide(resolved.url),
                  CdnHeaders(client_->cookie()), &error)) {
      file_size = head.content_length();
    }
  }
  if (file_size == 0) {
    SendSimple(client, 502, "Bad Gateway", "upstream has no content-length",
               "text/plain; charset=utf-8", head_only);
    return;
  }
  unsigned long long total = file_size + tag.size();
  unsigned long long first = 0;
  unsigned long long last = total - 1;
  bool has_range = false;
  if (!ParseRange(range_header, total, &first, &last, &has_range)) {
    char body[96];
    std::snprintf(body, sizeof(body), "invalid range; total=%llu", total);
    SendSimple(client, 416, "Range Not Satisfiable", body,
               "text/plain; charset=utf-8", head_only);
    return;
  }
  const std::string mime =
      cached_path.empty()
          ? MimeForType(resolved.type)
          : (level == "lossless" || level == "hires" ? "audio/flac"
                                                     : "audio/mpeg");
  auto send_headers = [&](int status, const char* reason,
                          unsigned long long length,
                          const std::string& content_range) {
    char header[768];
    std::snprintf(header, sizeof(header),
                  "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
                  "Content-Length: %llu\r\nAccept-Ranges: bytes\r\n"
                  "Cache-Control: no-store\r\nConnection: close\r\n%s%s\r\n",
                  status, reason, mime.c_str(), length,
                  content_range.empty() ? "" : "Content-Range: ",
                  content_range.empty() ? "" : (content_range + "\r\n").c_str());
    return SendString(client, header);
  };

  auto upstream = std::make_unique<HttpStream>();
  bool stream_body = false;
  // 这两个在两条分支里都要用，提到外面供流式循环做长度封顶。
  unsigned long long body_first = 0;
  unsigned long long body_last = file_size ? file_size - 1 : 0;
  if (!has_range) {
    if (head_only) {
      SendString(client,
                 "HTTP/1.1 200 OK\r\nContent-Type: " + mime +
                     "\r\nContent-Length: " + std::to_string(total) +
                     "\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n");
      return;
    }
    if (cached_path.empty()) {
      if (!upstream->Open(L"GET", Utf8ToWide(resolved.url),
                         CdnHeaders(client_->cookie()), &error)) {
        SendSimple(client, 502, "Bad Gateway", error,
                   "text/plain; charset=utf-8", head_only);
        return;
      }
      if (upstream->status() != 200 && upstream->status() != 206) {
        char body[96];
        std::snprintf(body, sizeof(body), "CDN HTTP %lu", upstream->status());
        SendSimple(client, 502, "Bad Gateway", body,
                   "text/plain; charset=utf-8", head_only);
        return;
      }
    }
    if (!send_headers(200, "OK", total, "") || !SendString(client, tag)) return;
    stream_body = true;
  } else {
    unsigned long long tag_end = std::min<unsigned long long>(last + 1, tag.size());
    bool need_file = cached_path.empty() && last >= tag.size();
    unsigned long long file_first = first > tag.size() ? first - tag.size() : 0;
    unsigned long long file_last = last >= tag.size() ? last - tag.size() : 0;
    body_first = file_first;
    body_last = file_last;
    char range_text[128];
    std::snprintf(range_text, sizeof(range_text), "bytes %llu-%llu/%llu", first,
                  last, total);
    if (head_only) {
      SendString(client,
                 "HTTP/1.1 206 Partial Content\r\nContent-Type: " + mime +
                     "\r\nContent-Length: " + std::to_string(last - first + 1) +
                     "\r\nAccept-Ranges: bytes\r\nContent-Range: " + range_text +
                     "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
      return;
    }
    if (need_file) {
      std::vector<HttpHeader> headers = CdnHeaders(client_->cookie());
      char range[96];
      std::snprintf(range, sizeof(range), "bytes=%llu-%llu", file_first,
                    file_last);
      headers.emplace_back(L"Range", Utf8ToWide(range));
      if (!upstream->Open(L"GET", Utf8ToWide(resolved.url), headers, &error)) {
        SendSimple(client, 502, "Bad Gateway", error,
                   "text/plain; charset=utf-8", head_only);
        return;
      }
      if (upstream->status() != 206) {
        char body[96];
        std::snprintf(body, sizeof(body), "CDN ignored Range: HTTP %lu",
                      upstream->status());
        SendSimple(client, 502, "Bad Gateway", body,
                   "text/plain; charset=utf-8", head_only);
        return;
      }
    }
    // 缓存命中时不需要上游，但 body 仍要从本地文件发出去。
    stream_body = !head_only;
    if (!send_headers(206, "Partial Content", last - first + 1, range_text)) {
      return;
    }
    if (first < tag.size() && tag_end > first) {
      if (!SendAll(client, tag.data() + first, tag_end - first)) return;
    }
  }

  if (!stream_body) return;
  // 响应头已经声明了确定长度，body 必须严格等长：
  // 多发会破坏 HTTP 分帧，少发会让 Winamp 认为曲目结束并跳到下一首。
  const unsigned long long body_limit =
      body_last >= body_first ? body_last - body_first + 1 : 0;
  unsigned long long sent = 0;
  char buffer[64 * 1024];
  if (!cached_path.empty()) {
    HANDLE file = CreateFileW(
        cached_path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      LogWarn("[stream] cache open failed id=%lld", song_id);
      return;
    }
    LARGE_INTEGER offset = {};
    offset.QuadPart = static_cast<LONGLONG>(body_first);
    SetFilePointerEx(file, offset, nullptr, FILE_BEGIN);
    while (sent < body_limit) {
      const DWORD want =
          static_cast<DWORD>(std::min<unsigned long long>(sizeof(buffer),
                                                          body_limit - sent));
      DWORD read = 0;
      if (!ReadFile(file, buffer, want, &read, nullptr) || read == 0) break;
      if (!SendAll(client, buffer, read)) {
        CloseHandle(file);
        return;
      }
      sent += read;
    }
    CloseHandle(file);
    if (sent < body_limit) {
      LogWarn("[stream] cache short id=%lld sent=%llu/%llu", song_id, sent,
              body_limit);
    }
    return;
  }
  // 上游中途断开时用 Range 续上剩余字节，最多 3 次。
  for (int attempt = 0;; ++attempt) {
    for (;;) {
      DWORD read = 0;
      if (!upstream->Read(buffer, sizeof(buffer), &read, &error)) {
        LogWarn("[stream] read error id=%lld sent=%llu/%llu: %s", song_id, sent,
                body_limit, error.c_str());
        break;
      }
      if (read == 0) break;
      const unsigned long long room = body_limit - sent;
      const DWORD keep =
          static_cast<DWORD>(std::min<unsigned long long>(read, room));
      if (keep == 0) {
        LogWarn("[stream] over-send id=%lld sent=%llu limit=%llu", song_id, sent,
                body_limit);
        return;
      }
      if (!SendAll(client, buffer, keep)) return;
      sent += keep;
    }
    if (sent >= body_limit) break;
    if (attempt >= 3) break;
    std::vector<HttpHeader> headers = CdnHeaders(client_->cookie());
    char range[96];
    std::snprintf(range, sizeof(range), "bytes=%llu-%llu", body_first + sent,
                  body_last);
    headers.emplace_back(L"Range", Utf8ToWide(range));
    auto retry = std::make_unique<HttpStream>();
    if (!retry->Open(L"GET", Utf8ToWide(resolved.url), headers, &error) ||
        retry->status() != 206) {
      LogWarn("[stream] resume failed id=%lld sent=%llu/%llu: %s", song_id, sent,
              body_limit, error.c_str());
      break;
    }
    LogWarn("[stream] resume id=%lld from=%llu try=%d", song_id,
            body_first + sent, attempt + 1);
    upstream = std::move(retry);
  }
  if (sent < body_limit) {
    LogWarn("[stream] short id=%lld sent=%llu/%llu", song_id, sent, body_limit);
  }
}

// 预取整首曲子到本地缓存（栈式 LRU）。命中直接返回，重复请求不会重复下载。
void HttpServer::ServePrefetch(SOCKET client, long long song_id,
                               const std::string& level, bool head_only) {
  auto reply = [&](const char* state, bool cached, unsigned long long bytes,
                   const std::string& error) {
    cJSON* root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddBoolToObject(root, "ok", error.empty() ? 1 : 0);
    cJSON_AddStringToObject(root, "state", state);
    cJSON_AddBoolToObject(root, "cached", cached ? 1 : 0);
    cJSON_AddNumberToObject(root, "bytes", static_cast<double>(bytes));
    cJSON_AddNumberToObject(root, "id", static_cast<double>(song_id));
    cJSON_AddStringToObject(root, "error", error.c_str());
    char* text = cJSON_PrintUnformatted(root);
    std::string out = text ? text : "{}";
    if (text) cJSON_free(text);
    cJSON_Delete(root);
    SendSimple(client, 200, "OK", out, "application/json; charset=utf-8",
               head_only);
  };

  if (!tracks::LookupPath(song_id, level).empty()) {
    reply("cached", true,
          tracks::FileSize(tracks::FinalPath(song_id, level)), "");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(prefetch_mutex_);
    if (!prefetch_running_.insert(song_id).second) {
      reply("running", false, 0, "");
      return;
    }
  }

  std::string error;
  ResolvedUrl resolved;
  unsigned long long written = 0;
  auto finish = [&](const char* state, const std::string& err) {
    {
      std::lock_guard<std::mutex> lock(prefetch_mutex_);
      prefetch_running_.erase(song_id);
    }
    reply(state, false, written, err);
  };

  if (!client_->ResolveUrlV1(song_id, level, &resolved, &error)) {
    LogWarn("[prefetch] resolve %lld failed: %s", song_id, error.c_str());
    finish("failed", error);
    return;
  }
  const std::string actual = resolved.level.empty() ? level : resolved.level;
  // 缓存键用「请求档位」：播放端查询的也是这个值。实际生效档位只用于日志，
  // 否则 hires 被降级成 lossless 时，缓存永远命中不了。
  const std::wstring part = tracks::PartPath(song_id, level);
  const std::wstring final_path = tracks::FinalPath(song_id, level);
  if (part.empty() || final_path.empty()) {
    finish("failed", "cache path unavailable");
    return;
  }

  const ULONGLONG started = GetTickCount64();
  HttpStream upstream;
  if (!upstream.Open(L"GET", Utf8ToWide(resolved.url),
                     CdnHeaders(client_->cookie()), &error)) {
    LogWarn("[prefetch] open %lld failed: %s", song_id, error.c_str());
    finish("failed", error);
    return;
  }
  if (upstream.status() != 200 && upstream.status() != 206) {
    finish("failed", "CDN HTTP " + std::to_string(upstream.status()));
    return;
  }
  tracks::ClearCancel(song_id, level);
  // 允许播放端在下载过程中读取 .part（P2 部分缓存）。
  HANDLE file = CreateFileW(
      part.c_str(), GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    finish("failed", "cannot open cache file");
    return;
  }
  char buffer[64 * 1024];
  bool io_ok = true;
  bool cancelled = false;
  for (;;) {
    if (tracks::IsCancelled(song_id, level)) {
      cancelled = true;
      break;
    }
    DWORD read = 0;
    if (!upstream.Read(buffer, sizeof(buffer), &read, &error) || read == 0) {
      break;
    }
    DWORD wrote = 0;
    if (!WriteFile(file, buffer, read, &wrote, nullptr) || wrote != read) {
      io_ok = false;
      error = "cache write failed";
      break;
    }
    written += read;
  }
  CloseHandle(file);
  if (cancelled) {
    // 播放端已接管这段字节，保留 .part 让它继续读，别在这里删。
    Log("[prefetch] cancelled id=%lld written=%llu", song_id, written);
    finish("cancelled", "");
    return;
  }
  if (!io_ok || written == 0) {
    DeleteFileW(part.c_str());
    finish("failed", error.empty() ? "empty download" : error);
    return;
  }
  if (!tracks::Commit(part, final_path)) {
    finish("failed", "commit failed");
    return;
  }
  tracks::Prune(60000);
  Log("[prefetch] ready id=%lld level=%s bytes=%llu ms=%llu", song_id,
      actual.c_str(), written,
      static_cast<unsigned long long>(GetTickCount64() - started));
  finish("ready", "");
}

void HttpServer::ServeCover(SOCKET client, long long song_id,
                            const std::string& cover_url, bool head_only) {
  CoverBlob cover;
  bool from_cache = false;
  std::string error;
  std::string resolved_cover_url = cover_url;
  if (resolved_cover_url.empty() && !head_only) {
    SongInfo song;
    if (client_->SongDetail(song_id, &song, &error)) {
      resolved_cover_url = song.cover_url;
    }
  }
  if (!GetOrFetchCover(song_id, resolved_cover_url,
                       CdnHeaders(client_->cookie()),
                       &cover, &from_cache, &error)) {
    if (head_only) {
      SendSimple(client, 404, "Not Found", "", "text/plain; charset=utf-8",
                 true);
      return;
    }
    SendSimple(client, 404, "Not Found", error, "text/plain; charset=utf-8",
               false);
    return;
  }
  if (!from_cache) {
    LogDebug("[cover] cached id=%lld bytes=%zu mime=%s", song_id,
             cover.data.size(), cover.mime.c_str());
  }
  SendSimple(client, 200, "OK", cover.data, cover.mime, head_only);
}

void HttpServer::ServeLyric(SOCKET client, long long song_id, bool head_only) {
  std::string lrc;
  std::string tlyric;
  std::string yrc;
  std::string ytlyric;
  std::string error;
  bool nolyric = false;
  const bool ok = client_->Lyric(song_id, &lrc, &tlyric, &yrc, &ytlyric,
                                 &nolyric, &error);

  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error",
               "{\"ok\":false,\"error\":\"json alloc failed\"}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  cJSON_AddBoolToObject(root, "ok", ok);
  cJSON_AddNumberToObject(root, "id", static_cast<double>(song_id));
  if (ok) {
    cJSON_AddStringToObject(root, "lrc", lrc.c_str());
    cJSON_AddStringToObject(root, "tlyric", tlyric.c_str());
    cJSON_AddStringToObject(root, "yrc", yrc.c_str());
    cJSON_AddStringToObject(root, "ytlyric", ytlyric.c_str());
    cJSON_AddBoolToObject(root, "nolyric", nolyric);
  } else {
    cJSON_AddStringToObject(root, "error", error.c_str());
  }
  char* text = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!text) {
    SendSimple(client, 500, "Internal Server Error",
               "{\"ok\":false,\"error\":\"json print failed\"}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  std::string body = text;
  cJSON_free(text);
  if (!ok) {
    LogWarn("[lyric] id=%lld failed: %s", song_id, error.c_str());
  } else {
    LogDebug("[lyric] id=%lld lrc=%zu tlyric=%zu yrc=%zu ytlyric=%zu nolyric=%d",
             song_id, lrc.size(), tlyric.size(), yrc.size(), ytlyric.size(),
             nolyric ? 1 : 0);
  }
  SendSimple(client, ok ? 200 : 502, ok ? "OK" : "Bad Gateway", body,
             "application/json; charset=utf-8", head_only);
}

void HttpServer::ServePlaylist(SOCKET client, const std::string& ids,
                               const std::string& playlist_id, bool liked,
                               bool recent, bool recent_week, bool daily,
                               bool fm, bool fm_reset, int fm_count,
                               const std::string& album_id, bool head_only) {
  std::vector<SongInfo> songs;
  std::string error;
  if (!playlist_id.empty()) {
    char* end = nullptr;
    long long id = std::strtoll(playlist_id.c_str(), &end, 10);
    if (!end || *end != '\0' || id <= 0) {
      SendSimple(client, 400, "Bad Request", "invalid playlist id",
                 "text/plain; charset=utf-8", head_only);
      return;
    }
    if (!client_->PlaylistDetail(id, &songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (liked) {
    if (!client_->LikedSongs(&songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (recent) {
    if (!client_->RecentSongs(&songs, &error, recent_week)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (daily) {
    if (!client_->DailySongs(&songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (fm) {
    if (fm_reset) {
      std::lock_guard<std::mutex> lock(fm_mutex_);
      fm_seen_.clear();
      Log("[server] fm session reset");
    }
    if (!CollectFmSongs(fm_count, &songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (!album_id.empty()) {
    char* end = nullptr;
    long long id = std::strtoll(album_id.c_str(), &end, 10);
    if (!end || *end != '\0' || id <= 0) {
      SendSimple(client, 400, "Bad Request", "invalid album id",
                 "text/plain; charset=utf-8", head_only);
      return;
    }
    if (!client_->AlbumDetail(id, &songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else {
    std::vector<long long> song_ids;
    size_t start = 0;
    while (start < ids.size() && song_ids.size() < 500) {
      size_t end = ids.find_first_of(", \t", start);
      std::string token =
          ids.substr(start, end == std::string::npos ? std::string::npos
                                                     : end - start);
      char* parse_end = nullptr;
      long long id = std::strtoll(token.c_str(), &parse_end, 10);
      if (parse_end && *parse_end == '\0' && id > 0) song_ids.push_back(id);
      if (end == std::string::npos) break;
      start = end + 1;
    }
    if (song_ids.empty()) {
      SendSimple(client, 400, "Bad Request", "missing ids",
                 "text/plain; charset=utf-8", head_only);
      return;
    }
    for (long long id : song_ids) {
      SongInfo song;
      if (client_->SongDetail(id, &song, &error)) {
        songs.push_back(std::move(song));
      } else {
        SongInfo fallback;
        fallback.id = id;
        fallback.name = "song " + std::to_string(id);
        fallback.duration_seconds = -1;
        songs.push_back(std::move(fallback));
      }
    }
  }

  auto clean = [](std::string value) {
    for (char& c : value) {
      if (c == '\r' || c == '\n') c = ' ';
    }
    return value;
  };
  std::string body = "\xEF\xBB\xBF#EXTM3U\r\n";
  for (const SongInfo& song : songs) {
    std::string name = song.artist.empty() ? song.name
                                           : song.artist + " - " + song.name;
    if (name.empty()) name = "song " + std::to_string(song.id);
    // M3U 扩展行：让媒体库的 FM 镜像视图拿到专辑/封面，标准播放器会忽略。
    body += "#NECLOUD-META:" + std::to_string(song.album_id) + "\t" +
            clean(song.album) + "\t" + song.cover_url + "\r\n";
    body += "#EXTINF:" + std::to_string(song.duration_seconds) + "," +
            clean(name) + "\r\n";
    body += "http://127.0.0.1:" + std::to_string(port_) + "/s/" +
            std::to_string(song.id) + ".mp3";
    if (fm) body += "?fm=1";
    body += "\r\n";
  }
  SendSimple(client, 200, "OK", body, "audio/x-mpegurl; charset=utf-8",
             head_only);
}

void HttpServer::ServeTracks(SOCKET client, const std::string& playlist_id,
                             bool liked, bool recent, bool recent_week,
                             bool daily,
                             const std::string& album_id, bool force,
                             bool head_only) {
  std::vector<SongInfo> songs;
  std::string error;
  if (!playlist_id.empty()) {
    char* end = nullptr;
    long long id = std::strtoll(playlist_id.c_str(), &end, 10);
    if (!end || *end != '\0' || id <= 0) {
      SendSimple(client, 400, "Bad Request", "invalid playlist id",
                 "text/plain; charset=utf-8", head_only);
      return;
    }
    if (!client_->PlaylistDetail(id, &songs, &error, /*allow_cache=*/!force)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (liked) {
    if (!client_->LikedSongs(&songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (recent) {
    if (!client_->RecentSongs(&songs, &error, recent_week)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (daily) {
    if (!client_->DailySongs(&songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else if (!album_id.empty()) {
    char* end = nullptr;
    long long id = std::strtoll(album_id.c_str(), &end, 10);
    if (!end || *end != '\0' || id <= 0) {
      SendSimple(client, 400, "Bad Request", "invalid album id",
                 "text/plain; charset=utf-8", head_only);
      return;
    }
    if (!client_->AlbumDetail(id, &songs, &error)) {
      SendSimple(client, 502, "Bad Gateway", error,
                 "text/plain; charset=utf-8", head_only);
      return;
    }
  } else {
    SendSimple(client, 400, "Bad Request",
               "missing playlist/liked/recent/daily/album",
               "text/plain; charset=utf-8", head_only);
    return;
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  cJSON_AddBoolToObject(root, "ok", 1);
  cJSON* tracks = cJSON_CreateArray();
  for (const SongInfo& song : songs) {
    cJSON* item = cJSON_CreateObject();
    if (!item) continue;
    cJSON_AddNumberToObject(item, "id", static_cast<double>(song.id));
    cJSON_AddStringToObject(item, "name", song.name.c_str());
    cJSON_AddStringToObject(item, "artist", song.artist.c_str());
    cJSON_AddStringToObject(item, "album", song.album.c_str());
    cJSON_AddStringToObject(item, "cover", song.cover_url.c_str());
    cJSON_AddNumberToObject(item, "duration", song.duration_seconds);
    cJSON_AddItemToArray(tracks, item);
  }
  cJSON_AddItemToObject(root, "tracks", tracks);
  char* json = cJSON_PrintUnformatted(root);
  std::string body = json ? json : "{\"ok\":false}";
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

bool HttpServer::CollectFmSongs(int count, std::vector<SongInfo>* songs,
                                std::string* error) {
  if (!songs) return false;
  songs->clear();
  count = std::max(1, std::min(count, 50));
  const int max_requests = std::max(8, count * 2);
  for (int attempt = 0; attempt < max_requests && songs->size() <
                                                   static_cast<size_t>(count);
       ++attempt) {
    std::vector<SongInfo> batch;
    if (!client_->FmSongs(&batch, error)) return false;
    if (batch.empty()) break;
    bool added = false;
    {
      std::lock_guard<std::mutex> lock(fm_mutex_);
      if (fm_seen_.size() > 10000) fm_seen_.clear();
      for (SongInfo& song : batch) {
        if (!fm_seen_.insert(song.id).second) continue;
        songs->push_back(std::move(song));
        added = true;
        if (songs->size() >= static_cast<size_t>(count)) break;
      }
    }
    if (!added) break;
  }
  Log("[server] fm collected=%zu requested=%d", songs->size(), count);
  return !songs->empty();
}

void HttpServer::ServeFm(SOCKET client, int count, bool reset,
                         bool head_only) {
  if (reset) {
    std::lock_guard<std::mutex> lock(fm_mutex_);
    fm_seen_.clear();
    Log("[server] fm session reset");
  }
  std::vector<SongInfo> songs;
  std::string error;
  if (!CollectFmSongs(count, &songs, &error)) {
    SendSimple(client, 502, "Bad Gateway", error,
               "text/plain; charset=utf-8", head_only);
    return;
  }
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  cJSON_AddBoolToObject(root, "ok", 1);
  cJSON_AddNumberToObject(root, "total", static_cast<double>(songs.size()));
  cJSON* tracks = cJSON_CreateArray();
  for (const SongInfo& song : songs) {
    cJSON* item = cJSON_CreateObject();
    if (!item) continue;
    cJSON_AddNumberToObject(item, "id", static_cast<double>(song.id));
    cJSON_AddStringToObject(item, "name", song.name.c_str());
    cJSON_AddStringToObject(item, "artist", song.artist.c_str());
    cJSON_AddStringToObject(item, "album", song.album.c_str());
    cJSON_AddStringToObject(item, "cover", song.cover_url.c_str());
    cJSON_AddNumberToObject(item, "duration", song.duration_seconds);
    cJSON_AddItemToArray(tracks, item);
  }
  cJSON_AddItemToObject(root, "tracks", tracks);
  char* json = cJSON_PrintUnformatted(root);
  std::string body = json ? json : "{\"ok\":false}";
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

void HttpServer::ServeSearch(SOCKET client, const std::string& query,
                             int type, int offset, int limit,
                             bool head_only) {
  const std::string text = Trim(query);
  if (text.empty()) {
    SendSimple(client, 400, "Bad Request", "missing q",
               "text/plain; charset=utf-8", head_only);
    return;
  }
  if (text.size() > 512) {
    SendSimple(client, 400, "Bad Request", "query too long",
               "text/plain; charset=utf-8", head_only);
    return;
  }
  limit = std::max(1, std::min(limit, 100));
  offset = std::max(0, std::min(offset, 10000));

  SearchResult result;
  std::string error;
  if (!client_->Search(text, type, offset, limit, &result, &error)) {
    SendSimple(client, 502, "Bad Gateway", error,
               "text/plain; charset=utf-8", head_only);
    return;
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  cJSON_AddBoolToObject(root, "ok", 1);
  cJSON_AddStringToObject(root, "query", text.c_str());
  cJSON_AddStringToObject(root, "type", type == 10 ? "album"
                                                   : (type == 1000 ? "playlist"
                                                                   : "song"));
  cJSON_AddNumberToObject(root, "total", result.total);
  cJSON_AddNumberToObject(root, "offset", offset);
  cJSON_AddNumberToObject(root, "limit", limit);
  cJSON_AddBoolToObject(root, "hasMore", result.has_more ? 1 : 0);
  if (type == 1) {
    cJSON* tracks = cJSON_AddArrayToObject(root, "tracks");
    if (tracks) {
      for (const SongInfo& song : result.songs) {
        cJSON* item = cJSON_CreateObject();
        if (!item) continue;
        cJSON_AddNumberToObject(item, "id", static_cast<double>(song.id));
        cJSON_AddStringToObject(item, "name", song.name.c_str());
        cJSON_AddStringToObject(item, "artist", song.artist.c_str());
        cJSON_AddStringToObject(item, "album", song.album.c_str());
        cJSON_AddStringToObject(item, "cover", song.cover_url.c_str());
        cJSON_AddNumberToObject(item, "duration", song.duration_seconds);
        cJSON_AddItemToArray(tracks, item);
      }
    }
  } else if (type == 10) {
    cJSON* albums = cJSON_AddArrayToObject(root, "albums");
    if (albums) {
      for (const AlbumInfo& album : result.albums) {
        cJSON* item = cJSON_CreateObject();
        if (!item) continue;
        cJSON_AddNumberToObject(item, "id", static_cast<double>(album.id));
        cJSON_AddStringToObject(item, "name", album.name.c_str());
        cJSON_AddStringToObject(item, "artist", album.artist.c_str());
        cJSON_AddStringToObject(item, "cover", album.cover_url.c_str());
        cJSON_AddNumberToObject(item, "size", album.size);
        cJSON_AddItemToArray(albums, item);
      }
    }
  } else {
    cJSON* playlists = cJSON_AddArrayToObject(root, "playlists");
    if (playlists) {
      for (const PlaylistInfo& playlist : result.playlists) {
        cJSON* item = cJSON_CreateObject();
        if (!item) continue;
        cJSON_AddNumberToObject(item, "id", static_cast<double>(playlist.id));
        cJSON_AddStringToObject(item, "name", playlist.name.c_str());
        cJSON_AddStringToObject(item, "creator",
                                playlist.creator_name.c_str());
        cJSON_AddStringToObject(item, "cover", playlist.cover_url.c_str());
        cJSON_AddNumberToObject(item, "trackCount", playlist.track_count);
        cJSON_AddItemToArray(playlists, item);
      }
    }
  }
  char* json = cJSON_PrintUnformatted(root);
  std::string body = json ? json : "{\"ok\":false}";
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

void HttpServer::ServeLikedIds(SOCKET client, bool head_only) {
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  std::vector<long long> ids;
  std::string error;
  if (!client_->LikedTrackIds(&ids, &error)) {
    LogWarn("[server] liked ids failed: %s", error.c_str());
    cJSON_AddBoolToObject(root, "ok", 0);
    cJSON_AddStringToObject(root, "error", error.c_str());
  } else {
    cJSON_AddBoolToObject(root, "ok", 1);
    cJSON* array = cJSON_AddArrayToObject(root, "ids");
    if (array) {
      for (long long id : ids) {
        cJSON_AddItemToArray(array,
                             cJSON_CreateNumber(static_cast<double>(id)));
      }
    }
    Log("[server] liked ids count=%zu", ids.size());
  }
  char* json = cJSON_PrintUnformatted(root);
  std::string body = json ? json : "{\"ok\":false}";
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

void HttpServer::ServeLike(SOCKET client, long long song_id, bool liked,
                           bool head_only) {
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  std::string error;
  const bool ok = client_->SetSongLiked(song_id, liked, &error);
  cJSON_AddBoolToObject(root, "ok", ok ? 1 : 0);
  cJSON_AddBoolToObject(root, "liked", liked ? 1 : 0);
  if (!ok) {
    LogWarn("[server] like id=%lld liked=%d failed: %s", song_id,
            liked ? 1 : 0, error.c_str());
    cJSON_AddStringToObject(root, "error", error.c_str());
  } else {
    Log("[server] like id=%lld liked=%d ok", song_id, liked ? 1 : 0);
  }
  char* json = cJSON_PrintUnformatted(root);
  std::string body = json ? json : "{\"ok\":false}";
  if (json) cJSON_free(json);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

void HttpServer::ServeUserPlaylists(SOCKET client, bool force, bool head_only) {
  AccountInfo account;
  std::string error;
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  bool ok = client_->Account(&account, &error) && account.logged_in;
  std::vector<PlaylistInfo> playlists;
  if (ok && !client_->Playlists(account.user_id, &playlists, &error,
                                /*allow_cache=*/!force)) {
    ok = false;
  }
  cJSON_AddBoolToObject(root, "ok", ok ? 1 : 0);
  cJSON_AddStringToObject(root, "nickname", account.nickname.c_str());
  cJSON_AddNumberToObject(root, "userId",
                          static_cast<double>(account.user_id));
  cJSON_AddStringToObject(root, "error", ok ? "" : error.c_str());
  cJSON* array = cJSON_AddArrayToObject(root, "playlists");
  if (ok && array) {
    for (const PlaylistInfo& playlist : playlists) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddNumberToObject(item, "id",
                              static_cast<double>(playlist.id));
      cJSON_AddStringToObject(item, "name", playlist.name.c_str());
      cJSON_AddStringToObject(item, "coverUrl",
                              playlist.cover_url.c_str());
      cJSON_AddNumberToObject(item, "trackCount", playlist.track_count);
      cJSON_AddNumberToObject(item, "specialType", playlist.special_type);
      cJSON_AddBoolToObject(item, "subscribed", playlist.subscribed ? 1 : 0);
      cJSON_AddItemToArray(array, item);
    }
  }
  char* text = cJSON_PrintUnformatted(root);
  std::string body = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, ok ? 200 : 502, ok ? "OK" : "Bad Gateway", body,
             "application/json; charset=utf-8", head_only);
}

void HttpServer::ServeAlbums(SOCKET client, bool head_only) {
  AccountInfo account;
  std::string error;
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  bool ok = client_->Account(&account, &error) && account.logged_in;
  std::vector<AlbumInfo> albums;
  if (ok && !client_->FavoriteAlbums(&albums, &error)) {
    ok = false;
  }
  cJSON_AddBoolToObject(root, "ok", ok ? 1 : 0);
  cJSON_AddStringToObject(root, "nickname", account.nickname.c_str());
  cJSON_AddNumberToObject(root, "userId",
                          static_cast<double>(account.user_id));
  cJSON_AddStringToObject(root, "error", ok ? "" : error.c_str());
  cJSON* array = cJSON_AddArrayToObject(root, "albums");
  if (ok && array) {
    for (const AlbumInfo& album : albums) {
      cJSON* item = cJSON_CreateObject();
      if (!item) continue;
      cJSON_AddNumberToObject(item, "id", static_cast<double>(album.id));
      cJSON_AddStringToObject(item, "name", album.name.c_str());
      cJSON_AddStringToObject(item, "artist", album.artist.c_str());
      cJSON_AddStringToObject(item, "cover", album.cover_url.c_str());
      cJSON_AddNumberToObject(item, "size", album.size);
      cJSON_AddItemToArray(array, item);
    }
  }
  char* text = cJSON_PrintUnformatted(root);
  std::string body = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, ok ? 200 : 502, ok ? "OK" : "Bad Gateway", body,
             "application/json; charset=utf-8", head_only);
}

// 调试端点：原样返回账号 / 会员接口的 JSON，用于确认字段语义。
void HttpServer::ServeAccountRaw(SOCKET client, bool head_only) {
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  const std::string csrf = "{\"csrf_token\":\"\"}";
  auto add = [&](const char* key, const std::string& path) {
    std::string body;
    std::string error;
    const bool ok = client_->RawWeApi(path, csrf, &body, &error);
    cJSON* item = cJSON_CreateObject();
    if (!item) return;
    cJSON_AddBoolToObject(item, "ok", ok ? 1 : 0);
    cJSON_AddStringToObject(item, "error", error.c_str());
    cJSON_AddStringToObject(item, "body", body.c_str());
    cJSON_AddItemToObject(root, key, item);
  };
  add("account", "/weapi/w/nuser/account/get");
  add("vipInfo", "/weapi/vip/info");
  add("vipInfoV2", "/weapi/music-vip-membership/front/vip/info");
  char* text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", out,
             "application/json; charset=utf-8", head_only);
}

// 把一首歌加入指定歌单（只能是自己创建的歌单）。
void HttpServer::ServePlaylistAdd(SOCKET client, long long playlist_id,
                                  long long song_id, bool head_only) {
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  std::string error;
  std::vector<long long> ids{song_id};
  const bool ok = client_->AddPlaylistTracks(playlist_id, ids, &error);
  cJSON_AddBoolToObject(root, "ok", ok ? 1 : 0);
  cJSON_AddNumberToObject(root, "playlistId",
                          static_cast<double>(playlist_id));
  cJSON_AddNumberToObject(root, "songId", static_cast<double>(song_id));
  cJSON_AddStringToObject(root, "error", ok ? "" : error.c_str());
  Log("[server] playlist add pid=%lld sid=%lld ok=%d", playlist_id, song_id,
      ok ? 1 : 0);
  char* text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, ok ? 200 : 502, ok ? "OK" : "Bad Gateway", out,
             "application/json; charset=utf-8", head_only);
}

// 逐个音质档解析同一首歌，返回实际生效的档位/码率，用于判断账号能用哪些档。
void HttpServer::ServeQualityProbe(SOCKET client, long long song_id,
                                   bool head_only) {
  static const char* kLevels[] = {"standard", "higher", "exhigh",
                                  "lossless", "hires"};
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  cJSON_AddNumberToObject(root, "id", static_cast<double>(song_id));
  cJSON* items = cJSON_AddArrayToObject(root, "levels");
  for (const char* level : kLevels) {
    cJSON* item = cJSON_CreateObject();
    if (!item) continue;
    cJSON_AddStringToObject(item, "level", level);
    ResolvedUrl url;
    std::string error;
    const bool ok = client_->ResolveUrlV1(song_id, level, &url, &error);
    cJSON_AddBoolToObject(item, "ok", ok ? 1 : 0);
    cJSON_AddStringToObject(item, "playedLevel", url.level.c_str());
    cJSON_AddNumberToObject(item, "code", url.code);
    cJSON_AddNumberToObject(item, "bitrate", url.bitrate);
    cJSON_AddNumberToObject(item, "size", static_cast<double>(url.size));
    cJSON_AddStringToObject(item, "type", url.type.c_str());
    cJSON_AddStringToObject(item, "reason", url.reason.c_str());
    cJSON_AddStringToObject(item, "error", error.c_str());
    cJSON_AddItemToArray(items, item);
  }

  // 歌曲自身的权限上限，用来区分「账号不够」还是「这首歌没有 Hi-Res」。
  {
    char ids[64];
    std::snprintf(ids, sizeof(ids), "{\"ids\":\"[%lld]\",\"csrf_token\":\"\"}",
                  song_id);
    std::string body;
    std::string error;
    if (client_->RawWeApi("/weapi/song/enhance/privilege", ids, &body,
                          &error)) {
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      cJSON* priv = parsed
                        ? cJSON_GetObjectItemCaseSensitive(parsed, "data")
                        : nullptr;
      cJSON* first =
          cJSON_IsArray(priv) ? cJSON_GetArrayItem(priv, 0) : nullptr;
      if (cJSON_IsObject(first)) {
        auto num = [&](const char* key) {
          cJSON* v = cJSON_GetObjectItemCaseSensitive(first, key);
          return cJSON_IsNumber(v) ? v->valuedouble : 0.0;
        };
        // 该接口字段是小写 maxbr。
        double max_br = num("maxbr");
        if (max_br == 0) max_br = num("maxBr");
        cJSON_AddNumberToObject(root, "maxBr", max_br);
        cJSON_AddNumberToObject(root, "fee", num("fee"));
        cJSON_AddNumberToObject(root, "st", num("st"));
      } else {
        cJSON_AddStringToObject(root, "privilegeError", error.c_str());
      }
      if (parsed) cJSON_Delete(parsed);
    } else {
      cJSON_AddStringToObject(root, "privilegeError", error.c_str());
    }
  }

  char* text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", out,
             "application/json; charset=utf-8", head_only);
}

// 账号能用到哪一档：会员档位来自 vip/info，hires 由「有 Hi-Res 母带的歌
// 实际解析结果」判定——请求 hires 却返回 lossless 就说明账号没有 SVIP。
void HttpServer::ServeQualityCapabilities(SOCKET client, const std::string& ids,
                                          bool head_only) {
  const unsigned long long now_tick = GetTickCount64();
  bool from_cache = false;
  long long probe_user = -1;
  {
    std::lock_guard<std::mutex> lock(caps_mutex_);
    probe_user = caps_user_id_;
    if (caps_valid_ && caps_expires_ > now_tick && caps_sample_id_ > 0) {
      from_cache = true;
    }
  }

  if (!from_cache) {
    bool logged_in = false;
    bool vip = false;
    bool music_package = false;
    std::string vip_expire;
    bool hires = false;
    long long sample_id = 0;
    long long sample_maxbr = 0;
    std::string hires_played;

    std::string body;
    std::string error;
    if (client_->RawWeApi("/weapi/music-vip-membership/front/vip/info",
                          "{\"csrf_token\":\"\"}", &body, &error)) {
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      cJSON* data =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "data") : nullptr;
      if (cJSON_IsObject(data)) {
        logged_in = true;
        const long long now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        auto expire_of = [&](const char* key) -> long long {
          cJSON* node = cJSON_GetObjectItemCaseSensitive(data, key);
          if (!cJSON_IsObject(node)) return 0;
          cJSON* expire =
              cJSON_GetObjectItemCaseSensitive(node, "expireTime");
          return cJSON_IsNumber(expire)
                     ? static_cast<long long>(expire->valuedouble)
                     : 0;
        };
        const long long assoc = expire_of("associator");
        const long long pkg = expire_of("musicPackage");
        vip = assoc > now_ms;
        music_package = pkg > now_ms;
        const long long shown = assoc > 0 ? assoc : pkg;
        if (shown > 0) {
          const std::time_t t = static_cast<std::time_t>(shown / 1000);
          std::tm tmv = {};
          localtime_s(&tmv, &t);
          char buf[32] = {};
          std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tmv);
          vip_expire = buf;
        }
      }
      if (parsed) cJSON_Delete(parsed);
    }

    // 候选歌曲：由调用方传入，最多 3 首；挑第一首有 Hi-Res 母带的。
    std::vector<long long> candidates;
    size_t start = 0;
    while (start < ids.size() && candidates.size() < 3) {
      size_t end = ids.find_first_of(", ", start);
      const std::string token =
          ids.substr(start, end == std::string::npos ? std::string::npos
                                                     : end - start);
      const long long id = std::atoll(token.c_str());
      if (id > 0) candidates.push_back(id);
      if (end == std::string::npos) break;
      start = end + 1;
    }
    for (long long id : candidates) {
      char payload[96];
      std::snprintf(payload, sizeof(payload),
                    "{\"ids\":\"[%lld]\",\"csrf_token\":\"\"}", id);
      std::string priv_body;
      std::string priv_error;
      if (!client_->RawWeApi("/weapi/song/enhance/privilege", payload,
                             &priv_body, &priv_error)) {
        continue;
      }
      cJSON* parsed = cJSON_ParseWithLength(priv_body.data(), priv_body.size());
      cJSON* data =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "data") : nullptr;
      cJSON* first =
          cJSON_IsArray(data) ? cJSON_GetArrayItem(data, 0) : nullptr;
      long long maxbr = 0;
      if (cJSON_IsObject(first)) {
        cJSON* value = cJSON_GetObjectItemCaseSensitive(first, "maxbr");
        if (cJSON_IsNumber(value)) {
          maxbr = static_cast<long long>(value->valuedouble);
        }
      }
      if (parsed) cJSON_Delete(parsed);
      if (maxbr < 900000) continue;  // 这首歌本身没有 Hi-Res 母带
      ResolvedUrl resolved;
      std::string resolve_error;
      if (client_->ResolveUrlV1(id, "hires", &resolved, &resolve_error)) {
        sample_id = id;
        sample_maxbr = maxbr;
        hires_played = resolved.level;
        hires = resolved.level == "hires";
      }
      break;
    }

    std::unique_lock<std::mutex> lock(caps_mutex_);
    if (probe_user != caps_user_id_) {
      lock.unlock();
      // Discard a probe started under a previous account.
      SendSimple(client, 409, "Conflict", "{}",
                 "application/json; charset=utf-8", head_only);
      return;
    }
    // 没有样本歌就不覆盖已有结果，避免一次无参调用把探测结论冲掉。
    if (sample_id > 0) {
      caps_valid_ = true;
      caps_expires_ = now_tick + 10u * 60u * 1000u;
    }
    caps_logged_in_ = logged_in;
    caps_vip_ = vip;
    caps_music_package_ = music_package;
    caps_vip_expire_ = vip_expire;
    caps_hires_ = sample_id > 0 ? hires : caps_hires_;
    if (sample_id > 0) {
      caps_sample_id_ = sample_id;
      caps_sample_maxbr_ = sample_maxbr;
      caps_hires_played_ = hires_played;
    }
    Log("[quality] caps loggedIn=%d vip=%d pkg=%d hires=%d played=%s",
        logged_in ? 1 : 0, vip ? 1 : 0, music_package ? 1 : 0,
        hires ? 1 : 0, hires_played.c_str());
  }

  cJSON* root = cJSON_CreateObject();
  if (!root) {
    SendSimple(client, 500, "Internal Server Error", "{}",
               "application/json; charset=utf-8", head_only);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(caps_mutex_);
    cJSON_AddBoolToObject(root, "ok", 1);
    cJSON_AddBoolToObject(root, "loggedIn", caps_logged_in_ ? 1 : 0);
    cJSON_AddBoolToObject(root, "vip", caps_vip_ ? 1 : 0);
    cJSON_AddBoolToObject(root, "musicPackage", caps_music_package_ ? 1 : 0);
    cJSON_AddStringToObject(root, "vipExpire", caps_vip_expire_.c_str());
    cJSON_AddBoolToObject(root, "hires", caps_hires_ ? 1 : 0);
    cJSON_AddNumberToObject(root, "sampleId",
                            static_cast<double>(caps_sample_id_));
    cJSON_AddNumberToObject(root, "sampleMaxBr",
                            static_cast<double>(caps_sample_maxbr_));
    cJSON_AddStringToObject(root, "hiresPlayed",
                            caps_hires_played_.c_str());
    cJSON_AddBoolToObject(root, "cached", from_cache ? 1 : 0);
  }
  char* text = cJSON_PrintUnformatted(root);
  std::string out = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", out, "application/json; charset=utf-8",
             head_only);
}

void HttpServer::ServeStatus(SOCKET client, bool head_only) {
  AccountInfo account;
  std::string error;
  bool ok = client_->Account(&account, &error);
  if (ok) {
    std::lock_guard<std::mutex> lock(caps_mutex_);
    if (caps_user_id_ != account.user_id || !account.logged_in) {
      caps_user_id_ = account.user_id;
      caps_valid_ = false;
      caps_hires_ = false;
      caps_sample_id_ = 0;
      caps_sample_maxbr_ = 0;
      caps_hires_played_.clear();
      caps_logged_in_ = caps_vip_ = caps_music_package_ = false;
      caps_vip_expire_.clear();
    }
  }
  cJSON* root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "ok", 1);
  cJSON_AddNumberToObject(root, "port", port_);
  cJSON_AddBoolToObject(root, "accountQuery", ok ? 1 : 0);
  cJSON_AddBoolToObject(root, "expired", ok && !account.logged_in &&
      client_->cookie().find("MUSIC_U=") != std::string::npos);
  cJSON_AddBoolToObject(root, "loggedIn", account.logged_in ? 1 : 0);
  cJSON_AddStringToObject(root, "nickname", account.nickname.c_str());
  cJSON_AddNumberToObject(root, "userId",
                          static_cast<double>(account.user_id));
  cJSON_AddNumberToObject(root, "vip", account.vip);
  const urlcache::Stats cache = urlcache::GetStats();
  cJSON_AddNumberToObject(root, "resolveHits",
                          static_cast<double>(cache.hits));
  cJSON_AddNumberToObject(root, "resolveMisses",
                          static_cast<double>(cache.misses));
  cJSON_AddNumberToObject(root, "resolveEntries",
                          static_cast<double>(cache.entries));
  const unsigned long long lookups = cache.hits + cache.misses;
  cJSON_AddNumberToObject(
      root, "resolveHitRate",
      lookups == 0 ? 0.0
                   : static_cast<double>(cache.hits) /
                         static_cast<double>(lookups));
  cJSON_AddStringToObject(root, "error", error.c_str());
  char* text = cJSON_PrintUnformatted(root);
  std::string body = text ? text : "{}";
  if (text) cJSON_free(text);
  cJSON_Delete(root);
  SendSimple(client, 200, "OK", body, "application/json; charset=utf-8",
             head_only);
}

}  // namespace necloud
