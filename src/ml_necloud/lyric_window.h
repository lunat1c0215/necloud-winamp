#pragma once

#include <windows.h>

#include <string>

namespace necloud_ml {

// 主菜单命令 ID：避开 Winamp 自身的 4xxxx 命令段。
constexpr UINT kLyricMenuCommand = 0x4E57;

// 创建歌词窗的 Winamp 嵌入框架与自绘子窗口。
// 初始可见性、位置来自 necloud.ini 的 [lyric]。
bool InitLyricWindow(HWND winamp, HINSTANCE instance);
void ShutdownLyricWindow();
void ToggleLyricWindow();
bool LyricWindowVisible();
// 皮肤切换后重新读取 pledit.txt / viscolor.txt。
void NotifySkinChanged();

struct LyricSettings {
  std::wstring font_face = L"Microsoft YaHei UI";
  int font_size = 20;
  bool align_left = false;
  int offset_ms = 0;
  int bg_anim = 1;       // 0=off, 1=flow
  int bg_intensity = 45; // 0..100
};

LyricSettings GetLyricSettings();
// 写入 necloud.ini [lyric]，重建字体并立即重绘。
bool ApplyLyricSettings(const LyricSettings& settings);

}  // namespace necloud_ml
