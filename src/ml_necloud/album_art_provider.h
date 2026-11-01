#pragma once

#include <windows.h>

namespace necloud_ml {

bool RegisterAlbumArtProvider(HWND winamp_parent);
void UnregisterAlbumArtProvider();
// Tells gen_ff's AlbumArt object to re-query the current track (META/ART_UPDATED).
void NotifyAlbumArtUpdated(const wchar_t* filename);

}  // namespace necloud_ml
