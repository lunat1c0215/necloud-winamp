#include "lyric_window.h"

#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../common/config.h"
#include "../necloud/http_client.h"
#include "../necloud/util.h"
#include "../sdk/wa_ipc.h"
#include "../third_party/cjson/cJSON.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/bfc/dispatch.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/service/api_service.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/service/waservicefactory.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/syscb/api_syscb.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/syscb/callbacks/syscb.h"

#pragma comment(lib, "msimg32.lib")

namespace necloud_ml {
namespace {

constexpr wchar_t kLyricClass[] = L"NECloud.LyricView";
constexpr wchar_t kLyricTitle[] = L"NECloud 歌词";
constexpr UINT_PTR kLyricTimerId = 0x4E61;
constexpr UINT_PTR kFrameSubclassId = 0x4E62;
constexpr UINT_PTR kManualReturnTimerId = 0x4E63;
constexpr UINT_PTR kAnimTimerId = 0x4E64;
constexpr UINT_PTR kLineScrollTimerId = 0x4E65;
constexpr UINT kLyricReadyMessage = WM_APP + 0x71;
constexpr int kDefaultWidth = 420;
constexpr int kDefaultHeight = 168;
// 跟随精度：100 ms 取一次播放位置，只有行号变化才重绘。
constexpr int kSyncTimerMs = 100;
// 滚轮停止 3 秒后回到当前行。
constexpr ULONGLONG kManualScrollIdleMs = 3000;
constexpr ULONGLONG kManualReturnMs = 220;
constexpr int kAnimTimerMs = 40;
constexpr int kLineScrollTimerMs = 16;
constexpr int kLineScrollMs = 260;
constexpr int kLineScrollPx = 18;
// SkinCallback::COLORTHEMECHANGED（Src/Wasabi/api/syscb/callbacks/skincb.h）。
constexpr int kSkinColorThemeChanged = 700;

// 本地 SDK 没带 api_colorthemes.h；方法号与 GUID 取自 Winamp 源码
// Src/Wasabi/api/skin/api_colorthemes.h。
class api_colorthemes : public Dispatchable {
 public:
  const wchar_t* getGammaSet();
  int getGammaForGroup(const wchar_t* group, int* red, int* green, int* blue,
                       int* gray, int* boost);
  enum {
    API_COLORTHEMES_GETGAMMAFORGROUP = 12,
    API_COLORTHEMES_GETGAMMASET = 15,
  };

 protected:
  api_colorthemes() {}
  ~api_colorthemes() {}
};

inline const wchar_t* api_colorthemes::getGammaSet() {
  return _call(API_COLORTHEMES_GETGAMMASET, (const wchar_t*)nullptr);
}

inline int api_colorthemes::getGammaForGroup(const wchar_t* group, int* red,
                                             int* green, int* blue, int* gray,
                                             int* boost) {
  return _call(API_COLORTHEMES_GETGAMMAFORGROUP, (int)0, group, red, green,
               blue, gray, boost);
}

// {A3AAB98E-1634-4763-81A7-8D397F9E3154}
const GUID kColorThemesApiGuid = {
    0xa3aab98e, 0x1634, 0x4763,
    {0x81, 0xa7, 0x8d, 0x39, 0x7f, 0x9e, 0x31, 0x54}};

// {6F2F1A9C-3C4B-4C55-9E1A-2B7D5F0C8A31}
const GUID kLyricGuid = {
    0x6f2f1a9c,
    0x3c4b,
    0x4c55,
    {0x9e, 0x1a, 0x2b, 0x7d, 0x5f, 0x0c, 0x8a, 0x31}};

embedWindowState g_state = {};
HWND g_frame = nullptr;
HWND g_child = nullptr;
HWND g_winamp = nullptr;
HINSTANCE g_instance = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_lyric = nullptr;
HFONT g_font_line = nullptr;
HFONT g_font_context = nullptr;
bool g_visible = false;

struct LyricWord {
  int start_ms = 0;
  int duration_ms = 0;
  std::wstring text;
};

struct LyricLine {
  int time_ms = 0;
  std::wstring text;
  std::wstring translation;
  std::vector<LyricWord> words;
};

struct LyricData {
  long long song_id = 0;
  bool ok = false;
  bool nolyric = false;
  std::wstring message;
  std::vector<LyricLine> lines;
};

// 皮肤配色：默认是一套深色；能读到 pledit.txt 时按皮肤走，但保证对比度。
struct LyricTheme {
  COLORREF background = RGB(18, 18, 22);
  COLORREF text = RGB(236, 236, 242);
  COLORREF current = RGB(240, 240, 246);
  COLORREF dim = RGB(120, 126, 138);
  COLORREF translation = RGB(140, 200, 160);
  COLORREF header = RGB(112, 196, 255);
};

LyricTheme g_theme;
int g_font_size = 20;
std::wstring g_font_face = L"Microsoft YaHei UI";
int g_bg_anim = 1;
int g_bg_intensity = 45;
bool g_classic_skin = false;
HBITMAP g_bg_bitmap = nullptr;
HDC g_bg_dc = nullptr;
int g_bg_w = 0;
int g_bg_h = 0;
int g_bg_generation = 0;
int g_bg_cached_generation = -1;
HBITMAP g_glow_a_bitmap = nullptr;
HDC g_glow_a_dc = nullptr;
HBITMAP g_glow_b_bitmap = nullptr;
HDC g_glow_b_dc = nullptr;
int g_glow_generation = -1;
ULONGLONG g_anim_start = 0;
bool g_anim_timer = false;
int g_context_px = 11;
bool g_align_left = false;
api_colorthemes* g_color_themes = nullptr;
waServiceFactory* g_color_themes_factory = nullptr;
api_syscb* g_syscb = nullptr;
waServiceFactory* g_syscb_factory = nullptr;

void LoadTheme();
void InvalidateBackgroundCache();

// 配色切换必须走 Wasabi 的 SkinCallback；主窗口子类收不到用户点配色。
class ThemeCallback : public SysCallback {
 public:
  FOURCC GetEventTypeImpl();
  int NotifyImpl(int msg, intptr_t param1, intptr_t param2);

