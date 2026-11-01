#include "url_cache.h"

#include <windows.h>

#include <atomic>
#include <list>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace necloud {
namespace urlcache {
namespace {

struct Node {
  long long song_id = 0;
  std::string level;
  Entry entry;
  unsigned long long expires_at = 0;
};

std::mutex g_mutex;
std::list<Node> g_list;  // front = most recently used
std::unordered_map<std::string, std::list<Node>::iterator> g_index;
std::atomic<unsigned long long> g_hits{0};
std::atomic<unsigned long long> g_misses{0};

std::string MakeKey(long long song_id, const std::string& level) {
  return std::to_string(song_id) + "|" + level;
}

void EvictOverflowLocked(std::size_t capacity) {
  while (g_list.size() > capacity) {
    auto last = std::prev(g_list.end());
    g_index.erase(MakeKey(last->song_id, last->level));
    g_list.pop_back();
  }
}

}  // namespace

bool Lookup(long long song_id, const std::string& level, int ttl_seconds,
            std::size_t capacity, Entry* out) {
  if (!out || ttl_seconds <= 0 || capacity == 0 || song_id <= 0) {
    g_misses.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const std::string key = MakeKey(song_id, level);
  std::lock_guard<std::mutex> lock(g_mutex);
  auto found = g_index.find(key);
  if (found == g_index.end()) {
    g_misses.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  auto node = found->second;
  const unsigned long long now = GetTickCount64();
  if (node->expires_at <= now) {
    g_list.erase(node);
    g_index.erase(found);
    EvictOverflowLocked(capacity);
    g_misses.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  g_list.splice(g_list.begin(), g_list, node);
  *out = node->entry;
  g_hits.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void Store(long long song_id, const std::string& level, int ttl_seconds,
           std::size_t capacity, const Entry& entry) {
  if (ttl_seconds <= 0 || capacity == 0 || song_id <= 0 || entry.url.empty()) {
    return;
  }
  const std::string key = MakeKey(song_id, level);
  std::lock_guard<std::mutex> lock(g_mutex);
  auto found = g_index.find(key);
  if (found != g_index.end()) {
    g_list.erase(found->second);
    g_index.erase(found);
  }
  Node node;
  node.song_id = song_id;
  node.level = level;
  node.entry = entry;
  node.expires_at =
      GetTickCount64() + static_cast<unsigned long long>(ttl_seconds) * 1000ull;
  g_list.push_front(std::move(node));
  g_index[key] = g_list.begin();
  EvictOverflowLocked(capacity);
}

void Clear() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_list.clear();
  g_index.clear();
}

Stats GetStats() {
  Stats stats;
  stats.hits = g_hits.load(std::memory_order_relaxed);
  stats.misses = g_misses.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_mutex);
  stats.entries = g_list.size();
  return stats;
}

}  // namespace urlcache
}  // namespace necloud
