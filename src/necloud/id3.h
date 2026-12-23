#pragma once

#include <string>

namespace necloud {

std::string BuildId3Tag(const std::string& title_utf8,
                        const std::string& artist_utf8 = std::string(),
                        const std::string& album_utf8 = std::string(),
                        const std::string& cover_mime = std::string(),
                        const std::string& cover_data = std::string(),
                        int year = 0, int track_number = 0);

}  // namespace necloud