 protected:
  RECVS_DISPATCH;
};

FOURCC ThemeCallback::GetEventTypeImpl() { return SysCallback::SKINCB; }

int ThemeCallback::NotifyImpl(int msg, intptr_t, intptr_t) {
  if (msg != kSkinColorThemeChanged || !g_frame) return 0;
  LoadTheme();
  if (g_child) InvalidateRect(g_child, nullptr, TRUE);
  necloud::Log("[lyric] color theme changed");
  return 0;
}

ThemeCallback g_theme_callback;

#define CBCLASS ThemeCallback
START_DISPATCH;
CB(SYSCALLBACK_GETEVENTTYPE, GetEventTypeImpl)
CB(SYSCALLBACK_NOTIFY, NotifyImpl)
END_DISPATCH;
#undef CBCLASS

LyricData g_lyric;             // UI 线程独占
int g_current_line = -1;       // UI 线程独占
long long g_requested_song = 0;
// 歌词偏移：正值 = 歌词提前（比较位置时加上它）。
int g_offset_ms = 0;
int g_scroll_px = 0;
int g_position_base_ms = 0;
ULONGLONG g_position_tick = 0;
bool g_playing = false;
bool g_line_scroll_active = false;
ULONGLONG g_line_scroll_start = 0;
int g_manual_scroll = 0;
int g_wheel_remainder = 0;
ULONGLONG g_manual_scroll_deadline = 0;
ULONGLONG g_scroll_hold_until = 0;
bool g_manual_return_active = false;
int g_manual_return_from = 0;
ULONGLONG g_manual_return_start = 0;
// 上一次绘制时每一行的矩形（行号 + 屏幕矩形），双击跳转直接命中。
std::vector<std::pair<int, RECT>> g_row_rects;

std::mutex g_worker_mutex;
std::condition_variable g_worker_cv;
std::thread g_worker;
bool g_worker_stop = false;
long long g_pending_song = 0;

std::wstring IniPath() {
  const std::wstring dir = necloud::AppDataWinampDirectory();
  if (dir.empty()) return std::wstring();
  return dir + L"\\necloud.ini";
}

COLORREF Blend(COLORREF a, COLORREF b, double t) {
  const auto mix = [t](int x, int y) {
    return static_cast<int>(x * (1.0 - t) + y * t + 0.5);
  };
  return RGB(mix(GetRValue(a), GetRValue(b)),
             mix(GetGValue(a), GetGValue(b)),
             mix(GetBValue(a), GetBValue(b)));
}

bool ParseHexColor(const std::string& value, COLORREF* color) {
  std::string text = necloud::Trim(value);
  if (!text.empty() && text[0] == '#') text.erase(0, 1);
  if (text.size() != 6) return false;
  int parts[3] = {};
  for (int i = 0; i < 3; ++i) {
    int part = 0;
    for (int j = 0; j < 2; ++j) {
      const char c = text[i * 2 + j];
      int digit = 0;
      if (c >= '0' && c <= '9') {
        digit = c - '0';
      } else if (c >= 'a' && c <= 'f') {
        digit = c - 'a' + 10;
      } else if (c >= 'A' && c <= 'F') {
        digit = c - 'A' + 10;
      } else {
        return false;
      }
      part = part * 16 + digit;
    }
    parts[i] = part;
  }
  *color = RGB(parts[0], parts[1], parts[2]);
  return true;
}

// viscolor.txt 是 "84,84,84 // 注释" 这种格式。
bool ParseRgbColor(const std::string& value, COLORREF* color) {
  int parts[3] = {};
  const char* cursor = value.c_str();
  for (int i = 0; i < 3; ++i) {
    char* end = nullptr;
    parts[i] = static_cast<int>(std::strtol(cursor, &end, 10));
    if (end == cursor) return false;
    cursor = end;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == ',') ++cursor;
  }
  for (int& part : parts) part = std::max(0, std::min(part, 255));
  *color = RGB(parts[0], parts[1], parts[2]);
  return true;
}

std::string ReadSkinFile(const std::wstring& dir, const wchar_t* name) {
  std::string data;
  const std::wstring path = dir + L"\\" + name;
  if (!necloud::ReadFileUtf8(path, &data)) return std::string();
  return data;
}

void ParseKeyValues(const std::string& text,
                    std::map<std::string, std::string>* out) {
  size_t start = 0;
  while (start < text.size()) {
    const size_t end = text.find('\n', start);
    std::string line = text.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    start = end == std::string::npos ? text.size() : end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t equals = line.find('=');
    if (equals == std::string::npos) continue;
    const std::string key = necloud::Trim(line.substr(0, equals));
    const std::string value = necloud::Trim(line.substr(equals + 1));
    if (!key.empty()) (*out)[key] = value;
  }
}

// system-colors.xml 里是 <color id="wasabi.list.text" value="255,255,255" .../>。
bool ParseSystemColor(const std::string& xml, const char* id,
                      COLORREF* color) {
  const std::string key = std::string("id=\"") + id + "\"";
  const size_t pos = xml.find(key);
  if (pos == std::string::npos) return false;
  const size_t value_pos = xml.find("value=\"", pos);
  if (value_pos == std::string::npos) return false;
  const size_t start = value_pos + 7;
  const size_t end = xml.find('"', start);
  if (end == std::string::npos) return false;
  return ParseRgbColor(xml.substr(start, end - start), color);
}

COLORREF ApplyGammaFilter(COLORREF color, int red, int green, int blue,
                          int gray, int boost) {
  // GammaFilter consumes 0xAARRGGBB; COLORREF stores the same channels reversed.
  unsigned int rgb = (GetRValue(color) << 16) | (GetGValue(color) << 8) |
                     GetBValue(color);
  int r = static_cast<int>((rgb >> 16) & 0xff);
  int g = static_cast<int>((rgb >> 8) & 0xff);
  int b = static_cast<int>(rgb & 0xff);
  if (gray == 1) {
    r = g = b = std::max(std::max(r, g), b);
  } else if (gray == 2) {
    r = g = b = (r + g + b) / 3;
  }
  if (boost) {
    r = (r >> 1) + 0x80;
    g = (g >> 1) + 0x80;
    b = (b >> 1) + 0x80;
  }
  // 皮肤位图走 GammaFilter::filterBitmap：R/G/B 各用同通道 gamma。
  // filterColor 里 R/B 乘数互换，与播放列表实际渲染不一致。
  const int red_multiplier = 65536 + (red << 4);
  const int green_multiplier = 65536 + (green << 4);
  const int blue_multiplier = 65536 + (blue << 4);
  r = std::max(0, std::min(((r * red_multiplier) >> 16), 255));
  g = std::max(0, std::min(((g * green_multiplier) >> 16), 255));
  b = std::max(0, std::min(((b * blue_multiplier) >> 16), 255));
  return RGB(r, g, b);
}

bool ApplyGammaForGroup(const wchar_t* group, COLORREF* color) {
  if (!g_color_themes || !group || !color) return false;
  int red = 0, green = 0, blue = 0, gray = 0, boost = 0;
  if (!g_color_themes->getGammaForGroup(group, &red, &green, &blue, &gray,
                                        &boost)) {
    return false;
  }
  *color = ApplyGammaFilter(*color, red, green, blue, gray, boost);
  return true;
}

std::wstring ActiveColorTheme() {
  if (!g_color_themes) return {};
  const wchar_t* name = g_color_themes->getGammaSet();
  return name ? std::wstring(name) : std::wstring();
}

void InitThemeServices() {
  if (g_color_themes || !g_winamp) return;
  api_service* service = reinterpret_cast<api_service*>(
      SendMessageW(g_winamp, WM_WA_IPC, 0, IPC_GET_API_SERVICE));
  if (!service || service == reinterpret_cast<api_service*>(1)) {
    necloud::LogWarn("[lyric] api service unavailable");
    return;
  }

  waServiceFactory* cb_factory =
      service->service_getServiceByGuid(syscbApiServiceGuid);
  if (cb_factory) {
    api_syscb* syscb =
        reinterpret_cast<api_syscb*>(cb_factory->getInterface());
    if (syscb && syscb->syscb_registerCallback(&g_theme_callback)) {
      g_syscb_factory = cb_factory;
      g_syscb = syscb;
    } else if (syscb) {
      cb_factory->releaseInterface(syscb);
    }
  }
  if (!g_syscb) {
    necloud::LogWarn("[lyric] skin callback unavailable");
  }

  waServiceFactory* factory =
      service->service_getServiceByGuid(kColorThemesApiGuid);
  if (!factory) {
    necloud::LogWarn("[lyric] color theme service unavailable");
    return;
  }
  api_colorthemes* themes =
      reinterpret_cast<api_colorthemes*>(factory->getInterface());
  if (!themes) {
    necloud::LogWarn("[lyric] color theme interface unavailable");
    return;
  }
  g_color_themes_factory = factory;
  g_color_themes = themes;
}

void ReleaseThemeServices() {
  if (g_syscb && g_syscb_factory) {
    g_syscb->syscb_deregisterCallback(&g_theme_callback);
    g_syscb_factory->releaseInterface(g_syscb);
  }
  g_syscb = nullptr;
  g_syscb_factory = nullptr;
  if (g_color_themes_factory && g_color_themes) {
    g_color_themes_factory->releaseInterface(g_color_themes);
  }
  g_color_themes = nullptr;
  g_color_themes_factory = nullptr;
}

// 经典 .wsz 皮肤解包后目录里有 pledit.txt；现代皮肤走 system-colors + gamma。
void LoadTheme() {
  LyricTheme theme;
  g_classic_skin = false;
  std::wstring dir;
  if (g_winamp) {
    wchar_t buffer[MAX_PATH] = {};
    SendMessageW(g_winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(buffer),
                 IPC_GETSKINW);
    dir = buffer;
  }
  std::string source = "default";
  if (!dir.empty()) {
    const std::string pledit = ReadSkinFile(dir, L"pledit.txt");
    if (!pledit.empty()) {
      g_classic_skin = true;
      std::map<std::string, std::string> values;
      ParseKeyValues(pledit, &values);
      COLORREF color = 0;
      bool any = false;
      auto take = [&](const char* key, COLORREF* target) {
        auto found = values.find(key);
        if (found != values.end() && ParseHexColor(found->second, &color)) {
          *target = color;
          any = true;
        }
      };
      take("NormalBG", &theme.background);
      take("Normal", &theme.text);
      take("Current", &theme.current);
      if (any) source = "pledit.txt";
    } else {
      // 现代皮肤：播放列表编辑器用的是 wasabi.list.* 这组颜色。
      const std::string colors =
          ReadSkinFile(dir, L"xml\\system-colors.xml");
      if (!colors.empty()) {
        COLORREF color = 0;
        bool any = false;
        if (ParseSystemColor(colors, "wasabi.list.background", &color)) {
          theme.background = color;
          any = true;
        }
        if (ParseSystemColor(colors, "wasabi.list.text", &color)) {
          theme.text = color;
          any = true;
        }
        if (ParseSystemColor(colors, "wasabi.list.text.current", &color)) {
          theme.current = color;
          any = true;
        }
        if (any) {
          source = "system-colors.xml";
          const std::wstring active_theme = ActiveColorTheme();
          if (!active_theme.empty()) {
            const bool matched =
                ApplyGammaForGroup(L"ListBackground", &theme.background) &&
                ApplyGammaForGroup(L"ListText", &theme.text) &&
                ApplyGammaForGroup(L"ListTextCurrent", &theme.current);
            if (matched) {
              source = "system-colors.xml+gamma";
            } else {
              necloud::LogWarn("[lyric] gamma lookup failed theme=%ls",
                               active_theme.c_str());
            }
          }
        }
      } else {
        const std::string vis = ReadSkinFile(dir, L"viscolor.txt");
        g_classic_skin = true;
        if (!vis.empty()) {
          std::string first = vis.substr(0, vis.find('\n'));
          const size_t comment = first.find("//");
          if (comment != std::string::npos) first.resize(comment);
          COLORREF color = 0;
          if (ParseRgbColor(first, &color)) {
            theme.background = color;
            source = "viscolor.txt";
          }
        }
      }
    }
  }
  if (source == "default") g_classic_skin = true;

  // 与播放列表编辑器保持一致：文字/背景/当前行都用皮肤原值，不做对比度改写。
  // 播放列表里没有对应项的（翻译、上下文行）用同一组颜色派生。
  theme.dim = Blend(theme.background, theme.text, 0.5);
  theme.translation = Blend(theme.text, theme.background, 0.25);
  theme.header = theme.text;
  g_theme = theme;
  InvalidateBackgroundCache();

  necloud::Log(
      "[lyric] theme source=%s bg=%02X%02X%02X fg=%02X%02X%02X cur=%02X%02X%02X",
      source.c_str(), GetRValue(g_theme.background),
      GetGValue(g_theme.background), GetBValue(g_theme.background),
      GetRValue(g_theme.text), GetGValue(g_theme.text),
      GetBValue(g_theme.text), GetRValue(g_theme.current),
      GetGValue(g_theme.current), GetBValue(g_theme.current));
}

// 菜单项是常驻入口：gen_ff 的自动项只在窗口可见时出现，隐藏后就没法再打开。
void UpdateMenuCheck(bool visible) {
  if (!g_winamp) return;
  HMENU menu = reinterpret_cast<HMENU>(
      SendMessageW(g_winamp, WM_WA_IPC, 0, IPC_GET_HMENU));
  if (!menu) return;
  MENUITEMINFOW item = {};
  item.cbSize = sizeof(item);
  item.fMask = MIIM_STATE;
  item.fState = visible ? MFS_CHECKED : MFS_UNCHECKED;
  SetMenuItemInfoW(menu, kLyricMenuCommand, FALSE, &item);
}

RECT ClampRectToWorkArea(RECT rect) {
  HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info = {};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) {
    const RECT& work = info.rcWork;
    const int width = std::min(rect.right - rect.left, work.right - work.left);
    const int height =
        std::min(rect.bottom - rect.top, work.bottom - work.top);
    rect.left = std::max(work.left, std::min(rect.left, work.right - width));
    rect.top = std::max(work.top, std::min(rect.top, work.bottom - height));
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
  }
  return rect;
}

RECT DefaultRect() {
  RECT rect = {0, 0, kDefaultWidth, kDefaultHeight};
  if (g_winamp) {
    RECT main = {};
    if (GetWindowRect(g_winamp, &main)) {
      rect.left = main.right + 8;
      rect.top = main.top;
      rect.right = rect.left + kDefaultWidth;
      rect.bottom = rect.top + kDefaultHeight;
    }
  }
  return ClampRectToWorkArea(rect);
}

