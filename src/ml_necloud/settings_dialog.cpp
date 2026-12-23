#include "settings_dialog.h"
#include "login_ui.h"
#include "downloads.h"
#include <shlobj.h>
#include <filesystem>

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <map>
#include <string>

#include "../common/cache_store.h"
#include "../common/config.h"
#include "../common/url_cache.h"
#include "../necloud/http_client.h"
#include "../necloud/login_dialog.h"
#include "../necloud/util.h"
#include "../sdk/wa_ipc.h"
#include "../third_party/cjson/cJSON.h"
#include "lyric_window.h"
#include "settings_prefs.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")

namespace necloud {
namespace {

constexpr wchar_t kSettingsClass[] = L"NECloud.SettingsWindow";
constexpr int kTabPages = 6;
constexpr const wchar_t* downloadKeys[] = {L"artist",L"album",L"tags",L"cover",L"lyrics",L"prefer",L"library"};

enum ControlId : int {
  IDC_TAB = 200,
  IDC_STATUS = 201,
  IDC_CACHE_MB = 1001,
  IDC_CACHE_MB_SPIN = 1051,
  IDC_CACHE_DAYS = 1002,
  IDC_CACHE_DAYS_SPIN = 1052,
  IDC_COVER_MB = 1003,
  IDC_COVER_MB_SPIN = 1053,
  IDC_COVER_DAYS = 1004,
  IDC_COVER_DAYS_SPIN = 1054,
  IDC_CACHE_USAGE = 1005,
  IDC_CACHE_CLEAN = 1006,
  IDC_QUALITY = 2001,
  IDC_VIP_LINE = 2004,
  IDC_URL_TTL = 2002,
  IDC_URL_TTL_SPIN = 2052,
  IDC_URL_ENTRIES = 2003,
  IDC_URL_ENTRIES_SPIN = 2053,
  IDC_REFRESH = 3001,
  IDC_REFRESH_SPIN = 3051,
  IDC_UIA_OPT_OUT = 3002,
  IDC_STALL_PROBE = 3003,
  IDC_LOG_LEVEL = 4001,
  IDC_PORT_VALUE = 4002,
  IDC_CONN_VALUE = 4003,
  IDC_URL_STATS = 4004,
  IDC_OPEN_LOG = 4005,
  IDC_OPEN_DIR = 4006,
  IDC_LYRIC_FONT = 5001,
  IDC_LYRIC_SIZE = 5002,
  IDC_LYRIC_SIZE_SPIN = 5052,
  IDC_LYRIC_ALIGN = 5003,
  IDC_LYRIC_OFFSET = 5004,
  IDC_LYRIC_OFFSET_SPIN = 5054,
  IDC_LYRIC_BG_ANIM = 5005,
  IDC_LYRIC_BG_INTENSITY = 5006,
  IDC_LYRIC_BG_INTENSITY_SPIN = 5056,
};

const wchar_t* const kQualityNames[] = {L"standard", L"higher", L"exhigh",
                                        L"lossless", L"hires"};
const wchar_t* const kQualityLabels[] = {L"标准 128k", L"较高 192k",
                                         L"极高 320k（VIP）",
                                         L"无损 FLAC（VIP）",
                                         L"Hi-Res 无损（SVIP）"};
const wchar_t* const kLogLevelLabels[] = {L"Debug", L"Info", L"Warn", L"Error"};

struct SettingsState {
  HWND hwnd = nullptr;
  HWND tab = nullptr;
  HWND pages[kTabPages] = {};
  HWND directory = nullptr, dlQuality = nullptr, dlNaming = nullptr, dlCount = nullptr;
  HWND dlOptions[7]{};
  HWND cache_mb = nullptr;
  HWND cache_days = nullptr;
  HWND cover_mb = nullptr;
  HWND cover_days = nullptr;
  HWND usage = nullptr;
  HWND quality = nullptr;
  HWND vip_line = nullptr;
  HWND account_line = nullptr;
  HWND checked_line = nullptr;
  HWND check_button = nullptr;
  unsigned login_revision = ~0u;
  bool quality_enabled[5] = {true, true, true, true, true};
  int quality_last = 0;
  std::wstring vip_text;
  HWND url_ttl = nullptr;
  HWND url_entries = nullptr;
  HWND refresh = nullptr;
  HWND uia = nullptr;
  HWND stall = nullptr;
  HWND log_level = nullptr;
  HWND port_value = nullptr;
  HWND conn_value = nullptr;
  HWND url_stats = nullptr;
  HWND lyric_font = nullptr;
  HWND lyric_size = nullptr;
  HWND lyric_align = nullptr;
  HWND lyric_offset = nullptr;
  HWND lyric_bg_anim = nullptr;
  HWND lyric_bg_intensity = nullptr;
  necloud_ml::LyricSettings lyric_original;
  std::map<std::wstring, HFONT> font_preview;
  HWND status = nullptr;
  HFONT font = nullptr;
  config::Settings original;
  bool saved = false;
  bool embedded = false;
  int client_width = 446;
};

int g_dpi = 96;
bool g_open = false;
prefsDlgRecW g_prefs = {};
bool g_prefs_registered = false;
bool g_prefs_page_created = false;

int Px(int value) { return MulDiv(value, g_dpi, 96); }

SettingsState* StateOf(HWND hwnd) {
  return reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

int QueryDpi() {
  using GetDpiFn = UINT(WINAPI*)();
  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32) {
    auto get_dpi = reinterpret_cast<GetDpiFn>(GetProcAddress(user32, "GetDpiForSystem"));
    if (get_dpi) {
      UINT dpi = get_dpi();
      if (dpi >= 96) return static_cast<int>(dpi);
    }
  }
  HDC dc = GetDC(nullptr);
  int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
  if (dc) ReleaseDC(nullptr, dc);
  return dpi > 0 ? dpi : 96;
}

void EnsureCommonControls() {
  static bool initialized = false;
  if (initialized) return;
  INITCOMMONCONTROLSEX icc = {};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_TAB_CLASSES | ICC_UPDOWN_CLASS | ICC_STANDARD_CLASSES;
  InitCommonControlsEx(&icc);
  initialized = true;
}

HFONT CreateUiFont() {
  NONCLIENTMETRICSW metrics = {};
  metrics.cbSize = sizeof(metrics);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
    return CreateFontIndirectW(&metrics.lfMessageFont);
  }
  return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

HWND MakeControl(SettingsState* s, HWND parent, const wchar_t* cls,
                 const wchar_t* text, DWORD style, DWORD ex, int x, int y,
                 int w, int h, int id) {
  HWND hwnd = CreateWindowExW(
      ex, cls, text, WS_CHILD | WS_VISIBLE | style, Px(x), Px(y), Px(w), Px(h),
      parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
      nullptr);
  if (hwnd && s->font) {
    SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(s->font), TRUE);
  }
  return hwnd;
}

void SetTextInt(HWND edit, int value) {
  if (!edit) return;
  wchar_t text[32];
  std::swprintf(text, _countof(text), L"%d", value);
  SetWindowTextW(edit, text);
}

int ReadInt(HWND edit, int fallback) {
  if (!edit) return fallback;
  wchar_t text[64] = {};
  GetWindowTextW(edit, text, _countof(text) - 1);
  wchar_t* end = nullptr;
  long value = wcstol(text, &end, 10);
  if (end == text) return fallback;
  while (end && *end == L' ') ++end;
  if (end && *end != L'\0') return fallback;
  return static_cast<int>(value);
}

int ClampInt(int value, int low, int high) {
  if (value < low) return low;
  if (value > high) return high;
  return value;
}

void SetStatus(SettingsState* s, const wchar_t* text) {
  if (s->status) SetWindowTextW(s->status, text);
}

double DirectoryMb(const wchar_t* name) {
  std::wstring base = AppDataWinampDirectory();
  if (base.empty()) return 0.0;
  const unsigned long long bytes =
      cache::DirectoryBytes(base + L"\\" + name, L"*.bin");
  return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

void UpdateUsage(SettingsState* s) {
  if (!s->usage) return;
  wchar_t text[192];
  std::swprintf(text, _countof(text),
                L"当前占用：接口 %.1f MB　封面 %.1f MB（下次写入后自动回收）",
                DirectoryMb(L"necloud_cache"), DirectoryMb(L"necloud_covers"));
  SetWindowTextW(s->usage, text);
}

void ShowPage(SettingsState* s, int page) {
  if (page < 0 || page >= kTabPages) return;
  for (int i = 0; i < kTabPages; ++i) {
    ShowWindow(s->pages[i], i == page ? SW_SHOW : SW_HIDE);
  }
}

void AddLabel(SettingsState* s, HWND parent, const wchar_t* text, int x, int y,
              int w) {
  MakeControl(s, parent, L"STATIC", text, SS_LEFT, 0, x, y, w, 18, -1);
}

HWND AddSpin(SettingsState* s, HWND parent, int edit_id, int spin_id, int x,
             int y, int low, int high) {
  HWND edit = MakeControl(s, parent, L"EDIT", L"",
                          WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
                          WS_EX_CLIENTEDGE, x, y, 70, 22, edit_id);
  HWND spin = MakeControl(s, parent, UPDOWN_CLASSW, L"",
                          UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_SETBUDDYINT |
                              UDS_NOTHOUSANDS,
                          0, x, y, 16, 22, spin_id);
  if (edit && spin) {
    SendMessageW(spin, UDM_SETBUDDY, reinterpret_cast<WPARAM>(edit), 0);
    SendMessageW(spin, UDM_SETRANGE32, static_cast<WPARAM>(low),
                 static_cast<LPARAM>(high));
  }
  return edit;
}

void BuildCachePage(SettingsState* s, HWND page) {
  AddLabel(s, page, L"接口缓存上限（MB）", 4, 8, 150);
  s->cache_mb = AddSpin(s, page, IDC_CACHE_MB, IDC_CACHE_MB_SPIN, 165, 5, 1, 8192);
  AddLabel(s, page, L"接口缓存保留（天）", 4, 40, 150);
  s->cache_days = AddSpin(s, page, IDC_CACHE_DAYS, IDC_CACHE_DAYS_SPIN, 165, 37, 1, 3650);
  AddLabel(s, page, L"封面缓存上限（MB）", 4, 72, 150);
  s->cover_mb = AddSpin(s, page, IDC_COVER_MB, IDC_COVER_MB_SPIN, 165, 69, 16, 8192);
  AddLabel(s, page, L"封面缓存保留（天）", 4, 104, 150);
  s->cover_days = AddSpin(s, page, IDC_COVER_DAYS, IDC_COVER_DAYS_SPIN, 165, 101, 1, 3650);
  s->usage = MakeControl(s, page, L"STATIC", L"", SS_LEFT, 0, 4, 138,
                         s->client_width - 12, 36, IDC_CACHE_USAGE);
  MakeControl(s, page, L"BUTTON", L"立即清理", WS_TABSTOP | BS_PUSHBUTTON, 0, 4,
              184, 120, 26, IDC_CACHE_CLEAN);
}

// 账号能用到哪一档：hires 需要 SVIP，只有实测解析出 hires 才放行。
int LocalServerPort() {
  const int port = config::Current()->port;
  return port > 0 && port <= 65535 ? port : 8787;
}

long long NeteaseSongIdFromPath(const wchar_t* path) {
  if (!path) return 0;
  const wchar_t* hit = wcsstr(path, L"/s/");
  if (!hit) return 0;
  wchar_t* end = nullptr;
  const long long id = wcstoll(hit + 3, &end, 10);
  return end != hit + 3 && id > 0 ? id : 0;
}

long long CurrentSong() {
  HWND winamp = FindWindowW(L"Winamp v1.x", nullptr);
  if (winamp) {
    auto* file = reinterpret_cast<const wchar_t*>(
        SendMessageW(winamp, WM_WA_IPC, 0, IPC_GET_PLAYING_FILENAME));
    return NeteaseSongIdFromPath(file);
  }
  return 0;
}

login_ui::QualityCaps FetchQualityCaps(long long id) {
  login_ui::QualityCaps caps;
  std::wstring path = L"/api/quality/capabilities";
  if (id > 0) path += L"?ids=" + std::to_wstring(id);
  const std::wstring url =
      L"http://127.0.0.1:" + std::to_wstring(LocalServerPort()) + path;
  HttpResponse response;
  std::string error;
  if (!HttpRequest(L"GET", url, {}, std::string(), &response, &error) ||
      response.status != 200) {
    return caps;
  }
  cJSON* parsed = cJSON_ParseWithLength(response.body.data(),
                                        response.body.size());
  if (!parsed) return caps;
  cJSON* ok = cJSON_GetObjectItemCaseSensitive(parsed, "ok");
  cJSON* logged = cJSON_GetObjectItemCaseSensitive(parsed, "loggedIn");
  cJSON* vip = cJSON_GetObjectItemCaseSensitive(parsed, "vip");
  cJSON* pkg = cJSON_GetObjectItemCaseSensitive(parsed, "musicPackage");
  cJSON* hires = cJSON_GetObjectItemCaseSensitive(parsed, "hires");
  cJSON* expire = cJSON_GetObjectItemCaseSensitive(parsed, "vipExpire");
  cJSON* played = cJSON_GetObjectItemCaseSensitive(parsed, "hiresPlayed");
  caps.ok = cJSON_IsBool(ok) && cJSON_IsTrue(ok);
  caps.logged_in = cJSON_IsBool(logged) && cJSON_IsTrue(logged);
  caps.vip = cJSON_IsBool(vip) && cJSON_IsTrue(vip);
  caps.music_package = cJSON_IsBool(pkg) && cJSON_IsTrue(pkg);
  caps.hires = cJSON_IsBool(hires) && cJSON_IsTrue(hires);
  if (cJSON_IsString(expire) && expire->valuestring) {
    caps.vip_expire = Utf8ToWide(expire->valuestring);
  }
  if (cJSON_IsString(played) && played->valuestring) {
    caps.hires_played = Utf8ToWide(played->valuestring);
  }
  cJSON_Delete(parsed);
  return caps;
}

constexpr int kCheckLogin = 7841;
constexpr UINT_PTR kLoginDisplayTimer = 7842;

void UpdateAccount(SettingsState* s) {
  const auto& state = login_ui::status;
  if (s->login_revision == state.revision) return;
  s->login_revision = state.revision;
  SetWindowTextW(s->account_line, state.pending ? L"正在检查登录状态…" : state.title.c_str());
  SetWindowTextW(s->checked_line, (L"上次成功检查：" + state.checked).c_str());
  EnableWindow(s->check_button, !state.pending);
  auto caps = state.caps;
  if (state.blocked) {
    caps = {};
    caps.ok = true;
  }
  s->quality_enabled[0] = true;
  s->quality_enabled[1] = state.signed_in;
  s->quality_enabled[2] = caps.vip || caps.music_package;
  s->quality_enabled[3] = caps.vip || caps.music_package;
  s->quality_enabled[4] = caps.hires;

  if (!caps.ok || (state.signed_in && !caps.logged_in)) {
    s->vip_text = L"会员状态：读取失败（设置页仍可修改，播放时按实际权限降级）";
  } else if (!caps.logged_in) {
    s->vip_text = L"会员状态：未登录，仅标准/较高音质可用";
  } else {
    s->vip_text = L"会员状态：";
    s->vip_text += caps.vip ? L"黑胶 VIP"
                            : (caps.music_package ? L"音乐包" : L"无");
    if (!caps.vip_expire.empty()) {
      s->vip_text += L"，到期 " + caps.vip_expire;
    }
    s->vip_text += caps.hires ? L"；Hi-Res 可用"
                              : L"；Hi-Res 需要 SVIP，已置灰";
  }

  if (!state.verified)
    s->vip_text = L"会员状态：暂未确认";
  SetWindowTextW(s->vip_line, s->vip_text.c_str());
  InvalidateRect(s->quality, nullptr, TRUE);
}

void BuildPlaybackPage(SettingsState* s, HWND page) {
  AddLabel(s, page, L"默认音质", 4, 10, 150);
  s->quality = MakeControl(
      s, page, L"COMBOBOX", L"",
      WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
          CBS_HASSTRINGS,
      0, 165, 7, 200, 200, IDC_QUALITY);
  for (const wchar_t* label : kQualityLabels) {
    SendMessageW(s->quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
  }
  s->vip_line = MakeControl(s, page, L"STATIC", L"", SS_LEFT, 0, 4, 30,
                            s->client_width - 12, 18, IDC_VIP_LINE);
  AddLabel(s, page, L"直链缓存时长（秒）", 4, 56, 150);
  s->url_ttl = AddSpin(s, page, IDC_URL_TTL, IDC_URL_TTL_SPIN, 165, 53, 30, 3600);
  AddLabel(s, page, L"直链缓存条数（0=关闭）", 4, 88, 150);
  s->url_entries =
      AddSpin(s, page, IDC_URL_ENTRIES, IDC_URL_ENTRIES_SPIN, 165, 85, 0, 4096);
  MakeControl(s, page, L"STATIC",
              L"未登录时强制 standard。改音质后下一首生效；直链缓存只影响重新解析。",
              SS_LEFT, 0, 4, 120, s->client_width - 12, 50, -1);
  s->account_line = MakeControl(s, page, L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS,
      0, 4, 176, s->client_width - 110, 21, -1);
  s->checked_line = MakeControl(s, page, L"STATIC", L"", SS_LEFT,
      0, 4, 202, s->client_width - 12, 22, -1);
  s->check_button = MakeControl(s, page, L"BUTTON", L"立即检查", WS_TABSTOP,
      0, s->client_width - 100, 172, 90, 26, kCheckLogin);
  UpdateAccount(s);
  SetTimer(s->hwnd, kLoginDisplayTimer, 500, nullptr);
  login_ui::RequestCaps(CurrentSong());
}

void BuildInterfacePage(SettingsState* s, HWND page) {
  AddLabel(s, page, L"歌单刷新间隔（秒）", 4, 10, 150);
  s->refresh = AddSpin(s, page, IDC_REFRESH, IDC_REFRESH_SPIN, 165, 7, 5, 86400);
  s->uia = MakeControl(s, page, L"BUTTON", L"关闭歌曲列表 UI Automation",
                       WS_TABSTOP | BS_AUTOCHECKBOX, 0, 4, 46, 320, 22,
                       IDC_UIA_OPT_OUT);
  s->stall = MakeControl(s, page, L"BUTTON", L"记录 UI 线程停顿（诊断）",
                         WS_TABSTOP | BS_AUTOCHECKBOX, 0, 4, 76, 320, 22,
                         IDC_STALL_PROBE);
  MakeControl(s, page, L"STATIC",
              L"刷新间隔保存后立即生效；UIA 与停顿采样在下次创建视图或重启后生效。",
              SS_LEFT, 0, 4, 112, s->client_width - 12, 50, -1);
}

int CALLBACK CollectFontFamily(const ENUMLOGFONTEXW* logfont,
                               const NEWTEXTMETRICEXW*, DWORD, LPARAM lparam) {
  if (!logfont) return 1;
  const wchar_t* face = logfont->elfLogFont.lfFaceName;
  if (!face[0] || face[0] == L'@') return 1;
  HWND combo = reinterpret_cast<HWND>(lparam);
  if (SendMessageW(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                   reinterpret_cast<LPARAM>(face)) == CB_ERR) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(face));
  }
  return 1;
}

void FillFontFamilies(HWND combo) {
  if (!combo) return;
  HDC dc = GetDC(nullptr);
  if (!dc) return;
  LOGFONTW filter = {};
  filter.lfCharSet = DEFAULT_CHARSET;
  EnumFontFamiliesExW(dc, &filter,
                      reinterpret_cast<FONTENUMPROCW>(CollectFontFamily),
                      reinterpret_cast<LPARAM>(combo), 0);
  ReleaseDC(nullptr, dc);
}

HFONT PreviewFont(SettingsState* s, const wchar_t* face) {
  if (!s || !face || !*face) return nullptr;
  auto found = s->font_preview.find(face);
  if (found != s->font_preview.end()) return found->second;
  HFONT font =
      CreateFontW(-Px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
  s->font_preview[face] = font;
  return font;
}

void DrawFontItem(SettingsState* s, DRAWITEMSTRUCT* draw) {
  if (!s || !draw) return;
  int index = static_cast<int>(draw->itemID);
  if (index < 0) {
    index =
        static_cast<int>(SendMessageW(draw->hwndItem, CB_GETCURSEL, 0, 0));
  }
  wchar_t text[LF_FACESIZE * 2] = {};
  if (index >= 0) {
    SendMessageW(draw->hwndItem, CB_GETLBTEXT, index,
                 reinterpret_cast<LPARAM>(text));
  }

  const bool selected = (draw->itemState & ODS_SELECTED) != 0;
  FillRect(draw->hDC, &draw->rcItem,
           GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
  SetBkMode(draw->hDC, TRANSPARENT);
  SetTextColor(draw->hDC,
               GetSysColor(selected ? COLOR_HIGHLIGHTTEXT
                                    : COLOR_WINDOWTEXT));

  HFONT preview = PreviewFont(s, text);
  HGDIOBJ old = SelectObject(draw->hDC, preview ? preview : s->font);
  RECT rc = draw->rcItem;
  rc.left += Px(6);
  DrawTextW(draw->hDC, text, -1, &rc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  SelectObject(draw->hDC, old);
  if (draw->itemState & ODS_FOCUS) {
    DrawFocusRect(draw->hDC, &draw->rcItem);
  }
}

void BuildLyricPage(SettingsState* s, HWND page) {
  AddLabel(s, page, L"字体", 4, 10, 150);
  s->lyric_font = MakeControl(
      s, page, L"COMBOBOX", L"",
      WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_SORT |
          CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
      0, 70, 7, std::max(160, s->client_width - 80), 260, IDC_LYRIC_FONT);
  FillFontFamilies(s->lyric_font);

  AddLabel(s, page, L"字号（14–32）", 4, 42, 150);
  s->lyric_size =
      AddSpin(s, page, IDC_LYRIC_SIZE, IDC_LYRIC_SIZE_SPIN, 170, 39, 14, 32);

  AddLabel(s, page, L"对齐", 4, 74, 150);
  s->lyric_align = MakeControl(
      s, page, L"COMBOBOX", L"",
      WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 170, 71, 120, 120,
      IDC_LYRIC_ALIGN);
  SendMessageW(s->lyric_align, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"居中"));
  SendMessageW(s->lyric_align, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"左对齐"));

  AddLabel(s, page, L"偏移（毫秒）", 4, 106, 150);
  s->lyric_offset = MakeControl(
      s, page, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL,
      WS_EX_CLIENTEDGE, 170, 103, 70, 22, IDC_LYRIC_OFFSET);
  HWND offset_spin = MakeControl(
      s, page, UPDOWN_CLASSW, L"",
      UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_SETBUDDYINT | UDS_NOTHOUSANDS, 0,
      170, 103, 16, 22, IDC_LYRIC_OFFSET_SPIN);
  if (s->lyric_offset && offset_spin) {
    SendMessageW(offset_spin, UDM_SETBUDDY,
                 reinterpret_cast<WPARAM>(s->lyric_offset), 0);
    SendMessageW(offset_spin, UDM_SETRANGE32,
                 static_cast<WPARAM>(static_cast<INT_PTR>(-5000)),
                 static_cast<LPARAM>(5000));
  }

  AddLabel(s, page, L"背景动画", 4, 138, 150);
  s->lyric_bg_anim = MakeControl(
      s, page, L"COMBOBOX", L"",
      WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 170, 135, 120, 120,
      IDC_LYRIC_BG_ANIM);
  SendMessageW(s->lyric_bg_anim, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"关闭"));
  SendMessageW(s->lyric_bg_anim, CB_ADDSTRING, 0,
               reinterpret_cast<LPARAM>(L"流光"));

  AddLabel(s, page, L"强度（0–100）", 4, 170, 150);
  s->lyric_bg_intensity = AddSpin(s, page, IDC_LYRIC_BG_INTENSITY,
                                  IDC_LYRIC_BG_INTENSITY_SPIN, 170, 167, 0,
                                  100);

  MakeControl(
      s, page, L"STATIC",
      L"偏移正值表示歌词提前；字体、字号、对齐与背景动画保存后立即生效。",
      SS_LEFT, 0, 4, 202, s->client_width - 12, 50, -1);
}

void BuildDownloadPage(SettingsState* s, HWND page) {
  auto o = downloads::Settings();
  int w = s->client_width;
  AddLabel(s,page,L"下载目录",4,6,100);
  s->directory = MakeControl(s,page,L"EDIT",o.directory.c_str(),WS_TABSTOP | ES_AUTOHSCROLL,
      WS_EX_CLIENTEDGE,4,28,w-82,24,7900);
  MakeControl(s,page,L"BUTTON",L"浏览…",WS_TABSTOP,0,w-74,27,68,26,7901);
  auto combo = [&](int x,int y,int width,int id) {
    return MakeControl(s,page,L"COMBOBOX",L"",CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                       0,x,y,width,180,id);
  };
  AddLabel(s,page,L"默认音质",4,65,80);
  s->dlQuality = combo(86,61,112,7902);
  for (auto name:downloads::labels) SendMessageW(s->dlQuality,CB_ADDSTRING,0,(LPARAM)name);
  SendMessageW(s->dlQuality,CB_SETCURSEL,o.quality,0);
  AddLabel(s,page,L"并发",210,65,44);
  s->dlCount = combo(254,61,56,7903);
  for (auto n:{L"1",L"2",L"3"}) SendMessageW(s->dlCount,CB_ADDSTRING,0,(LPARAM)n);
  SendMessageW(s->dlCount,CB_SETCURSEL,o.parallel-1,0);
  AddLabel(s,page,L"文件命名",4,96,80);
  s->dlNaming = combo(86,92,224,7904);
  for (auto n:{L"歌手 - 歌名",L"歌名 - 歌手",L"歌名"}) SendMessageW(s->dlNaming,CB_ADDSTRING,0,(LPARAM)n);
  SendMessageW(s->dlNaming,CB_SETCURSEL,o.naming,0);
  const wchar_t* names[]={L"创建歌手目录",L"创建专辑目录",L"写入歌曲信息",L"嵌入封面",
                          L"下载 LRC 歌词",L"优先播放本地文件",L"自动加入本地媒体库"};
  bool values[]={o.artist,o.album,o.tags,o.cover,o.lyrics,o.prefer,o.library};
  for (int i=0;i<7;i++) {
    s->dlOptions[i]=MakeControl(s,page,L"BUTTON",names[i],WS_TABSTOP | BS_AUTOCHECKBOX,
        0,4+i%2*(w/2),126+i/2*31,w/2-6,25,7910+i);
    SendMessageW(s->dlOptions[i],BM_SETCHECK,values[i],0);
  }
}

void BuildDiagnosticsPage(SettingsState* s, HWND page) {
  AddLabel(s, page, L"日志级别", 4, 10, 150);
  s->log_level = MakeControl(s, page, L"COMBOBOX", L"",
                             WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 165,
                             7, 140, 200, IDC_LOG_LEVEL);
  for (const wchar_t* label : kLogLevelLabels) {
    SendMessageW(s->log_level, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(label));
  }

  AddLabel(s, page, L"端口", 4, 46, 150);
  s->port_value = MakeControl(s, page, L"STATIC", L"", SS_LEFT, 0, 165, 46, 260,
                              18, IDC_PORT_VALUE);
  AddLabel(s, page, L"工作线程", 4, 72, 150);
  s->conn_value = MakeControl(s, page, L"STATIC", L"", SS_LEFT, 0, 165, 72, 260,
                              18, IDC_CONN_VALUE);
  AddLabel(s, page, L"直链缓存", 4, 98, 150);
  s->url_stats = MakeControl(s, page, L"STATIC", L"", SS_LEFT, 0, 165, 98, 260,
                             18, IDC_URL_STATS);

  MakeControl(s, page, L"BUTTON", L"打开日志", WS_TABSTOP | BS_PUSHBUTTON, 0, 4,
              134, 110, 26, IDC_OPEN_LOG);
  MakeControl(s, page, L"BUTTON", L"打开配置目录", WS_TABSTOP | BS_PUSHBUTTON, 0,
              124, 134, 140, 26, IDC_OPEN_DIR);
}

void FillValues(SettingsState* s) {
  const config::Settings& value = s->original;
  SetTextInt(s->cache_mb, value.cache_max_mb);
  SetTextInt(s->cache_days, value.cache_max_age_days);
  SetTextInt(s->cover_mb, value.cover_max_mb);
  SetTextInt(s->cover_days, value.cover_max_age_days);
  SetTextInt(s->url_ttl, value.url_cache_ttl_seconds);
  SetTextInt(s->url_entries, value.url_cache_entries);
  SetTextInt(s->refresh, value.refresh_seconds);

  int quality_index = 0;
  for (int i = 0; i < 5; ++i) {
    if (value.quality == WideToUtf8(kQualityNames[i])) quality_index = i;
  }
  SendMessageW(s->quality, CB_SETCURSEL, quality_index, 0);
  s->quality_last = quality_index;
  SendMessageW(s->log_level, CB_SETCURSEL, value.log_level, 0);
  SendMessageW(s->uia, BM_SETCHECK,
               value.uia_opt_out ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(s->stall, BM_SETCHECK,
               value.stall_probe ? BST_CHECKED : BST_UNCHECKED, 0);

  s->lyric_original = necloud_ml::GetLyricSettings();
  int font_index = static_cast<int>(SendMessageW(
      s->lyric_font, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
      reinterpret_cast<LPARAM>(s->lyric_original.font_face.c_str())));
  if (font_index == CB_ERR) {
    font_index = static_cast<int>(SendMessageW(
        s->lyric_font, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(s->lyric_original.font_face.c_str())));
  }
  if (font_index >= 0) {
    SendMessageW(s->lyric_font, CB_SETCURSEL, font_index, 0);
  }
  SetTextInt(s->lyric_size, s->lyric_original.font_size);
  SendMessageW(s->lyric_align, CB_SETCURSEL,
               s->lyric_original.align_left ? 1 : 0, 0);
  SetTextInt(s->lyric_offset, s->lyric_original.offset_ms);
  SendMessageW(s->lyric_bg_anim, CB_SETCURSEL,
               s->lyric_original.bg_anim ? 1 : 0, 0);
  SetTextInt(s->lyric_bg_intensity, s->lyric_original.bg_intensity);

  wchar_t text[160];
  std::swprintf(text, _countof(text), L"%d（重启生效）", value.port);
  SetWindowTextW(s->port_value, text);
  std::swprintf(text, _countof(text), L"%d（重启生效）", value.max_conns);
  SetWindowTextW(s->conn_value, text);

  const urlcache::Stats stats = urlcache::GetStats();
  std::swprintf(text, _countof(text), L"命中 %u / 未命中 %u / 条目 %u",
                static_cast<unsigned>(stats.hits),
                static_cast<unsigned>(stats.misses),
                static_cast<unsigned>(stats.entries));
  SetWindowTextW(s->url_stats, text);

  UpdateUsage(s);
  SetStatus(s, L"端口与工作线程修改后需重启 Winamp。");
}

// Page containers are plain STATIC windows so they can group controls without
// a dialog template. Win32 sends WM_COMMAND/WM_NOTIFY to the immediate parent,
// therefore forward them to the settings window where the handlers live.
LRESULT CALLBACK PageProc(HWND hwnd, UINT message, WPARAM wparam,
                          LPARAM lparam) {
  auto original = reinterpret_cast<WNDPROC>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if ((message == WM_COMMAND || message == WM_NOTIFY ||
       message == WM_DRAWITEM || message == WM_MEASUREITEM) &&
      original) {
    HWND parent = GetParent(hwnd);
    if (parent) {
      return SendMessageW(parent, message, wparam, lparam);
    }
  }
  return original ? CallWindowProcW(original, hwnd, message, wparam, lparam)
                  : DefWindowProcW(hwnd, message, wparam, lparam);
}

void BuildUi(SettingsState* s) {
  s->font = CreateUiFont();
  HWND root = s->hwnd;
  RECT client = {0, 0, Px(470), Px(400)};
  GetClientRect(root, &client);
  const int px_width = client.right > 0 ? client.right : Px(470);
  // MakeControl 内部还会乘一次 Px，所以这里统一换算回设计单位再传。
  const int width = std::max(300, MulDiv(px_width, 96, g_dpi));
  const int tab_width = std::max(300, width - 24);
  s->client_width = tab_width - 8;

  s->tab = MakeControl(s, root, WC_TABCONTROLW, L"", WS_TABSTOP | TCS_FOCUSNEVER,
                       0, 12, 12, tab_width, 300, IDC_TAB);
  const wchar_t* titles[kTabPages] = {L"缓存", L"播放", L"界面", L"歌词",
                                      L"诊断", L"下载"};
  for (int i = 0; i < kTabPages; ++i) {
    TCITEMW item = {};
    item.mask = TCIF_TEXT;
    item.pszText = const_cast<wchar_t*>(titles[i]);
    TabCtrl_InsertItem(s->tab, i, &item);
  }

  for (int i = 0; i < kTabPages; ++i) {
    s->pages[i] = MakeControl(s, root, L"STATIC", L"",
                              WS_CLIPCHILDREN, WS_EX_CONTROLPARENT, 16, 40,
                              s->client_width, 264, -1);
    WNDPROC original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        s->pages[i], GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PageProc)));
    SetWindowLongPtrW(s->pages[i], GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(original));
  }
  BuildCachePage(s, s->pages[0]);
  BuildPlaybackPage(s, s->pages[1]);
  BuildInterfacePage(s, s->pages[2]);
  BuildLyricPage(s, s->pages[3]);
  BuildDiagnosticsPage(s, s->pages[4]);
  BuildDownloadPage(s, s->pages[5]);

  s->status = MakeControl(s, root, L"STATIC", L"", SS_LEFT, 0, 16, 336,
                          std::max(120, width - 196), 20, IDC_STATUS);
  MakeControl(s, root, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, 0,
              std::max(150, width - 184), 330, 80, 28, IDCANCEL);
  MakeControl(s, root, L"BUTTON", L"保存",
              WS_TABSTOP | BS_DEFPUSHBUTTON, 0,
              std::max(240, width - 96), 330, 80, 28, IDOK);

  FillValues(s);
  ShowPage(s, 0);
  TabCtrl_SetCurSel(s->tab, 0);
}

