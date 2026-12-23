#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace downloads {
struct Track {
  long long id;
  std::wstring title, artist, album, cover;
  int year = 0, number = 0;
};
inline constexpr const wchar_t* levels[] = {L"follow", L"standard", L"higher",
                                            L"exhigh", L"lossless", L"hires"};
inline constexpr const wchar_t* labels[] = {L"跟随播放", L"标准", L"较高",
                                            L"极高",     L"无损", L"Hi-Res"};
struct Options {
  std::wstring directory;
  int quality = 0, parallel = 3, naming = 0;
  bool artist = false, album = false, tags = true, cover = true, lyrics = true;
  bool prefer = false, library = false;
};
Options Settings();
void Start(HINSTANCE instance, HWND library);
void Stop();
void Session(bool valid);
void Tick();
void Reload();
int Add(const std::vector<Track>& tracks, int quality);
void Folder();
std::wstring Local(long long id);
HWND View(HWND parent, int filter);
}  // namespace downloads