void LoadPlacement(RECT* rect, bool* visible) {
  const std::wstring ini = IniPath();
  if (ini.empty()) {
    *rect = DefaultRect();
    *visible = true;
    return;
  }
  const int left = GetPrivateProfileIntW(L"lyric", L"left", -100000, ini.c_str());
  const int top = GetPrivateProfileIntW(L"lyric", L"top", -100000, ini.c_str());
  const int right =
      GetPrivateProfileIntW(L"lyric", L"right", -100000, ini.c_str());
  const int bottom =
      GetPrivateProfileIntW(L"lyric", L"bottom", -100000, ini.c_str());
  if (left == -100000 || top == -100000 || right <= left || bottom <= top) {
    *rect = DefaultRect();
  } else {
    rect->left = left;
    rect->top = top;
    rect->right = right;
    rect->bottom = bottom;
    *rect = ClampRectToWorkArea(*rect);
  }
  *visible = GetPrivateProfileIntW(L"lyric", L"visible", 1, ini.c_str()) != 0;
}

void SaveVisible() {
  const std::wstring ini = IniPath();
  if (ini.empty()) return;
  WritePrivateProfileStringW(L"lyric", L"visible", g_visible ? L"1" : L"0",
                             ini.c_str());
}

void SavePlacement() {
  if (!g_frame) return;
  const std::wstring ini = IniPath();
  if (ini.empty()) return;
  RECT rect = {};
  if (!GetWindowRect(g_frame, &rect)) return;
  g_state.r = rect;
  wchar_t value[24] = {};
  struct Entry {
    const wchar_t* key;
    int number;
  };
  const Entry entries[] = {
      {L"left", rect.left},
      {L"top", rect.top},
      {L"right", rect.right},
      {L"bottom", rect.bottom},
  };
  for (const Entry& entry : entries) {
    swprintf_s(value, L"%d", entry.number);
    WritePrivateProfileStringW(L"lyric", entry.key, value, ini.c_str());
  }
  SaveVisible();
}

int IpcInt(WPARAM arg, int command) {
  if (!g_winamp) return -1;
  DWORD_PTR result = 0;
  if (!SendMessageTimeoutW(g_winamp, WM_WA_IPC, arg, command,
                           SMTO_ABORTIFHUNG, 200, &result)) {
    return -1;
  }
  return static_cast<int>(result);
}

std::wstring PlayingTitle() {
  if (!g_winamp) return std::wstring();
  DWORD_PTR result = 0;
  if (!SendMessageTimeoutW(g_winamp, WM_WA_IPC, 0, IPC_GET_PLAYING_TITLE,
                           SMTO_ABORTIFHUNG, 200, &result) ||
      !result) {
    return std::wstring();
  }
  const wchar_t* title = reinterpret_cast<const wchar_t*>(result);
  return title ? std::wstring(title) : std::wstring();
}

// 当前曲目只认本机流地址：http://127.0.0.1:<port>/s/<songId>.mp3
long long PlayingSongId() {
  if (!g_winamp) return 0;
  DWORD_PTR result = 0;
  if (!SendMessageTimeoutW(g_winamp, WM_WA_IPC, 0, IPC_GET_PLAYING_FILENAME,
                           SMTO_ABORTIFHUNG, 200, &result) ||
      !result) {
    return 0;
  }
  const wchar_t* file = reinterpret_cast<const wchar_t*>(result);
  if (!file) return 0;
  const std::wstring path(file);
  const size_t marker = path.find(L"/s/");
  if (marker == std::wstring::npos) return 0;
  size_t index = marker + 3;
  long long id = 0;
  bool digits = false;
  while (index < path.size() && path[index] >= L'0' && path[index] <= L'9') {
    id = id * 10 + (path[index] - L'0');
    digits = true;
    ++index;
  }
  return digits ? id : 0;
}

int PositionMs() {
  const int value = IpcInt(0, IPC_GETOUTPUTTIME);
  return value > 0 ? value : 0;
}

int CurrentPositionMs() {
  if (!g_playing) return g_position_base_ms;
  ULONGLONG elapsed = GetTickCount64() - g_position_tick;
  if (elapsed > 1000) elapsed = 1000;
  return g_position_base_ms + static_cast<int>(elapsed);
}

int ParseIntValue(const std::wstring& text, int fallback) {
  if (text.empty()) return fallback;
  wchar_t* end = nullptr;
  long value = std::wcstol(text.c_str(), &end, 10);
  if (!end || *end != L'\0') return fallback;
  return static_cast<int>(value);
}

void LoadOffset() {
  g_offset_ms = ParseIntValue(
      necloud::config::GetValue(L"lyric", L"offset_ms", L"0"), 0);
  g_offset_ms = std::max(-5000, std::min(g_offset_ms, 5000));
}

void SaveOffset() {
  necloud::config::SetValue(L"lyric", L"offset_ms",
                            std::to_wstring(g_offset_ms));
}

void LoadFontSize() {
  g_font_size = ParseIntValue(
      necloud::config::GetValue(L"lyric", L"font_size", L"20"), 20);
  g_font_size = std::max(14, std::min(g_font_size, 32));
}

void LoadFontFace() {
  g_font_face = necloud::config::GetValue(L"lyric", L"font_face",
                                          L"Microsoft YaHei UI");
  if (g_font_face.empty() ||
      g_font_face.find(L'\uFFFD') != std::wstring::npos) {
    g_font_face = L"Microsoft YaHei UI";
  }
}

void SaveFontSize() {
  necloud::config::SetValue(L"lyric", L"font_size",
                            std::to_wstring(g_font_size));
}

void LoadAlign() {
  g_align_left = ParseIntValue(
                     necloud::config::GetValue(L"lyric", L"align_left", L"0"),
                     0) != 0;
}

void SaveAlign() {
  necloud::config::SetValue(L"lyric", L"align_left",
                            g_align_left ? L"1" : L"0");
}

void LoadBackground() {
  g_bg_anim = ParseIntValue(
      necloud::config::GetValue(L"lyric", L"bg_anim", L"1"), 1);
  g_bg_anim = std::max(0, std::min(g_bg_anim, 1));
  g_bg_intensity = ParseIntValue(
      necloud::config::GetValue(L"lyric", L"bg_intensity", L"45"), 45);
  g_bg_intensity = std::max(0, std::min(g_bg_intensity, 100));
}

void SaveBackground() {
  necloud::config::SetValue(L"lyric", L"bg_anim",
                            std::to_wstring(g_bg_anim));
  necloud::config::SetValue(L"lyric", L"bg_intensity",
                            std::to_wstring(g_bg_intensity));
}

// 换行时用 260 ms 三次方缓出，独立 16 ms 定时器驱动，约 60 fps。
int LineScrollOffset(ULONGLONG elapsed_ms) {
  if (elapsed_ms >= kLineScrollMs) return 0;
  const double t = static_cast<double>(elapsed_ms) / kLineScrollMs;
  const double ease = 1.0 - std::pow(1.0 - t, 3.0);
  return static_cast<int>((1.0 - ease) * kLineScrollPx + 0.5);
}

void StartLineScroll(HWND hwnd) {
  if (!hwnd) return;
  if (GetTickCount64() < g_scroll_hold_until) {
    g_scroll_px = 0;
    return;
  }
  g_line_scroll_active = true;
  g_line_scroll_start = GetTickCount64();
  g_scroll_px = kLineScrollPx;
  SetTimer(hwnd, kLineScrollTimerId, kLineScrollTimerMs, nullptr);
  InvalidateRect(hwnd, nullptr, FALSE);
}

void SeekTo(int time_ms) {
  if (!g_winamp || time_ms < 0) return;
  SendMessageW(g_winamp, WM_WA_IPC, static_cast<WPARAM>(time_ms),
               IPC_JUMPTOTIME);
  necloud::Log("[lyric] seek %d ms", time_ms);
}

bool ParseTimestamp(const std::wstring& tag, int* out_ms) {
  wchar_t* end = nullptr;
  const long minutes = wcstol(tag.c_str(), &end, 10);
  if (!end || *end != L':') return false;
  const long seconds = wcstol(end + 1, &end, 10);
  if (!end || (*end != L'\0' && *end != L'.')) return false;
  int fraction = 0;
  if (*end == L'.') {
    const wchar_t* cursor = end + 1;
    int digits = 0;
    while (*cursor >= L'0' && *cursor <= L'9' && digits < 3) {
      fraction = fraction * 10 + (*cursor - L'0');
      ++cursor;
      ++digits;
    }
    if (*cursor != L'\0') return false;
    if (digits == 2) {
      fraction *= 10;
    } else if (digits == 1) {
      fraction *= 100;
    }
  }
  *out_ms = static_cast<int>(minutes * 60000 + seconds * 1000 + fraction);
  return true;
}

int OffsetFromLrc(const std::wstring& text) {
  const size_t marker = text.find(L"[offset:");
  if (marker == std::wstring::npos) return 0;
  const size_t close = text.find(L']', marker);
  if (close == std::wstring::npos) return 0;
  const std::wstring value = text.substr(marker + 8, close - marker - 8);
  return static_cast<int>(wcstol(value.c_str(), nullptr, 10));
}

// 一行可以有多个时间标签；空文本行（纯标签）直接丢掉。
void ParseLrc(const std::string& utf8, std::map<int, std::wstring>* out) {
  const std::wstring text = necloud::Utf8ToWide(utf8);
  const int offset = OffsetFromLrc(text);
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find(L'\n', start);
    std::wstring line =
        text.substr(start, end == std::wstring::npos ? std::wstring::npos
                                                     : end - start);
    start = end == std::wstring::npos ? text.size() : end + 1;
    if (!line.empty() && line.back() == L'\r') line.pop_back();

    std::vector<int> stamps;
    size_t pos = 0;
    while (pos < line.size() && line[pos] == L'[') {
      const size_t close = line.find(L']', pos);
      if (close == std::wstring::npos) break;
      const std::wstring tag = line.substr(pos + 1, close - pos - 1);
      int ms = 0;
      if (ParseTimestamp(tag, &ms)) stamps.push_back(ms);
      pos = close + 1;
    }
    std::wstring content = line.substr(pos);
    const size_t first = content.find_first_not_of(L" \t");
    if (first == std::wstring::npos) continue;
    content = content.substr(first);
    for (const int stamp : stamps) {
      (*out)[stamp + offset] = content;
    }
  }
}