void BroadcastConfigChanged() {
  HWND gen = FindWindowW(kHiddenWindowClass, nullptr);
  if (gen) PostMessageW(gen, config::ConfigChangedMessage(), 0, 0);
}

void PruneIfShrunk(const config::Settings& before, const config::Settings& after) {
  std::wstring base = AppDataWinampDirectory();
  if (base.empty()) return;
  if (after.cache_max_mb < before.cache_max_mb ||
      after.cache_max_age_days < before.cache_max_age_days) {
    cache::PruneDirectory(
        base + L"\\necloud_cache", L"*.bin",
        static_cast<unsigned long long>(after.cache_max_mb) * 1024ull * 1024ull,
        after.cache_max_age_days, 0);
  }
  if (after.cover_max_mb < before.cover_max_mb ||
      after.cover_max_age_days < before.cover_max_age_days) {
    cache::PruneDirectory(
        base + L"\\necloud_covers", L"*.bin",
        static_cast<unsigned long long>(after.cover_max_mb) * 1024ull * 1024ull,
        after.cover_max_age_days, 0);
  }
}

bool SaveSettings(SettingsState* s) {
  const config::Settings before = *config::Current();
  config::Settings next = before;

  next.cache_max_mb = ClampInt(ReadInt(s->cache_mb, before.cache_max_mb), 1, 8192);
  next.cache_max_age_days =
      ClampInt(ReadInt(s->cache_days, before.cache_max_age_days), 1, 3650);
  next.cover_max_mb = ClampInt(ReadInt(s->cover_mb, before.cover_max_mb), 16, 8192);
  next.cover_max_age_days =
      ClampInt(ReadInt(s->cover_days, before.cover_max_age_days), 1, 3650);
  next.url_cache_ttl_seconds =
      ClampInt(ReadInt(s->url_ttl, before.url_cache_ttl_seconds), 30, 3600);
  next.url_cache_entries =
      ClampInt(ReadInt(s->url_entries, before.url_cache_entries), 0, 4096);
  next.refresh_seconds =
      ClampInt(ReadInt(s->refresh, before.refresh_seconds), 5, 86400);
  next.uia_opt_out =
      SendMessageW(s->uia, BM_GETCHECK, 0, 0) == BST_CHECKED;
  next.stall_probe =
      SendMessageW(s->stall, BM_GETCHECK, 0, 0) == BST_CHECKED;

  int quality_index = static_cast<int>(SendMessageW(s->quality, CB_GETCURSEL, 0, 0));
  if (quality_index >= 0 && quality_index < 5) {
    next.quality = WideToUtf8(kQualityNames[quality_index]);
  }
  int level_index = static_cast<int>(SendMessageW(s->log_level, CB_GETCURSEL, 0, 0));
  if (level_index >= 0 && level_index <= 3) next.log_level = level_index;

  necloud_ml::LyricSettings lyric = s->lyric_original;
  wchar_t face[LF_FACESIZE] = {};
  const int font_index =
      static_cast<int>(SendMessageW(s->lyric_font, CB_GETCURSEL, 0, 0));
  if (font_index >= 0) {
    SendMessageW(s->lyric_font, CB_GETLBTEXT, font_index,
                 reinterpret_cast<LPARAM>(face));
  }
  if (face[0]) lyric.font_face = face;
  lyric.font_size = ClampInt(ReadInt(s->lyric_size, lyric.font_size), 14, 32);
  lyric.align_left =
      SendMessageW(s->lyric_align, CB_GETCURSEL, 0, 0) == 1;
  lyric.offset_ms =
      ClampInt(ReadInt(s->lyric_offset, lyric.offset_ms), -5000, 5000);
  lyric.bg_anim =
      SendMessageW(s->lyric_bg_anim, CB_GETCURSEL, 0, 0) == 1 ? 1 : 0;
  lyric.bg_intensity = ClampInt(
      ReadInt(s->lyric_bg_intensity, lyric.bg_intensity), 0, 100);
  SetTextInt(s->lyric_size, lyric.font_size);
  SetTextInt(s->lyric_offset, lyric.offset_ms);
  SetTextInt(s->lyric_bg_intensity, lyric.bg_intensity);

  SetTextInt(s->cache_mb, next.cache_max_mb);
  SetTextInt(s->cache_days, next.cache_max_age_days);
  SetTextInt(s->cover_mb, next.cover_max_mb);
  SetTextInt(s->cover_days, next.cover_max_age_days);
  SetTextInt(s->url_ttl, next.url_cache_ttl_seconds);
  SetTextInt(s->url_entries, next.url_cache_entries);
  SetTextInt(s->refresh, next.refresh_seconds);

  std::wstring failed;
  auto push = [&failed](const wchar_t* section, const wchar_t* key,
                        const std::wstring& value, bool changed) {
    if (!changed) return true;
    if (!config::SetValue(section, key, value)) {
      failed = key;
      return false;
    }
    return true;
  };

  bool ok = true;
  wchar_t path[1024]{};
  GetWindowTextW(s->directory,path,_countof(path));
  if (!std::filesystem::path(path).is_absolute() || wcspbrk(path,L"\r\n\"<>|?*")) {
    SetStatus(s,L"请填写有效的下载目录绝对路径。");
    return false;
  }
  auto saveDownload = [&](const wchar_t* key,const std::wstring& value) {
    ok = push(L"downloads",key,value,config::GetValue(L"downloads",key,L"")!=value) && ok;
  };
  saveDownload(L"path",path);
  saveDownload(L"quality",downloads::levels[ClampInt(int(SendMessageW(s->dlQuality,CB_GETCURSEL,0,0)),0,5)]);
  saveDownload(L"parallel",std::to_wstring(1+SendMessageW(s->dlCount,CB_GETCURSEL,0,0)));
  saveDownload(L"naming",std::to_wstring(SendMessageW(s->dlNaming,CB_GETCURSEL,0,0)));
  for (int i=0;i<7;i++)
    saveDownload(downloadKeys[i],SendMessageW(s->dlOptions[i],BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0");
  ok = push(L"cache", L"max_mb", std::to_wstring(next.cache_max_mb),
            next.cache_max_mb != before.cache_max_mb) && ok;
  ok = push(L"cache", L"max_age_days", std::to_wstring(next.cache_max_age_days),
            next.cache_max_age_days != before.cache_max_age_days) && ok;
  ok = push(L"cache", L"cover_max_mb", std::to_wstring(next.cover_max_mb),
            next.cover_max_mb != before.cover_max_mb) && ok;
  ok = push(L"cache", L"cover_max_age_days",
            std::to_wstring(next.cover_max_age_days),
            next.cover_max_age_days != before.cover_max_age_days) && ok;
  ok = push(L"playback", L"quality", Utf8ToWide(next.quality),
            next.quality != before.quality) && ok;
  ok = push(L"playback", L"url_cache_ttl_seconds",
            std::to_wstring(next.url_cache_ttl_seconds),
            next.url_cache_ttl_seconds != before.url_cache_ttl_seconds) && ok;
  ok = push(L"playback", L"url_cache_entries",
            std::to_wstring(next.url_cache_entries),
            next.url_cache_entries != before.url_cache_entries) && ok;
  ok = push(L"ml", L"refresh_seconds", std::to_wstring(next.refresh_seconds),
            next.refresh_seconds != before.refresh_seconds) && ok;
  ok = push(L"ml", L"uia_opt_out", next.uia_opt_out ? L"1" : L"0",
            next.uia_opt_out != before.uia_opt_out) && ok;
  ok = push(L"ml", L"stall_probe", next.stall_probe ? L"1" : L"0",
            next.stall_probe != before.stall_probe) && ok;
  ok = push(L"log", L"level", std::to_wstring(next.log_level),
            next.log_level != before.log_level) && ok;

  if (!ok) {
    SetStatus(s, (L"写入失败：" + failed + L"（请检查文件权限）").c_str());
    return false;
  }

  config::Reload();
  downloads::Reload();
  SetLogLevel(static_cast<LogLevel>(next.log_level));
  BroadcastConfigChanged();
  PruneIfShrunk(before, next);
  const bool lyric_ok = necloud_ml::ApplyLyricSettings(lyric);
  s->lyric_original = lyric;
  if (!lyric_ok) {
    SetStatus(s, L"歌词设置已应用，但写入 necloud.ini 失败。");
    return false;
  }
  s->saved = true;
  return true;
}

void CleanCache(SettingsState* s) {
  const config::Settings settings = *config::Current();
  std::wstring base = AppDataWinampDirectory();
  if (base.empty()) return;
  const cache::PruneStats api = cache::PruneDirectory(
      base + L"\\necloud_cache", L"*.bin",
      static_cast<unsigned long long>(settings.cache_max_mb) * 1024ull * 1024ull,
      settings.cache_max_age_days, 0);
  const cache::PruneStats covers = cache::PruneDirectory(
      base + L"\\necloud_covers", L"*.bin",
      static_cast<unsigned long long>(settings.cover_max_mb) * 1024ull * 1024ull,
      settings.cover_max_age_days, 0);
  UpdateUsage(s);
  wchar_t text[160];
  std::swprintf(text, _countof(text), L"已清理：接口 %u 个 / 封面 %u 个",
                api.deleted_expired + api.deleted_oversize,
                covers.deleted_expired + covers.deleted_oversize);
  SetStatus(s, text);
}

void OpenFolderOrFile(const std::wstring& path, bool folder) {
  if (path.empty()) return;
  if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
    std::wstring parent = path;
    size_t slash = parent.find_last_of(L"\\/");
    if (slash != std::wstring::npos) parent.resize(slash);
    ShellExecuteW(nullptr, L"open", parent.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
    return;
  }
  ShellExecuteW(nullptr, folder ? L"explore" : L"open", path.c_str(), nullptr,
                nullptr, SW_SHOWNORMAL);
}

void OpenLog() {
  std::wstring base = AppDataWinampDirectory();
  if (base.empty()) return;
  OpenFolderOrFile(base + L"\\necloud.log", false);
}

void OpenConfigDir() {
  std::wstring base = AppDataWinampDirectory();
  if (base.empty()) return;
  OpenFolderOrFile(base, true);
}

LRESULT CALLBACK SettingsProc(HWND hwnd, UINT message, WPARAM wparam,
                              LPARAM lparam) {
  SettingsState* s = StateOf(hwnd);
  switch (message) {
    case WM_CREATE: {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
      s = reinterpret_cast<SettingsState*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
      s->hwnd = hwnd;
      BuildUi(s);
      return 0;
    }
    case WM_TIMER:
      if (s && wparam == kLoginDisplayTimer) {
        UpdateAccount(s);
        return 0;
      }
      break;
    case WM_COMMAND: {
      if (!s) break;
      if (LOWORD(wparam)==7901) {
        BROWSEINFOW bi{}; bi.hwndOwner=hwnd; bi.lpszTitle=L"选择下载目录";
        bi.ulFlags=BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        if (auto pidl=SHBrowseForFolderW(&bi)) {
          wchar_t path[MAX_PATH]{};
          if (SHGetPathFromIDListW(pidl,path)) SetWindowTextW(s->directory,path);
          CoTaskMemFree(pidl);
        }
        return 0;
      }
      if (LOWORD(wparam) == kCheckLogin) {
        login_ui::Check();
        UpdateAccount(s);
        return 0;
      }
      const int id = LOWORD(wparam);
      if (id == IDOK) {
        if (SaveSettings(s)) {
          s->original = *config::Current();
          if (s->embedded) {
            SetStatus(s, L"已保存，立即生效。");
          } else {
            DestroyWindow(hwnd);
          }
        }
        return 0;
      }
      if (id == IDCANCEL) {
        if (s->embedded) {
          FillValues(s);
          SetStatus(s, L"已还原到本次打开时的值。");
        } else {
          DestroyWindow(hwnd);
        }
        return 0;
      }
      if (id == IDC_CACHE_CLEAN) {
        CleanCache(s);
        return 0;
      }
      if (id == IDC_OPEN_LOG) {
        OpenLog();
        return 0;
      }
      if (id == IDC_OPEN_DIR) {
        OpenConfigDir();
        return 0;
      }
      if (id == IDC_QUALITY && HIWORD(wparam) == CBN_SELCHANGE) {
        const int sel =
            static_cast<int>(SendMessageW(s->quality, CB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < 5) {
          if (!s->quality_enabled[sel]) {
            MessageBeep(MB_ICONWARNING);
            SendMessageW(s->quality, CB_SETCURSEL, s->quality_last, 0);
            SetStatus(s, L"该音质需要更高的会员等级，已保持原选择。");
            return 0;
          }
          s->quality_last = sel;
        }
        return 0;
      }
      break;
    }
    case WM_MEASUREITEM: {
      auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
      if (s && measure && measure->CtlID == IDC_LYRIC_FONT) {
        measure->itemHeight = Px(24);
        return TRUE;
      }
      if (s && measure && measure->CtlID == IDC_QUALITY) {
        measure->itemHeight = Px(18);
        return TRUE;
      }
      break;
    }
    case WM_DRAWITEM: {
      auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (!s || !draw) break;
      if (draw->CtlID == IDC_LYRIC_FONT) {
        DrawFontItem(s, draw);
        return TRUE;
      }
      if (draw->CtlID != IDC_QUALITY) break;
      const int index = static_cast<int>(draw->itemID);
      wchar_t text[160] = {};
      if (draw->itemID != static_cast<UINT>(-1)) {
        SendMessageW(draw->hwndItem, CB_GETLBTEXT, index,
                     reinterpret_cast<LPARAM>(text));
      }
      const bool enabled =
          index < 0 || index >= 5 ? true : s->quality_enabled[index];
      const bool selected = (draw->itemState & ODS_SELECTED) != 0;
      HBRUSH brush = GetSysColorBrush(selected ? COLOR_HIGHLIGHT
                                               : COLOR_WINDOW);
      FillRect(draw->hDC, &draw->rcItem, brush);
      SetBkMode(draw->hDC, TRANSPARENT);
      SetTextColor(draw->hDC,
                   selected ? GetSysColor(COLOR_HIGHLIGHTTEXT)
                            : (enabled ? GetSysColor(COLOR_WINDOWTEXT)
                                       : RGB(150, 150, 150)));
      RECT rc = draw->rcItem;
      rc.left += Px(6);
      DrawTextW(draw->hDC, text, -1, &rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      if (draw->itemState & ODS_FOCUS) {
        DrawFocusRect(draw->hDC, &draw->rcItem);
      }
      return TRUE;
    }
    case WM_NOTIFY: {
      auto* header = reinterpret_cast<NMHDR*>(lparam);
      if (s && header && header->idFrom == IDC_TAB &&
          header->code == TCN_SELCHANGE) {
        ShowPage(s, TabCtrl_GetCurSel(s->tab));
        return 0;
      }
      break;
    }
    case WM_CLOSE:
      if (!s || !s->embedded) DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (s && s->font) {
        DeleteObject(s->font);
        s->font = nullptr;
      }
      if (s) {
        for (auto& item : s->font_preview) {
          if (item.second) DeleteObject(item.second);
        }
        s->font_preview.clear();
      }
      return 0;
    case WM_NCDESTROY:
      if (s && s->embedded) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete s;
      }
      break;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

bool EnsureSettingsClass(HINSTANCE instance) {
  WNDCLASSEXW window_class = {};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = SettingsProc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hbrBackground =
      reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  window_class.lpszClassName = kSettingsClass;
  if (RegisterClassExW(&window_class)) return true;
  if (GetLastError() == ERROR_CLASS_ALREADY_EXISTS) return true;
  Log("[settings] RegisterClass failed: %s",
      Win32ErrorText(GetLastError()).c_str());
  return false;
}

bool ShowSettingsDialog(HWND owner) {
  if (g_open) return false;
  HWND existing = FindWindowW(kSettingsClass, nullptr);
  if (existing) {
    SetForegroundWindow(existing);
    return false;
  }

  EnsureCommonControls();
  g_dpi = QueryDpi();
  HINSTANCE instance = GetModuleHandleW(nullptr);
  EnsureSettingsClass(instance);

  SettingsState state;
  state.original = *config::Current();

  RECT owner_rect = {0, 0, 800, 600};
  if (owner) GetWindowRect(owner, &owner_rect);
  RECT rect = {0, 0, Px(470), Px(400)};
  const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
  const DWORD ex_style = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
  AdjustWindowRectEx(&rect, style, FALSE, ex_style);
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  const int x = owner_rect.left + ((owner_rect.right - owner_rect.left) - width) / 2;
  const int y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) - height) / 2;

  g_open = true;
  if (owner) EnableWindow(owner, FALSE);
  HWND hwnd = CreateWindowExW(ex_style, kSettingsClass, L"NECloud 设置", style, x,
                              y, width, height, owner, nullptr,
                              instance, &state);
  if (!hwnd) {
    Log("[settings] CreateWindow failed: %s",
        Win32ErrorText(GetLastError()).c_str());
    g_open = false;
    if (owner) EnableWindow(owner, TRUE);
    return false;
  }
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);
  SetFocus(state.tab);
  Log("[settings] dialog opened hwnd=%p", hwnd);

  MSG msg = {};
  while (IsWindow(hwnd)) {
    const BOOL result = GetMessageW(&msg, nullptr, 0, 0);
    if (result <= 0) break;
    if (!IsDialogMessageW(hwnd, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  if (msg.message == WM_QUIT) PostQuitMessage(static_cast<int>(msg.wParam));

  if (owner) {
    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
  }
  g_open = false;
  return state.saved;
}

INT_PTR CALLBACK PrefsPageProc(HWND dlg, UINT message, WPARAM wparam,
                               LPARAM lparam) {
  switch (message) {
    case WM_INITDIALOG: {
      EnsureCommonControls();
      // Winamp's preferences content area is already in physical pixels; using
      // the system DPI here would scale the fixed panel past its right edge.
      g_dpi = 96;
      EnsureSettingsClass(g_prefs.hInst);

      RECT rect = {0, 0, Px(410), Px(390)};
      GetClientRect(dlg, &rect);
      const int width =
          rect.right > 0
              ? std::min(static_cast<int>(rect.right), Px(410))
              : Px(410);
      const int height =
          rect.bottom > 0
              ? std::min(static_cast<int>(rect.bottom), Px(390))
              : Px(390);
      auto* state = new SettingsState();
      state->embedded = true;
      state->original = *config::Current();
      HWND panel = CreateWindowExW(
          WS_EX_CONTROLPARENT, kSettingsClass, L"",
          WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0,
          width, height, dlg, nullptr, g_prefs.hInst, state);
      if (!panel) {
        delete state;
        Log("[settings] prefs panel creation failed: %s",
            Win32ErrorText(GetLastError()).c_str());
        return FALSE;
      }
      SetWindowLongPtrW(dlg, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(panel));
      g_prefs_page_created = true;
      Log("[settings] prefs page created panel=%p size=%ldx%ld", panel,
          width, height);
      return TRUE;
    }
    case WM_SIZE: {
      HWND panel = reinterpret_cast<HWND>(
          GetWindowLongPtrW(dlg, GWLP_USERDATA));
      if (panel) {
        const int width =
            std::min<int>(LOWORD(lparam), Px(410));
        const int height =
            std::min<int>(HIWORD(lparam), Px(390));
        MoveWindow(panel, 0, 0, width, height, TRUE);
      }
      return TRUE;
    }
    case WM_DESTROY:
      SetWindowLongPtrW(dlg, GWLP_USERDATA, 0);
      g_prefs_page_created = false;
      return TRUE;
    default:
      break;
  }
  return FALSE;
}

bool RegisterPreferencesPage(HINSTANCE module, HWND winamp) {
  if (!module || !winamp) return false;
  g_prefs = {};
  g_prefs.hInst = module;
  g_prefs.dlgID = IDD_NECLOUD_PREFS;
  g_prefs.proc = reinterpret_cast<void*>(PrefsPageProc);
  g_prefs.name = const_cast<wchar_t*>(L"NECloud");
  g_prefs.where = 1;  // Plugins
  INT_PTR result = SendMessageW(
      winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(&g_prefs),
      IPC_ADD_PREFS_DLGW);
  g_prefs_registered = true;
  Log("[settings] prefs registered result=%lld dlg=%d",
      static_cast<long long>(result), g_prefs.dlgID);
  return true;
}

void UnregisterPreferencesPage(HWND winamp) {
  if (!g_prefs_registered || !winamp) return;
  SendMessageW(winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(&g_prefs),
               IPC_REMOVE_PREFS_DLG);
  g_prefs_registered = false;
  Log("[settings] prefs unregistered");
}

bool OpenPreferencesPage(HWND winamp) {
  if (!g_prefs_registered || !winamp) return false;
  SendMessageW(winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(&g_prefs),
               IPC_OPENPREFSTOPAGE);
  Log("[settings] prefs open requested");
  return true;
}

}  // namespace necloud

login_ui::QualityCaps login_ui::FetchCaps(long long song) {
  return necloud::FetchQualityCaps(song);
}
