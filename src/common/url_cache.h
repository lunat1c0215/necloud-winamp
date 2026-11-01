#pragma once

#include <cstddef>
#include <string>

namespace necloud {
namespace urlcache {

struct Entry {
  std::string url;
  std::string level;  // 服务端实际生效档位
  std::string type;
  int bitrate = 0;
  long long size = 0;
  int code = -1;
};

struct Stats {
  unsigned long long hits = 0;
  unsigned long long misses = 0;
  std::size_t entries = 0;
};

// song_id + level -> resolved CDN URL, kept in memory only.
// `ttl_seconds <= 0` or `capacity == 0` disables the cache.
// A hit refreshes the LRU position; expired entries are dropped on lookup.
bool Lookup(long long song_id, const std::string& level, int ttl_seconds,
            std::size_t capacity, Entry* out);

void Store(long long song_id, const std::string& level, int ttl_seconds,
           std::size_t capacity, const Entry& entry);

// Called when the account changes: cached URLs are bound to the cookie that
// resolved them.
void Clear();

Stats GetStats();

}  // namespace urlcache
}  // namespace necloud