struct YrcLine {
  int time_ms = 0;
  int duration_ms = 0;
  std::vector<LyricWord> words;
};

// 网易云 YRC：[行开始,行时长](词开始,词时长,0)词...
std::vector<YrcLine> ParseYrc(const std::string& utf8) {
  std::vector<YrcLine> result;
  const std::wstring text = necloud::Utf8ToWide(utf8);
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find(L'\n', start);
    std::wstring line =
        text.substr(start, end == std::wstring::npos ? std::wstring::npos
                                                     : end - start);
    start = end == std::wstring::npos ? text.size() : end + 1;
    if (!line.empty() && line.back() == L'\r') line.pop_back();
    if (line.size() < 3 || line[0] != L'[') continue;
    const size_t close = line.find(L']');
    if (close == std::wstring::npos) continue;

    int line_start = 0;
    int line_duration = 0;
    const std::wstring header = line.substr(1, close - 1);
    if (swscanf_s(header.c_str(), L"%d,%d", &line_start, &line_duration) < 1) {
      continue;
    }

    YrcLine yrc;
    yrc.time_ms = line_start;
    yrc.duration_ms = line_duration;
    size_t pos = close + 1;
    while (pos < line.size()) {
      const size_t open = line.find(L'(', pos);
      if (open == std::wstring::npos) break;
      const size_t right = line.find(L')', open);
      if (right == std::wstring::npos) break;
      int word_start = 0;
      int word_duration = 0;
      int flag = 0;
      const std::wstring token = line.substr(open + 1, right - open - 1);
      if (swscanf_s(token.c_str(), L"%d,%d,%d", &word_start, &word_duration,
                    &flag) >= 2) {
        const size_t text_start = right + 1;
        const size_t next = line.find(L'(', text_start);
        std::wstring word = line.substr(
            text_start, next == std::wstring::npos ? std::wstring::npos
                                                   : next - text_start);
        if (!word.empty()) {
          LyricWord item;
          item.start_ms = word_start;
          item.duration_ms = word_duration;
          item.text = std::move(word);
          yrc.words.push_back(std::move(item));
        }
        pos = next == std::wstring::npos ? line.size() : next;
      } else {
        pos = right + 1;
      }
    }
    if (!yrc.words.empty()) result.push_back(std::move(yrc));
  }
  return result;
}

std::vector<LyricLine> BuildLines(const std::map<int, std::wstring>& lrc,
                                  const std::map<int, std::wstring>& tr,
                                  const std::vector<YrcLine>& yrc) {
  std::vector<LyricLine> lines;
  lines.reserve(lrc.size());
  std::map<int, const YrcLine*> yrc_by_time;
  for (const YrcLine& item : yrc) yrc_by_time[item.time_ms] = &item;
  for (const auto& entry : lrc) {
    LyricLine line;
    line.time_ms = entry.first;
    line.text = entry.second;
    auto found = tr.find(entry.first);
    if (found == tr.end()) {
      // 翻译行常常和原文差 10–50 ms，取最近的一条。
      auto higher = tr.lower_bound(entry.first);
      if (higher != tr.end() && higher->first - entry.first <= 100) {
        found = higher;
      } else if (higher != tr.begin()) {
        auto lower = std::prev(higher);
        if (entry.first - lower->first <= 100) found = lower;
      }
    }
    if (found != tr.end()) line.translation = found->second;
    auto yrc_found = yrc_by_time.find(entry.first);
    if (yrc_found == yrc_by_time.end()) {
      auto higher = yrc_by_time.lower_bound(entry.first);
      if (higher != yrc_by_time.end() &&
          higher->first - entry.first <= 20) {
        yrc_found = higher;
      } else if (higher != yrc_by_time.begin()) {
        auto lower = std::prev(higher);
        if (entry.first - lower->first <= 20) yrc_found = lower;
      }
    }
    if (yrc_found != yrc_by_time.end()) {
      std::wstring joined;
      for (const LyricWord& word : yrc_found->second->words) {
        joined += word.text;
      }
      if (joined == line.text) line.words = yrc_found->second->words;
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

LyricData* FetchLyric(long long song_id) {
  auto* data = new LyricData();
  data->song_id = song_id;
  if (song_id <= 0) {
    data->message = L"等待播放网易云曲目";
    return data;
  }
  int port = necloud::config::Current()->port;
  if (port <= 0 || port > 65535) port = 8787;
  const std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port) +
                           L"/api/lyric?id=" + std::to_wstring(song_id);
  necloud::HttpResponse response;
  std::string error;
  if (!necloud::HttpRequest(L"GET", url, {}, std::string(), &response,
                            &error) ||
      response.status != 200) {
    data->message = L"歌词获取失败";
    return data;
  }
  cJSON* root = cJSON_ParseWithLength(response.body.data(), response.body.size());
  if (!root) {
    data->message = L"歌词解析失败";
    return data;
  }
  data->ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "ok"));
  data->nolyric =
      cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "nolyric"));
  if (!data->ok) {
    data->message = L"歌词获取失败";
    cJSON_Delete(root);
    return data;
  }
  cJSON* lrc_value = cJSON_GetObjectItemCaseSensitive(root, "lrc");
  cJSON* tlyric_value = cJSON_GetObjectItemCaseSensitive(root, "tlyric");
  cJSON* yrc_value = cJSON_GetObjectItemCaseSensitive(root, "yrc");
  const std::string lrc =
      cJSON_IsString(lrc_value) ? lrc_value->valuestring : std::string();
  const std::string tlyric =
      cJSON_IsString(tlyric_value) ? tlyric_value->valuestring : std::string();
  const std::string yrc =
      cJSON_IsString(yrc_value) ? yrc_value->valuestring : std::string();
  cJSON_Delete(root);

  std::map<int, std::wstring> original;
  std::map<int, std::wstring> translated;
  ParseLrc(lrc, &original);
  if (!tlyric.empty()) ParseLrc(tlyric, &translated);
  data->lines = BuildLines(original, translated, ParseYrc(yrc));
  if (data->nolyric) {
    data->message = L"纯音乐，请欣赏";
  } else if (data->lines.empty()) {
    data->message = L"暂无歌词";
  }
  return data;
}

void LyricWorker() {
  for (;;) {
    long long song_id = 0;
    {
      std::unique_lock<std::mutex> lock(g_worker_mutex);
      g_worker_cv.wait(lock, [] { return g_worker_stop || g_pending_song != 0; });
      if (g_worker_stop) return;
      song_id = g_pending_song;
      g_pending_song = 0;
    }
    LyricData* data = FetchLyric(song_id);
    HWND target = g_child;
    if (!target) {
      delete data;
      continue;
    }
    if (!PostMessageW(target, kLyricReadyMessage, 0,
                      reinterpret_cast<LPARAM>(data))) {
      delete data;
    }
  }
}

void RequestLyric(long long song_id) {
  {
    std::lock_guard<std::mutex> lock(g_worker_mutex);
    g_pending_song = song_id;
  }
  g_worker_cv.notify_one();
}

int CurrentLineIndex(int position_ms) {
  if (g_lyric.lines.empty()) return -1;
  int low = 0;
  int high = static_cast<int>(g_lyric.lines.size());
  while (low < high) {
    const int mid = (low + high) / 2;
    if (g_lyric.lines[mid].time_ms <= position_ms) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return low - 1;
}

void ApplyOffsetDelta(HWND hwnd, int delta_ms) {
  g_offset_ms = std::max(-5000, std::min(g_offset_ms + delta_ms, 5000));
  SaveOffset();
  g_current_line = CurrentLineIndex(PositionMs() + g_offset_ms);
  g_scroll_px = 0;
  if (hwnd) InvalidateRect(hwnd, nullptr, TRUE);
  necloud::Log("[lyric] offset %d ms", g_offset_ms);
}

void CreateFonts() {
  const int lyric = std::max(14, std::min(g_font_size, 32));
  const int small_size = std::max(11, lyric - 7);
  const int context_size = std::max(9, lyric - 12);
  g_context_px = context_size;
  if (!g_font_title) {
    g_font_title = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE,
                               g_font_face.c_str());
  }
  if (!g_font_lyric) {
    g_font_lyric = CreateFontW(-lyric, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
                               FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE,
                               g_font_face.c_str());
  }
  if (!g_font_line) {
    g_font_line = CreateFontW(-small_size, 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                              FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE,
                              g_font_face.c_str());
  }
  if (!g_font_context) {
    g_font_context = CreateFontW(-context_size, 0, 0, 0, FW_NORMAL, FALSE,
                                 FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE,
                                 g_font_face.c_str());
  }
}

void DestroyFonts() {
  if (g_font_title) {
    DeleteObject(g_font_title);
    g_font_title = nullptr;
  }
  if (g_font_lyric) {
    DeleteObject(g_font_lyric);
    g_font_lyric = nullptr;
  }
  if (g_font_line) {
    DeleteObject(g_font_line);
    g_font_line = nullptr;
  }
  if (g_font_context) {
    DeleteObject(g_font_context);
    g_font_context = nullptr;
  }
}

int ClampByte(int value) {
  return value < 0 ? 0 : (value > 255 ? 255 : value);
}

void DestroyBackgroundCache() {
  if (g_bg_dc) {
    DeleteDC(g_bg_dc);
    g_bg_dc = nullptr;
  }
  if (g_bg_bitmap) {
    DeleteObject(g_bg_bitmap);
    g_bg_bitmap = nullptr;
  }
  g_bg_w = 0;
  g_bg_h = 0;
  g_bg_cached_generation = -1;
}

void DestroyGlowCache() {
  if (g_glow_a_dc) {
    DeleteDC(g_glow_a_dc);
    g_glow_a_dc = nullptr;
  }
  if (g_glow_a_bitmap) {
    DeleteObject(g_glow_a_bitmap);
    g_glow_a_bitmap = nullptr;
  }
  if (g_glow_b_dc) {
    DeleteDC(g_glow_b_dc);
    g_glow_b_dc = nullptr;
  }
  if (g_glow_b_bitmap) {
    DeleteObject(g_glow_b_bitmap);
    g_glow_b_bitmap = nullptr;
  }
  g_glow_generation = -1;
}

void InvalidateBackgroundCache() {
  ++g_bg_generation;
  g_bg_cached_generation = -1;
  g_glow_generation = -1;
}

