#include <cstdio>

#include "../cover_cache.h"

int main() {
  constexpr long long kSongId = 1823456164;
  const char* url =
      "https://p2.music.126.net/TfKCRys6U-08t8d90ILtoQ==/"
      "109951170635889403.jpg";

  necloud::CoverBlob cover;
  bool from_cache = false;
  std::string error;
  if (!necloud::GetOrFetchCover(kSongId, url, {}, &cover, &from_cache,
                                &error)) {
    std::printf("FAIL fetch: %s\n", error.c_str());
    return 1;
  }
  std::printf("OK fetch cache=%d bytes=%zu mime=%s\n", from_cache ? 1 : 0,
              cover.data.size(), cover.mime.c_str());

  necloud::CoverBlob cached;
  if (!necloud::LoadCachedCover(kSongId, &cached)) {
    std::printf("FAIL load\n");
    return 2;
  }
  std::printf("OK load bytes=%zu mime=%s\n", cached.data.size(),
              cached.mime.c_str());
  return cached.data == cover.data ? 0 : 3;
}
