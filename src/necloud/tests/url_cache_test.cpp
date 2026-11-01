#include <windows.h>

#include <cstdio>
#include <string>

#include "../../common/url_cache.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "[PASS]" : "[FAIL]", what);
  if (!ok) ++g_failures;
}

necloud::urlcache::Entry MakeEntry(const char* url) {
  necloud::urlcache::Entry entry;
  entry.url = url;
  entry.type = "mp3";
  entry.bitrate = 320000;
  entry.size = 1234;
  entry.code = 200;
  return entry;
}

}  // namespace

int main() {
  using namespace necloud::urlcache;

  Clear();
  Entry out;
  Check(!Lookup(1, "exhigh", 300, 4, &out), "empty cache misses");
  Store(1, "exhigh", 300, 4, MakeEntry("http://a"));
  Check(Lookup(1, "exhigh", 300, 4, &out) && out.url == "http://a",
        "stored entry hits");
  Check(out.bitrate == 320000 && out.size == 1234 && out.type == "mp3" &&
            out.code == 200,
        "payload preserved");
  Check(!Lookup(1, "standard", 300, 4, &out), "level is part of the key");
  Check(!Lookup(2, "exhigh", 300, 4, &out), "song id is part of the key");

  Stats stats = GetStats();
  Check(stats.hits == 1, "hit counter");
  Check(stats.misses == 3, "miss counter");
  Check(stats.entries == 1, "entry counter");

  // LRU: capacity 3, touch 1 before inserting 4 so 2 is the oldest.
  Clear();
  Store(1, "exhigh", 300, 3, MakeEntry("http://1"));
  Store(2, "exhigh", 300, 3, MakeEntry("http://2"));
  Store(3, "exhigh", 300, 3, MakeEntry("http://3"));
  Check(Lookup(1, "exhigh", 300, 3, &out), "touch 1 before eviction");
  Store(4, "exhigh", 300, 3, MakeEntry("http://4"));
  Check(GetStats().entries == 3, "capacity respected");
  Check(!Lookup(2, "exhigh", 300, 3, &out), "least recently used evicted");
  Check(Lookup(1, "exhigh", 300, 3, &out), "recently used kept");
  Check(Lookup(4, "exhigh", 300, 3, &out), "new entry kept");

  // Updating an existing key keeps one entry and replaces the payload.
  Clear();
  Store(5, "exhigh", 300, 3, MakeEntry("http://old"));
  Store(5, "exhigh", 300, 3, MakeEntry("http://new"));
  Check(GetStats().entries == 1, "duplicate key replaced");
  Check(Lookup(5, "exhigh", 300, 3, &out) && out.url == "http://new",
        "new payload wins");

  // TTL expiry.
  Clear();
  Store(7, "exhigh", 1, 4, MakeEntry("http://short"));
  Check(Lookup(7, "exhigh", 1, 4, &out), "entry valid before ttl");
  Sleep(1200);
  Check(!Lookup(7, "exhigh", 1, 4, &out), "entry expired after ttl");
  Check(GetStats().entries == 0, "expired entry dropped from the index");

  // Disabled cache must not store.
  Clear();
  Store(9, "exhigh", 0, 4, MakeEntry("http://ttl0"));
  Check(!Lookup(9, "exhigh", 0, 4, &out), "ttl=0 disables the cache");
  Store(9, "exhigh", 300, 0, MakeEntry("http://cap0"));
  Check(!Lookup(9, "exhigh", 300, 0, &out), "capacity=0 disables the cache");
  Check(GetStats().entries == 0, "disabled cache stores nothing");

  Clear();
  Check(GetStats().entries == 0, "clear drops all entries");

  std::printf("%s failures=%d\n",
              g_failures == 0 ? "URL_CACHE_OK" : "URL_CACHE_FAILED",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