void BuildGlowCache() {
  if (g_glow_a_dc && g_glow_generation == g_bg_generation) return;
  DestroyGlowCache();

  constexpr int kSize = 256;
  BITMAPINFO info = {};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = kSize;
  info.bmiHeader.biHeight = -kSize;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  auto make = [&](COLORREF color, HBITMAP* bitmap, HDC* dc) {
    void* bits = nullptr;
    *bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!*bitmap || !bits) return;
    *dc = CreateCompatibleDC(nullptr);
    if (!*dc) return;
    SelectObject(*dc, *bitmap);
    uint32_t* pixels = static_cast<uint32_t*>(bits);
    for (int y = 0; y < kSize; ++y) {
      for (int x = 0; x < kSize; ++x) {
        const double dx = (x - (kSize - 1) * 0.5) / (kSize * 0.5);
        const double dy = (y - (kSize - 1) * 0.5) / (kSize * 0.5);
        const double r2 = dx * dx + dy * dy;
        const double falloff = r2 >= 1.0 ? 0.0 : (1.0 - r2) * (1.0 - r2);
        const int alpha = static_cast<int>(falloff * 255.0 + 0.5);
        const int r = GetRValue(color) * alpha / 255;
        const int g = GetGValue(color) * alpha / 255;
        const int b = GetBValue(color) * alpha / 255;
        pixels[y * kSize + x] =
            (static_cast<uint32_t>(alpha) << 24) |
            (static_cast<uint32_t>(r) << 16) |
            (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
      }
    }
  };

  make(Blend(g_theme.current, RGB(255, 255, 255), 0.35), &g_glow_a_bitmap,
       &g_glow_a_dc);
  make(Blend(g_theme.background, g_theme.text, 0.55), &g_glow_b_bitmap,
       &g_glow_b_dc);
  g_glow_generation = g_bg_generation;
}

void BuildBackgroundCache(int width, int height) {
  if (g_bg_dc && g_bg_w == width && g_bg_h == height &&
      g_bg_cached_generation == g_bg_generation) {
    return;
  }
  DestroyBackgroundCache();

  BITMAPINFO info = {};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  g_bg_bitmap =
      CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!g_bg_bitmap || !bits) return;
  g_bg_dc = CreateCompatibleDC(nullptr);
  if (!g_bg_dc) return;
  SelectObject(g_bg_dc, g_bg_bitmap);
  g_bg_w = width;
  g_bg_h = height;

  const double intensity = g_bg_intensity / 100.0;
  const COLORREF top = Blend(g_theme.background, RGB(0, 0, 0), 0.30);
  const COLORREF middle =
      Blend(g_theme.background, RGB(255, 255, 255), 0.10);
  const COLORREF bottom = Blend(g_theme.background, RGB(0, 0, 0), 0.18);
  const COLORREF accent =
      Blend(g_theme.background, g_theme.current, 0.34);
  const COLORREF accent2 =
      Blend(g_theme.background, g_theme.text, 0.18);

  uint32_t* pixels = static_cast<uint32_t*>(bits);
  for (int y = 0; y < height; ++y) {
    const double fy = height > 1 ? static_cast<double>(y) / (height - 1) : 0.0;
    for (int x = 0; x < width; ++x) {
      const double fx = width > 1 ? static_cast<double>(x) / (width - 1) : 0.0;
      COLORREF color = fy < 0.5 ? Blend(top, middle, fy * 2.0)
                                : Blend(middle, bottom, (fy - 0.5) * 2.0);

      color = Blend(color, accent2, fx * (0.04 + 0.10 * intensity));

      const double wash =
          std::max(0.0, std::min(fx * 0.55 + fy * 0.45 - 0.10, 1.0));
      color = Blend(color, accent, wash * (0.14 + 0.28 * intensity));

      const double wash2 = std::max(
          0.0, std::min((1.0 - fx) * 0.60 + (1.0 - fy) * 0.40 - 0.25, 1.0));
      color = Blend(color, accent2, wash2 * (0.10 + 0.22 * intensity));

      const double lx = fx - 0.30;
      const double ly = fy - 0.26;
      const double light =
          std::max(0.0, 1.0 - std::sqrt(lx * lx + ly * ly) * 1.7);
      color = Blend(color, Blend(g_theme.background, RGB(255, 255, 255), 0.22),
                    light * 0.14 * intensity);

      const double sx = fx - 0.74;
      const double sy = fy - 0.78;
      const double shadow =
          std::max(0.0, 1.0 - std::sqrt(sx * sx + sy * sy) * 1.7);
      color = Blend(color, RGB(0, 0, 0), shadow * 0.12 * intensity);

      const double dx = (fx - 0.5) * 2.0;
      const double dy = (fy - 0.5) * 2.0;
      const double vignette = std::sqrt(dx * dx + dy * dy) / 1.41421356237;
      color = Blend(color, RGB(0, 0, 0), vignette * vignette * 0.30);

      uint32_t hash =
          (static_cast<uint32_t>(x) * 374761393u +
           static_cast<uint32_t>(y) * 668265263u) ^
          0x9E3779B9u;
      hash = (hash ^ (hash >> 13)) * 1274126177u;
      int grain = static_cast<int>(hash % 15) - 7;
      if ((x + y) % 9 == 0) grain -= 3;
      if ((x - y) % 19 == 0) grain += 3;
      const uint32_t mottle_hash =
          (static_cast<uint32_t>(x / 7) * 73856093u) ^
          (static_cast<uint32_t>(y / 7) * 19349663u);
      grain += (static_cast<int>(mottle_hash % 9) - 4) / 2;

      const int r = ClampByte(static_cast<int>(GetRValue(color)) + grain);
      const int g = ClampByte(static_cast<int>(GetGValue(color)) + grain);
      const int b = ClampByte(static_cast<int>(GetBValue(color)) + grain);
      pixels[y * width + x] = (static_cast<uint32_t>(r) << 16) |
                              (static_cast<uint32_t>(g) << 8) |
                              static_cast<uint32_t>(b);
    }
  }
  g_bg_cached_generation = g_bg_generation;
}

void DrawAnimatedBackground(HDC dc, int width, int height) {
  BuildBackgroundCache(width, height);
  if (!g_bg_dc) return;
  BitBlt(dc, 0, 0, width, height, g_bg_dc, 0, 0, SRCCOPY);
  if (g_classic_skin || g_bg_anim <= 0 || g_bg_intensity <= 0) return;

  BuildGlowCache();
  if (!g_glow_a_dc || !g_glow_b_dc) return;
  if (g_anim_start == 0) g_anim_start = GetTickCount64();

  const ULONGLONG elapsed = GetTickCount64() - g_anim_start;
  const double speed = 0.00020 + 0.00007 * (g_bg_intensity / 100.0);
  const double phase1 = elapsed * speed;
  const double phase2 = elapsed * speed * 0.73 + 2.4;
  const int glow_size = std::max(width, height) * 4 / 5;
  const int base_alpha = 18 + g_bg_intensity * 40 / 100;
  const double breathe = 0.85 + 0.15 * std::sin(elapsed * 0.0011);
  const int alpha = static_cast<int>(base_alpha * breathe);

  auto draw = [&](HDC source, int cx, int cy, int sw, int sh, int a) {
    if (!source || a <= 0) return;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, static_cast<BYTE>(a),
                           AC_SRC_ALPHA};
    AlphaBlend(dc, cx - sw / 2, cy - sh / 2, sw, sh, source, 0, 0, 256, 256,
               blend);
  };

  const int band_width = width * 13 / 10;
  const int band_height = height * 45 / 100;
  const int band_x = width / 2 + static_cast<int>(
                                      std::sin(phase1 * 0.55) * width * 0.45);
  const int band_y = height * 30 / 100 + static_cast<int>(
                                           std::cos(phase1 * 0.47) * height *
                                           0.12);
  draw(g_glow_b_dc, band_x, band_y, band_width, band_height, alpha / 3);

  const int x1 = width / 2 +
                 static_cast<int>(std::sin(phase1) * width * 0.38);
  const int y1 = height / 2 +
                 static_cast<int>(std::cos(phase1 * 0.83) * height * 0.35);
  const int x2 = width / 2 +
                 static_cast<int>(std::cos(phase2) * width * 0.34);
  const int y2 = height / 2 +
                 static_cast<int>(std::sin(phase2 * 0.91) * height * 0.38);
  draw(g_glow_a_dc, x1, y1, glow_size, glow_size, alpha);
  draw(g_glow_b_dc, x2, y2, glow_size * 4 / 5, glow_size * 4 / 5,
       alpha * 3 / 4);
}

void UpdateAnimationTimer(HWND hwnd) {
  if (!hwnd) hwnd = g_child;
  const bool want = hwnd && g_bg_anim > 0 && g_bg_intensity > 0 &&
                    !g_classic_skin;
  if (want && !g_anim_timer) {
    SetTimer(hwnd, kAnimTimerId, kAnimTimerMs, nullptr);
    g_anim_timer = true;
  } else if (!want && g_anim_timer) {
    KillTimer(hwnd, kAnimTimerId);
    g_anim_timer = false;
  }
}

int ContextRowHeight() { return std::max(18, g_context_px + 12); }

struct KaraokeUnit {
  std::wstring text;
  int start_ms = 0;
  int duration_ms = 0;
};

struct KaraokeGlyph {
  std::wstring text;
  int x = 0;
  int y = 0;
  int w = 0;
  int row = 0;
};

struct KaraokeLayout {
  std::vector<KaraokeGlyph> glyphs;
  int rows = 0;
  int line_height = 0;
  int height = 0;
};

