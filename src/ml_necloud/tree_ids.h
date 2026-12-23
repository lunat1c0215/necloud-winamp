#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace tree_ids {

inline constexpr uintptr_t kRootId = 0x4E430001;
inline constexpr uintptr_t kLikedId = 0x4E430002;
inline constexpr uintptr_t kRecentId = 0x4E430003;
inline constexpr uintptr_t kCreatedPlaylistsId = 0x4E430004;
inline constexpr uintptr_t kAccountId = 0x4E430005;
inline constexpr uintptr_t kSettingsId = 0x4E430006;
inline constexpr uintptr_t kAccountSettingsId = 0x4E430007;
inline constexpr uintptr_t kAlbumsId = 0x4E430008;
inline constexpr uintptr_t kOnlineSearchId = 0x4E430009;
inline constexpr uintptr_t kDailyId = 0x4E43000A;
inline constexpr uintptr_t kFmId = 0x4E43000B;
inline constexpr uintptr_t kSubscribedPlaylistsId = 0x4E43000C;
inline constexpr uintptr_t kNowPlayingId = 0x4E43000D;
inline constexpr uintptr_t kRecentWeekId = 0x4E43000E;

inline constexpr uintptr_t kDownloadsId = 0x4E43000F;
inline constexpr uintptr_t kRunningId = 0x4E430010;
inline constexpr uintptr_t kFinishedId = 0x4E430011;
inline constexpr uintptr_t kFailedId = 0x4E430012;

inline constexpr uintptr_t kEmptyId = 0x4E43F000;
inline constexpr uintptr_t kEmptyAlbumsId = 0x4E43F001;
inline constexpr uintptr_t kAlbumPlaceholderId = 0x4E43F002;
inline constexpr uintptr_t kEmptySubscribedId = 0x4E43F003;

inline constexpr uintptr_t kPlaylistBase = 0x4E440000;
inline constexpr uintptr_t kPlaylistSpan = 0x00080000;
inline constexpr uintptr_t kAlbumBase = 0x4E500000;
inline constexpr uintptr_t kAlbumSpan = 0x00080000;

struct Node {
  uintptr_t id;
  uintptr_t parent_id;
};

// Keep the fixed tree shape beside the IDs so invalid references fail at build time.
inline constexpr std::array<Node, 22> kFixedNodes{{
    {kRootId, 0},
    {kLikedId, kRootId},
    {kRecentId, kRootId},
    {kCreatedPlaylistsId, kRootId},
    {kSubscribedPlaylistsId, kRootId},
    {kDownloadsId, kRootId},
    {kRunningId, kDownloadsId},
    {kFinishedId, kDownloadsId},
    {kFailedId, kDownloadsId},
    {kAccountId, kAccountSettingsId},
    {kSettingsId, kAccountSettingsId},
    {kAccountSettingsId, kRootId},
    {kAlbumsId, kRootId},
    {kOnlineSearchId, kRootId},
    {kDailyId, kRootId},
    {kFmId, kRootId},
    {kRecentWeekId, kRecentId},
    {kNowPlayingId, 0},
    {kEmptyId, kCreatedPlaylistsId},
    {kEmptyAlbumsId, kAlbumsId},
    {kAlbumPlaceholderId, kAlbumsId},
    {kEmptySubscribedId, kSubscribedPlaylistsId},
}};

constexpr bool FixedIdsAreUnique() {
  for (size_t i = 0; i < kFixedNodes.size(); ++i) {
    for (size_t j = i + 1; j < kFixedNodes.size(); ++j) {
      if (kFixedNodes[i].id == kFixedNodes[j].id) return false;
    }
  }
  return true;
}

constexpr bool FixedParentsExist() {
  for (const Node& node : kFixedNodes) {
    if (node.parent_id == 0) continue;
    bool found = false;
    for (const Node& candidate : kFixedNodes) {
      if (candidate.id == node.parent_id) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

constexpr bool FixedIdsAvoidDynamicRanges() {
  for (const Node& node : kFixedNodes) {
    const bool in_playlist_range =
        node.id >= kPlaylistBase && node.id < kPlaylistBase + kPlaylistSpan;
    const bool in_album_range =
        node.id >= kAlbumBase && node.id < kAlbumBase + kAlbumSpan;
    if (in_playlist_range || in_album_range) return false;
  }
  return true;
}

static_assert(FixedIdsAreUnique(), "Media Library fixed node IDs must be unique");
static_assert(FixedParentsExist(), "Media Library fixed node parent is unknown");
static_assert(FixedIdsAvoidDynamicRanges(),
              "Fixed Media Library node ID overlaps a dynamic ID range");

}  // namespace tree_ids
