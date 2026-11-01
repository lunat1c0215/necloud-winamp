#pragma once

#include <string>
#include <utility>
#include <vector>

namespace necloud {

struct CoverBlob {
  std::string mime;
  std::string data;
};

// Covers are keyed by song id, not by CDN URL. This keeps the list view,
// album-art window and stream metadata on one stable cache entry.
bool LoadCachedCover(long long song_id, CoverBlob* cover);
bool StoreCachedCover(long long song_id, const CoverBlob& cover);

bool GetOrFetchCover(long long song_id, const std::string& cover_url,
                     const std::vector<std::pair<std::wstring, std::wstring>>&
                         headers,
                     CoverBlob* cover, bool* from_cache, std::string* error);

std::string CoverUrlForSize(const std::string& url, int size);
std::string SniffImageMime(const std::string& data);

}  // namespace necloud