bool IsHighSurrogate(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool IsLowSurrogate(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

bool IsWideGlyph(wchar_t c) {
  return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) ||
         (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
         (c >= 0xFF00 && c <= 0xFFEF);
}

std::vector<std::wstring> SplitGraphemes(const std::wstring& text) {
  std::vector<std::wstring> parts;
  parts.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (IsHighSurrogate(text[i]) && i + 1 < text.size() &&
        IsLowSurrogate(text[i + 1])) {
      parts.push_back(text.substr(i, 2));
      ++i;
    } else {
      parts.push_back(std::wstring(1, text[i]));
    }
  }
  return parts;
}

double KaraokeWeight(const std::wstring& part) {
  if (part == L" " || part == L"\t") return 0.25;
  return 1.0;
}

std::vector<KaraokeUnit> BuildKaraokeUnits(const LyricLine& line,
                                           int next_time_ms) {
  const std::vector<std::wstring> parts = SplitGraphemes(line.text);
  if (parts.empty()) return {};

  if (!line.words.empty()) {
    std::wstring joined;
    for (const LyricWord& word : line.words) joined += word.text;
    if (joined == line.text) {
      std::vector<KaraokeUnit> units;
      units.reserve(parts.size());
      for (const LyricWord& word : line.words) {
        const std::vector<std::wstring> word_parts =
            SplitGraphemes(word.text);
        double total = 0.0;
        for (const std::wstring& part : word_parts) total += KaraokeWeight(part);
        if (total <= 0.0) continue;
        const int duration = std::max(1, word.duration_ms);
        double acc = 0.0;
        for (const std::wstring& part : word_parts) {
          const int begin =
              word.start_ms + static_cast<int>(duration * acc / total + 0.5);
          acc += KaraokeWeight(part);
          const int end =
              word.start_ms + static_cast<int>(duration * acc / total + 0.5);
          units.push_back({part, begin, std::max(1, end - begin)});
        }
      }
      if (units.size() == parts.size()) return units;
    }
  }

  const int start = line.time_ms;
  int end = next_time_ms > start ? next_time_ms
                                 : start + std::max(3000,
                                                    static_cast<int>(
                                                        parts.size()) * 200);
  const int cap = std::max(2000, static_cast<int>(parts.size()) * 220);
  if (end - start > cap) end = start + cap;
  const int duration = std::max(1, end - start);
  double total = 0.0;
  for (const std::wstring& part : parts) total += KaraokeWeight(part);
  if (total <= 0.0) total = static_cast<double>(parts.size());

  std::vector<KaraokeUnit> units;
  units.reserve(parts.size());
  double acc = 0.0;
  for (const std::wstring& part : parts) {
    const int begin =
        start + static_cast<int>(duration * acc / total + 0.5);
    acc += KaraokeWeight(part);
    const int finish =
        start + static_cast<int>(duration * acc / total + 0.5);
    units.push_back({part, begin, std::max(1, finish - begin)});
  }
  return units;
}

KaraokeLayout BuildKaraokeLayout(HDC dc, HFONT font, const std::wstring& text,
                                 const std::vector<KaraokeUnit>& units,
                                 int max_width, bool align_left) {
  KaraokeLayout layout;
  const std::vector<std::wstring> parts = SplitGraphemes(text);
  if (parts.empty() || parts.size() != units.size() || max_width <= 0) {
    return layout;
  }

  HGDIOBJ old_font = SelectObject(dc, font);
  TEXTMETRICW metrics = {};
  GetTextMetricsW(dc, &metrics);
  layout.line_height =
      std::max<int>(metrics.tmHeight + metrics.tmExternalLeading, 12);
  layout.glyphs.resize(parts.size());

  auto measure = [&](size_t begin, size_t end) {
    int width = 0;
    for (size_t i = begin; i < end; ++i) {
      SIZE size = {};
      GetTextExtentPoint32W(dc, parts[i].c_str(),
                            static_cast<int>(parts[i].size()), &size);
      width += size.cx;
    }
    return width;
  };

  std::vector<int> row_begin;
  std::vector<int> row_end;
  std::vector<int> row_width;
  int x = 0;
  int y = 0;
  int row = 0;
  int row_start = 0;
  size_t index = 0;
  while (index < parts.size()) {
    size_t end = index;
    if (parts[index] == L" " || parts[index] == L"\t" ||
        IsWideGlyph(parts[index][0])) {
      end = index + 1;
    } else {
      while (end < parts.size() && parts[end] != L" " &&
             parts[end] != L"\t" && !IsWideGlyph(parts[end][0])) {
        ++end;
      }
    }

    int atom_width = measure(index, end);
    if (x > 0 && x + atom_width > max_width) {
      row_begin.push_back(row_start);
      row_end.push_back(static_cast<int>(index));
      row_width.push_back(x);
      row_start = static_cast<int>(index);
      x = 0;
      y += layout.line_height;
      ++row;
    }
    if (x == 0 && atom_width > max_width && end - index > 1) {
      end = index + 1;
    }

    for (size_t i = index; i < end; ++i) {
      SIZE size = {};
      GetTextExtentPoint32W(dc, parts[i].c_str(),
                            static_cast<int>(parts[i].size()), &size);
      KaraokeGlyph glyph;
      glyph.text = parts[i];
      glyph.x = x;
      glyph.y = y;
      glyph.w = size.cx;
      glyph.row = row;
      layout.glyphs[i] = std::move(glyph);
      x += size.cx;
    }
    index = end;
  }

  row_begin.push_back(row_start);
  row_end.push_back(static_cast<int>(parts.size()));
  row_width.push_back(x);
  layout.rows = row + 1;
  layout.height = layout.rows * layout.line_height;

  if (!align_left) {
    for (int r = 0; r < layout.rows; ++r) {
      const int offset = (max_width - row_width[r]) / 2;
      if (offset <= 0) continue;
      for (int i = row_begin[r]; i < row_end[r]; ++i) {
        layout.glyphs[i].x += offset;
      }
    }
  }

  SelectObject(dc, old_font);
  return layout;
}

int g_karaoke_line = -1;
long long g_karaoke_song = 0;
int g_karaoke_width = 0;
int g_karaoke_size = 0;
bool g_karaoke_left = false;
std::wstring g_karaoke_face;
std::wstring g_karaoke_text;
std::vector<KaraokeUnit> g_karaoke_units;
KaraokeLayout g_karaoke_layout;

void InvalidateKaraokeCache() { g_karaoke_line = -1; }

void ClampManualScroll() {
  const int count = static_cast<int>(g_lyric.lines.size());
  if (count == 0) {
    g_manual_scroll = 0;
    return;
  }
  int index = g_current_line;
  if (index < 0) index = 0;
  index = std::min(index, count - 1);
  const int row_height = ContextRowHeight();
  const int max_up = index * row_height;
  const int max_down = (count - 1 - index) * row_height;
  g_manual_scroll = std::max(-max_down, std::min(g_manual_scroll, max_up));
}

void CancelManualReturn(HWND hwnd) {
  if (!g_manual_return_active) return;
  g_manual_return_active = false;
  KillTimer(hwnd, kManualReturnTimerId);
}

void StartManualReturn(HWND hwnd) {
  if (g_manual_scroll == 0 || g_manual_return_active) return;
  g_manual_return_active = true;
  g_manual_return_from = g_manual_scroll;
  g_manual_return_start = GetTickCount64();
  SetTimer(hwnd, kManualReturnTimerId, 15, nullptr);
}

void PaintLyric(HWND hwnd) {
  PAINTSTRUCT ps = {};
  HDC dc = BeginPaint(hwnd, &ps);
  RECT client = {};
  GetClientRect(hwnd, &client);
  const int width = client.right - client.left;
  const int height = client.bottom - client.top;
  if (width <= 0 || height <= 0) {
    EndPaint(hwnd, &ps);
    return;
  }

  HDC memory = CreateCompatibleDC(dc);
  HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
  HGDIOBJ old_bitmap = SelectObject(memory, bitmap);

  DrawAnimatedBackground(memory, width, height);

  HPEN border = CreatePen(PS_SOLID, 1, Blend(g_theme.background, g_theme.text, 0.3));
  HGDIOBJ old_pen = SelectObject(memory, border);
  HGDIOBJ old_brush = SelectObject(memory, GetStockObject(NULL_BRUSH));
  Rectangle(memory, 0, 0, width, height);
  SelectObject(memory, old_brush);
  SelectObject(memory, old_pen);
  DeleteObject(border);

  SetBkMode(memory, TRANSPARENT);
  const UINT text_align = g_align_left ? DT_LEFT : DT_CENTER;

  // 顶部：当前曲目
  std::wstring title = PlayingTitle();
  if (title.empty()) title = L"未在播放";
  RECT header = {14, 6, width - 14, 26};
  SetTextColor(memory, g_theme.header);
  HGDIOBJ old_font = SelectObject(memory, g_font_title);
  DrawTextW(memory, title.c_str(), -1, &header,
            DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

  const int center_top = 30;
  const int center_bottom = height - 12;
  RECT center = {12, center_top, width - 12, center_bottom};

  const bool has_lines = g_lyric.ok && !g_lyric.lines.empty();
  g_row_rects.clear();
  if (has_lines) {
    int index = g_current_line;
    if (index < 0) index = 0;  // 前奏：显示第一句
    index = std::min(index, static_cast<int>(g_lyric.lines.size()) - 1);
    const LyricLine& line = g_lyric.lines[index];

    const int next_time = index + 1 < static_cast<int>(g_lyric.lines.size())
                              ? g_lyric.lines[index + 1].time_ms
                              : 0;
    const int karaoke_width = center.right - center.left;
    if (g_karaoke_line != index || g_karaoke_song != g_lyric.song_id ||
        g_karaoke_width != karaoke_width || g_karaoke_size != g_font_size ||
        g_karaoke_left != g_align_left || g_karaoke_face != g_font_face ||
        g_karaoke_text != line.text) {
      g_karaoke_units = BuildKaraokeUnits(line, next_time);
      g_karaoke_layout =
          BuildKaraokeLayout(memory, g_font_lyric, line.text,
                             g_karaoke_units, karaoke_width, g_align_left);
      g_karaoke_line = index;
      g_karaoke_song = g_lyric.song_id;
      g_karaoke_width = karaoke_width;
      g_karaoke_size = g_font_size;
      g_karaoke_left = g_align_left;
      g_karaoke_face = g_font_face;
      g_karaoke_text = line.text;
    }
    const std::vector<KaraokeUnit>& units = g_karaoke_units;
    const KaraokeLayout& layout = g_karaoke_layout;
    const int text_height =
        layout.height > 0 ? layout.height : (std::min(g_font_size, 32) + 6);

    int translation_height = 0;
    if (!line.translation.empty()) {
      RECT translation_measure = center;
      SelectObject(memory, g_font_line);
      DrawTextW(memory, line.translation.c_str(), -1, &translation_measure,
                text_align | DT_WORDBREAK | DT_CALCRECT);
      translation_height = translation_measure.bottom - translation_measure.top;
    }

    const int block_gap = translation_height > 0 ? 8 : 0;
    const int block_height = text_height + block_gap + translation_height;
    const int available = static_cast<int>(center.bottom - center.top);
    const int block_top =
        center.top + std::max(0, (available - block_height) / 2) + g_scroll_px +
        g_manual_scroll;

    if (!layout.glyphs.empty()) {
      const COLORREF dim =
          Blend(g_theme.current, g_theme.background, 0.30);
      const int position = CurrentPositionMs();
      SelectObject(memory, g_font_lyric);
      for (size_t i = 0; i < layout.glyphs.size() && i < units.size(); ++i) {
        const KaraokeGlyph& glyph = layout.glyphs[i];
        if (glyph.text == L" " || glyph.text == L"\t") continue;
        const int x = center.left + glyph.x;
        const int y = block_top + glyph.y;
        const int glyph_len = static_cast<int>(glyph.text.size());
        const KaraokeUnit& unit = units[i];
        if (position >= unit.start_ms + unit.duration_ms) {
          SetTextColor(memory, g_theme.current);
          TextOutW(memory, x, y, glyph.text.c_str(), glyph_len);
          continue;
        }
        if (position <= unit.start_ms) {
          SetTextColor(memory, dim);
          TextOutW(memory, x, y, glyph.text.c_str(), glyph_len);
          continue;
        }

        SetTextColor(memory, dim);
        TextOutW(memory, x, y, glyph.text.c_str(), glyph_len);

        const int progress = (position - unit.start_ms) * 1000 /
                             std::max(1, unit.duration_ms);
        SetTextColor(memory, g_theme.current);
        RECT clip = {x, y, x + glyph.w * progress / 1000,
                     y + layout.line_height};
        ExtTextOutW(memory, x, y, ETO_CLIPPED, &clip, glyph.text.c_str(),
                    static_cast<UINT>(glyph.text.size()), nullptr);
      }
    } else {
      RECT text_rect = {center.left, block_top, center.right,
                        block_top + text_height};
      SetTextColor(memory, g_theme.current);
      SelectObject(memory, g_font_lyric);
      DrawTextW(memory, line.text.c_str(), -1, &text_rect,
                text_align | DT_WORDBREAK | DT_EDITCONTROL);
    }
    RECT text_hit = {center.left, block_top, center.right,
                     block_top + text_height};
    g_row_rects.push_back({index, text_hit});

    if (!line.translation.empty()) {
      RECT tr_rect = {center.left, block_top + text_height + block_gap,
                      center.right,
                      block_top + text_height + block_gap + translation_height};
      SelectObject(memory, g_font_line);
      SetTextColor(memory, g_theme.translation);
      DrawTextW(memory, line.translation.c_str(), -1, &tr_rect,
                text_align | DT_WORDBREAK | DT_EDITCONTROL);
    }

    // 上下文行：按窗口高度自动铺满。窗口拉高就自然显示更多行，
    // 行高跟随字号（font_size + 2）。
    const int row_height = ContextRowHeight();
    SelectObject(memory, g_font_context);
    SetTextColor(memory, g_theme.dim);

    int y = block_top - row_height;
    for (int i = index - 1; i >= 0; --i) {
      RECT row = {center.left, y, center.right, y + row_height - 2};
      if (row.top < center.top) break;
      DrawTextW(memory, g_lyric.lines[i].text.c_str(), -1, &row,
                text_align | DT_SINGLELINE | DT_END_ELLIPSIS);
      g_row_rects.push_back({i, row});
      y -= row_height;
    }

    y = block_top + block_height + 8;
    for (int i = index + 1; i < static_cast<int>(g_lyric.lines.size()); ++i) {
      RECT row = {center.left, y, center.right, y + row_height - 2};
      if (row.bottom > center.bottom) break;
      DrawTextW(memory, g_lyric.lines[i].text.c_str(), -1, &row,
                text_align | DT_SINGLELINE | DT_END_ELLIPSIS);
      g_row_rects.push_back({i, row});
      y += row_height;
    }
  } else {
    std::wstring message = g_lyric.message;
    if (message.empty()) message = L"等待播放网易云曲目";
    SelectObject(memory, g_font_line);
    SetTextColor(memory, g_theme.dim);
    RECT message_rect = center;
    DrawTextW(memory, message.c_str(), -1, &message_rect,
              text_align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }

  SelectObject(memory, old_font);
  BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
  SelectObject(memory, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(memory);
  EndPaint(hwnd, &ps);
}

LRESULT CALLBACK LyricProc(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      CreateFonts();
      SetTimer(hwnd, kLyricTimerId, kSyncTimerMs, nullptr);
      UpdateAnimationTimer(hwnd);
      return 0;
    case WM_TIMER:
      if (wparam == kLyricTimerId) {
        const long long playing = PlayingSongId();
        if (playing != g_lyric.song_id && playing != g_requested_song) {
          g_requested_song = playing;
          RequestLyric(playing);
        }
        const int position = PositionMs() + g_offset_ms;
        g_position_base_ms = position;
        g_position_tick = GetTickCount64();
        g_playing = IpcInt(0, IPC_ISPLAYING) == 1;
        const int index = CurrentLineIndex(position);
        if (index != g_current_line) {
          g_current_line = index;
          StartLineScroll(hwnd);
        }
        if (g_manual_scroll != 0 && !g_manual_return_active &&
            GetTickCount64() >= g_manual_scroll_deadline) {
          StartManualReturn(hwnd);
        }
        return 0;
      }
      if (wparam == kManualReturnTimerId) {
        const ULONGLONG elapsed = GetTickCount64() - g_manual_return_start;
        if (elapsed >= kManualReturnMs) {
          g_manual_scroll = 0;
          g_manual_return_active = false;
          KillTimer(hwnd, kManualReturnTimerId);
          necloud::Log("[lyric] manual scroll reset");
        } else {
          const double t =
              static_cast<double>(elapsed) / kManualReturnMs;
          const double ease = 1.0 - std::pow(1.0 - t, 3.0);
          g_manual_scroll = static_cast<int>(
              std::lround(g_manual_return_from * (1.0 - ease)));
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (wparam == kAnimTimerId) {
        if (g_classic_skin) return 0;
        const bool dragging =
            GetCapture() != nullptr ||
            (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (!dragging && g_visible && IsWindowVisible(hwnd)) {
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      }
      if (wparam == kLineScrollTimerId) {
        const ULONGLONG elapsed = GetTickCount64() - g_line_scroll_start;
        g_scroll_px = LineScrollOffset(elapsed);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (g_scroll_px == 0 || elapsed >= kLineScrollMs) {
          g_scroll_px = 0;
          g_line_scroll_active = false;
          KillTimer(hwnd, kLineScrollTimerId);
        }
        return 0;
      }
      break;
    case kLyricReadyMessage: {
      auto* data = reinterpret_cast<LyricData*>(lparam);
      if (data) {
        if (data->song_id == PlayingSongId()) {
          g_lyric = std::move(*data);
          InvalidateKaraokeCache();
          g_manual_scroll = 0;
          g_wheel_remainder = 0;
          g_scroll_hold_until = 0;
          CancelManualReturn(hwnd);
          if (g_line_scroll_active) {
            g_line_scroll_active = false;
            KillTimer(hwnd, kLineScrollTimerId);
          }
          g_scroll_px = 0;
          g_current_line = -1;
          if (g_requested_song == data->song_id) g_requested_song = 0;
          InvalidateRect(hwnd, nullptr, TRUE);
        }
        delete data;
      }
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      PaintLyric(hwnd);
      return 0;
    case WM_SIZE:
      ClampManualScroll();
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_MOUSEWHEEL: {
      if (g_lyric.lines.empty()) return 0;
      CancelManualReturn(hwnd);
      const int delta = static_cast<short>(HIWORD(wparam));
      g_wheel_remainder += delta * ContextRowHeight();
      const int step = g_wheel_remainder / WHEEL_DELTA;
      g_wheel_remainder -= step * WHEEL_DELTA;
      g_manual_scroll += step;
      ClampManualScroll();
      g_manual_scroll_deadline = GetTickCount64() + kManualScrollIdleMs;
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_LBUTTONDBLCLK: {
      // 双击某一句跳到该句时间；点在空白处则跳到当前行。
      const POINT point = {static_cast<short>(LOWORD(lparam)),
                           static_cast<short>(HIWORD(lparam))};
      int target = -1;
      for (const auto& row : g_row_rects) {
        if (PtInRect(&row.second, point)) {
          target = row.first;
          break;
        }
      }
      if (target < 0) target = g_current_line >= 0 ? g_current_line : 0;
      if (target >= 0 &&
          target < static_cast<int>(g_lyric.lines.size())) {
        SeekTo(g_lyric.lines[target].time_ms);
        g_manual_scroll = 0;
        g_wheel_remainder = 0;
        CancelManualReturn(hwnd);
        if (g_line_scroll_active) {
          g_line_scroll_active = false;
          KillTimer(hwnd, kLineScrollTimerId);
        }
        g_current_line = target;
        g_scroll_px = 0;
        // 跳转后目标行直接居中，不播放入场滚动。
        g_scroll_hold_until = GetTickCount64() + 300;
        InvalidateRect(hwnd, nullptr, TRUE);
      }
      return 0;
    }
    case WM_RBUTTONUP: {
      HMENU menu = CreatePopupMenu();
      if (!menu) return 0;
      AppendMenuW(menu, MF_STRING, 1, L"歌词提前 0.2 秒");
      AppendMenuW(menu, MF_STRING, 2, L"歌词延后 0.2 秒");
      AppendMenuW(menu, MF_STRING, 3, L"重置偏移");
      AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
      AppendMenuW(menu, MF_STRING, 4, L"字号 +");
      AppendMenuW(menu, MF_STRING, 5, L"字号 -");
      AppendMenuW(menu, MF_STRING | (g_align_left ? MF_CHECKED : 0), 6,
                  L"左对齐");
      POINT point = {};
      GetCursorPos(&point);
      const int command =
          TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x,
                         point.y, 0, hwnd, nullptr);
      DestroyMenu(menu);
      if (command == 1) {
        ApplyOffsetDelta(hwnd, 200);
      } else if (command == 2) {
        ApplyOffsetDelta(hwnd, -200);
      } else if (command == 3) {
        ApplyOffsetDelta(hwnd, -g_offset_ms);
      } else if (command == 4 || command == 5) {
        g_font_size += command == 4 ? 2 : -2;
        g_font_size = std::max(14, std::min(g_font_size, 32));
        DestroyFonts();
        CreateFonts();
        SaveFontSize();
        InvalidateRect(hwnd, nullptr, TRUE);
        necloud::Log("[lyric] font size %d", g_font_size);
      } else if (command == 6) {
        g_align_left = !g_align_left;
        SaveAlign();
        InvalidateRect(hwnd, nullptr, TRUE);
        necloud::Log("[lyric] align=%s", g_align_left ? "left" : "center");
      }
      return 0;
    }
    case WM_CLOSE:
      if (g_frame && g_visible) {
        g_visible = false;
        ShowWindow(g_frame, SW_HIDE);
        SaveVisible();
      }
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kLyricTimerId);
      KillTimer(hwnd, kManualReturnTimerId);
      KillTimer(hwnd, kAnimTimerId);
      KillTimer(hwnd, kLineScrollTimerId);
      DestroyFonts();
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK FrameSubclassProc(HWND hwnd, UINT message, WPARAM wparam,
                                   LPARAM lparam, UINT_PTR subclass_id,
                                   DWORD_PTR ref_data) {
  if (message == WM_MOUSEWHEEL && g_child) {
    SendMessageW(g_child, WM_MOUSEWHEEL, wparam, lparam);
    return 0;
  }
  if (message == WM_SIZE && g_child) {
    MoveWindow(g_child, 0, 0, LOWORD(lparam), HIWORD(lparam), TRUE);
  } else if (message == WM_EXITSIZEMOVE) {
    // 拖动过程中 WM_MOVE 会连续触发，逐次写 ini 会把拖动拖成 IO 抖动。
    SavePlacement();
  } else if (message == WM_SHOWWINDOW) {
    g_visible = wparam != 0;
    UpdateMenuCheck(g_visible);
    SaveVisible();
    UpdateAnimationTimer(g_child);
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

void AddMainMenuItem(HWND winamp) {
  HMENU menu = reinterpret_cast<HMENU>(
      SendMessageW(winamp, WM_WA_IPC, 0, IPC_GET_HMENU));
  if (!menu) {
    necloud::LogWarn("[lyric] main menu handle unavailable");
    return;
  }
  MENUITEMINFOW item = {};
  item.cbSize = sizeof(item);
  item.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE;
  item.wID = kLyricMenuCommand;
  item.fState = MFS_ENABLED;
  item.dwTypeData = const_cast<wchar_t*>(kLyricTitle);
  const int offset =
      static_cast<int>(SendMessageW(winamp, WM_WA_IPC, 0,
                                    IPC_ADJUST_OPTIONSMENUPOS));
  const int position = 10 + offset;
  if (!InsertMenuItemW(menu, position, TRUE, &item)) {
    necloud::LogWarn("[lyric] menu insert failed pos=%d", position);
    return;
  }
  SendMessageW(winamp, WM_WA_IPC, 1, IPC_ADJUST_OPTIONSMENUPOS);
  necloud::Log("[lyric] menu item added pos=%d", position);
}

}  // namespace

bool InitLyricWindow(HWND winamp, HINSTANCE instance) {
  if (g_frame) return true;
  if (!winamp || !instance) return false;
  g_winamp = winamp;
  g_instance = instance;

  WNDCLASSEXW window_class = {};
  window_class.cbSize = sizeof(window_class);
  // 双击跳转需要 CS_DBLCLKS，否则系统只发两次 WM_LBUTTONDOWN。
  window_class.style = CS_DBLCLKS;
  window_class.lpfnWndProc = LyricProc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.lpszClassName = kLyricClass;
  RegisterClassExW(&window_class);

  g_state = {};
  LoadOffset();
  LoadFontSize();
  LoadFontFace();
  LoadAlign();
  LoadBackground();
  InitThemeServices();
  LoadTheme();
  // 我们自己维护常驻菜单项；不加这句 gen_ff 会在可见时再插一条同名项。
  g_state.flags = EMBED_FLAGS_NOWINDOWMENU;
  // 宏是文本替换，必须先落到指针变量，否则 &g_state->flags 会被解析成
  // &(g_state->flags)。
  embedWindowState* state = &g_state;
  SET_EMBED_GUID(state, kLyricGuid);
  LoadPlacement(&g_state.r, &g_visible);

  g_frame = reinterpret_cast<HWND>(
      SendMessageW(winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(&g_state),
                   IPC_GET_EMBEDIF));
  if (!g_frame || g_frame == reinterpret_cast<HWND>(1)) {
    necloud::LogWarn("[lyric] IPC_GET_EMBEDIF failed result=%p",
                     static_cast<void*>(g_frame));
    g_frame = nullptr;
    return false;
  }
  SetWindowTextW(g_frame, kLyricTitle);
  SetWindowSubclass(g_frame, FrameSubclassProc, kFrameSubclassId, 0);

  g_child = CreateWindowExW(0, kLyricClass, L"", WS_CHILD | WS_VISIBLE, 0, 0,
                            0, 0, g_frame, nullptr, instance, nullptr);
  if (!g_child) {
    necloud::LogWarn("[lyric] child create failed error=%lu", GetLastError());
    RemoveWindowSubclass(g_frame, FrameSubclassProc, kFrameSubclassId);
    DestroyWindow(g_frame);
    g_frame = nullptr;
    return false;
  }

  RECT client = {};
  GetClientRect(g_frame, &client);
  MoveWindow(g_child, 0, 0, client.right - client.left,
             client.bottom - client.top, TRUE);

  {
    std::lock_guard<std::mutex> lock(g_worker_mutex);
    g_worker_stop = false;
    g_pending_song = 0;
  }
  g_worker = std::thread(LyricWorker);

  const int valid = static_cast<int>(
      SendMessageW(winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(g_frame),
                   IPC_EMBED_ISVALID));
  necloud::Log("[lyric] frame=%p child=%p embed_valid=%d rect=%d,%d,%d,%d",
               static_cast<void*>(g_frame), static_cast<void*>(g_child), valid,
               g_state.r.left, g_state.r.top, g_state.r.right,
               g_state.r.bottom);

  AddMainMenuItem(winamp);

  if (g_visible) {
    ShowWindow(g_frame, SW_SHOWNOACTIVATE);
  }
  UpdateMenuCheck(g_visible);
  g_anim_start = GetTickCount64();
  UpdateAnimationTimer(g_child);
  necloud::Log("[lyric] init visible=%d", g_visible ? 1 : 0);
  return true;
}

void ShutdownLyricWindow() {
  {
    std::lock_guard<std::mutex> lock(g_worker_mutex);
    g_worker_stop = true;
  }
  g_worker_cv.notify_all();
  if (g_worker.joinable()) g_worker.join();

  if (!g_frame) return;
  SavePlacement();
  RemoveWindowSubclass(g_frame, FrameSubclassProc, kFrameSubclassId);
  if (g_child) {
    DestroyWindow(g_child);
    g_child = nullptr;
  }
  DestroyWindow(g_frame);
  g_frame = nullptr;
  g_winamp = nullptr;
  DestroyBackgroundCache();
  DestroyGlowCache();
  ReleaseThemeServices();
  if (g_instance) {
    UnregisterClassW(kLyricClass, g_instance);
  }
  necloud::Log("[lyric] shutdown");
}

void ToggleLyricWindow() {
  if (!g_frame) return;
  g_visible = !g_visible;
  ShowWindow(g_frame, g_visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  UpdateAnimationTimer(g_child);
  UpdateMenuCheck(g_visible);
  SavePlacement();
  necloud::Log("[lyric] toggle visible=%d", g_visible ? 1 : 0);
}

bool LyricWindowVisible() { return g_visible; }

void NotifySkinChanged() {
  if (!g_frame) return;
  LoadTheme();
  UpdateAnimationTimer(g_child);
  if (g_child) InvalidateRect(g_child, nullptr, TRUE);
  necloud::Log("[lyric] skin changed");
}

LyricSettings GetLyricSettings() {
  LyricSettings settings;
  settings.font_face = g_font_face;
  settings.font_size = g_font_size;
  settings.align_left = g_align_left;
  settings.offset_ms = g_offset_ms;
  settings.bg_anim = g_bg_anim;
  settings.bg_intensity = g_bg_intensity;
  return settings;
}

bool ApplyLyricSettings(const LyricSettings& settings) {
  LyricSettings next = settings;
  if (next.font_face.empty()) next.font_face = L"Microsoft YaHei UI";
  next.font_size = std::max(14, std::min(next.font_size, 32));
  next.offset_ms = std::max(-5000, std::min(next.offset_ms, 5000));
  next.bg_anim = std::max(0, std::min(next.bg_anim, 1));
  next.bg_intensity = std::max(0, std::min(next.bg_intensity, 100));

  bool ok = true;
  ok = necloud::config::SetValue(L"lyric", L"font_face", next.font_face) && ok;
  ok = necloud::config::SetValue(L"lyric", L"font_size",
                                 std::to_wstring(next.font_size)) &&
       ok;
  ok = necloud::config::SetValue(L"lyric", L"align_left",
                                 next.align_left ? L"1" : L"0") &&
       ok;
  ok = necloud::config::SetValue(L"lyric", L"offset_ms",
                                 std::to_wstring(next.offset_ms)) &&
       ok;
  ok = necloud::config::SetValue(L"lyric", L"bg_anim",
                                 std::to_wstring(next.bg_anim)) &&
       ok;
  ok = necloud::config::SetValue(L"lyric", L"bg_intensity",
                                 std::to_wstring(next.bg_intensity)) &&
       ok;

  g_font_face = next.font_face;
  g_font_size = next.font_size;
  g_align_left = next.align_left;
  g_offset_ms = next.offset_ms;
  g_bg_anim = next.bg_anim;
  g_bg_intensity = next.bg_intensity;
  InvalidateKaraokeCache();
  InvalidateBackgroundCache();
  DestroyFonts();
  CreateFonts();
  if (g_line_scroll_active && g_child) {
    g_line_scroll_active = false;
    KillTimer(g_child, kLineScrollTimerId);
  }
  g_current_line = CurrentLineIndex(PositionMs() + g_offset_ms);
  g_scroll_px = 0;
  if (g_child) InvalidateRect(g_child, nullptr, TRUE);
  UpdateAnimationTimer(g_child);
  necloud::Log("[lyric] settings font=%ls size=%d align=%d offset=%d",
               g_font_face.c_str(), g_font_size, g_align_left ? 1 : 0,
               g_offset_ms);
  return ok;
}

}  // namespace necloud_ml
