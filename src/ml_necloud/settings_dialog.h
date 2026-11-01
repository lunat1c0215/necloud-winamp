#pragma once

#include <windows.h>

namespace necloud {

// Modal native settings dialog owned by the media library window.
// Returns true when the user saved (values are already written to necloud.ini).
bool ShowSettingsDialog(HWND owner);

// Registers/unregisters the settings page inside Winamp's Preferences dialog.
bool RegisterPreferencesPage(HINSTANCE module, HWND winamp);
void UnregisterPreferencesPage(HWND winamp);
// Opens Winamp Preferences directly on the NECloud page.
bool OpenPreferencesPage(HWND winamp);

// Posted to the media-library message window to open the dialog without a
// mouse (used by tooling and, later, by the Winamp preferences page).
inline UINT OpenSettingsMessage() {
  static const UINT message = RegisterWindowMessageW(L"NECloud.OpenSettings");
  return message;
}

}  // namespace necloud
