#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "album_art_provider.h"
#include "lyric_window.h"
#include "settings_dialog.h"
#include "login_ui.h"
#include "tree_ids.h"
#include "downloads.h"
#include "../common/config.h"
#include "../necloud/http_client.h"
#include "../necloud/login_dialog.h"
#include "../necloud/util.h"
#include "../sdk/ml.h"
#include "../sdk/wa_ipc.h"
#include "../third_party/cjson/cJSON.h"

namespace {

using namespace necloud;

using namespace tree_ids;
constexpr UINT_PTR kRefreshTimerId = 0x4E43;
constexpr UINT_PTR kCoverTimerId = 0x4E44;
constexpr UINT_PTR kNowPlayingTimerId = 0x4E45;
constexpr UINT_PTR kFmTimerId = 0x4E47;
constexpr UINT_PTR kOverlayTimerId = 0x4E49;
constexpr UINT_PTR kNpParentSubclassId = 0x4E64;
constexpr UINT WM_NECLOUD_UI = WM_APP + 0x51;
constexpr wchar_t kUiClass[] = L"NECloud.MediaLibrary.MessageWindow";
constexpr wchar_t kViewClass[] = L"NECloud.MLView";
constexpr int kListId = 1;
constexpr int kSearchEditId = 2;
constexpr int kStatusId = 3;
constexpr int kSearchButtonId = 4;
constexpr int kKindSongId = 5;
constexpr int kKindAlbumId = 6;
constexpr int kKindPlaylistId = 7;
constexpr int kBackButtonId = 8;
constexpr int kLocateButtonId = 9;
constexpr int kToastId = 10;
constexpr UINT kLvmScroll = 0x1000 + 20;  // LVM_SCROLL
constexpr UINT_PTR kFilterTimerId = 0x4E46;
constexpr UINT_PTR kToastTimerId = 0x4E48;
constexpr UINT kMenuLike = 1;
// 「添加到歌单」子菜单的命令 ID 从这里开始，索引对应 g_add_menu_ids。
constexpr UINT kMenuAddBase = 0x400;
constexpr int kTrackRefreshSeconds = 60;
constexpr int kOnlineSearchPageSize = 100;
constexpr int kWinampPlayCommand = 40045;
constexpr int kWinampPrevCommand = 40044;
constexpr int kCoverSize = 32;
constexpr int kToastHeight = 26;
constexpr size_t kMaxCoversPerView = 80;
constexpr size_t kMaxCoverJobs = 256;
// radio/get 实测每批约 3 首：9 = 3 次调用刚好装满，10 会多打一次并丢弃 2 首。
constexpr int kFmInitialTracks = 9;
constexpr int kFmNextTracks = 6;
constexpr int kFmLeadTracks = 3;
constexpr UINT_PTR kWinampSubclassId = 0x4E4300F1;
// 媒体库「正在播放」：false = 保留 Winamp 自带节点，不再替换。
constexpr bool kReplaceBuiltinNowPlaying = false;
// IPC_PE_GETINDEXTITLEW（仅进程内）返回标题与已格式化的时长。
constexpr int kIpcPeGetIndexTitleW = 201;

struct PeFileInfo2W {
  int fileindex;
  wchar_t filetitle[256];
  wchar_t filelength[16];
};

winampMediaLibraryPlugin g_plugin = {};

UINT FmStopMessage() {
  static const UINT message = RegisterWindowMessageW(L"NECloud.FmStop");
  return message;
}

// ---- UI 线程停顿采样器（诊断用，由 necloud.ini [ml] stall_probe=1 开启）----
std::thread g_stall_thread;
std::atomic<bool> g_stall_stop{false};
DWORD g_ui_thread_id = 0;
bool g_uia_opt_out = false;

// UIAutomationClient.h 里的 UiaRootObjectId，避免额外引入 uiautomationcore。
constexpr LONG UiaRootObjectIdValue = -25;

void StallLog(const char* text) {
  wchar_t path[MAX_PATH] = {};
  DWORD n = GetEnvironmentVariableW(L"APPDATA", path, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return;
  std::wstring file(path);
  file += L"\\Winamp\\necloud-stall.log";
  HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  SYSTEMTIME st = {};
  GetLocalTime(&st);
  char line[512];
  int len = std::snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u %s\r\n",
                          st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                          text);
  DWORD written = 0;
  WriteFile(h, line, static_cast<DWORD>(len), &written, nullptr);
  CloseHandle(h);
}

void SampleUiThreadOnce() {
  HANDLE thread = OpenThread(
      THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
      FALSE, g_ui_thread_id);
  if (!thread) return;
  DWORD previous = SuspendThread(thread);
  if (previous == static_cast<DWORD>(-1)) {
    CloseHandle(thread);
    return;
  }
  CONTEXT context = {};
  context.ContextFlags = CONTEXT_CONTROL;
  if (GetThreadContext(thread, &context)) {
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(context.Eip),
                           &module) &&
        module) {
      wchar_t path[MAX_PATH] = {};
      GetModuleFileNameW(module, path, MAX_PATH);
      const wchar_t* name = wcsrchr(path, L'\\');
      name = name ? name + 1 : path;
      char narrow[128] = {};
      WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow),
                          nullptr, nullptr);
      char line[256];
      std::snprintf(line, sizeof(line), "[stall] pc=%s+0x%llX", narrow,
                    static_cast<unsigned long long>(
                        static_cast<uintptr_t>(context.Eip) -
                        reinterpret_cast<uintptr_t>(module)));
      StallLog(line);
    }
  }
  ResumeThread(thread);
  CloseHandle(thread);
}

void StallWatchdog();

HINSTANCE g_instance = nullptr;
ULONG_PTR g_gdiplus_token = 0;
HWND g_ui_window = nullptr;

void StallWatchdogImpl() {
  while (!g_stall_stop.load()) {
    if (!g_ui_window) {
      Sleep(100);
      continue;
    }
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(g_ui_window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 70,
                             &result)) {
      // UI 线程已忙 >70ms，抓三次样本，看到它停在哪个模块。
      for (int i = 0; i < 3 && !g_stall_stop.load(); ++i) {
        SampleUiThreadOnce();
        Sleep(25);
      }
      Sleep(40);
      continue;
    }
    Sleep(15);
  }
}

void StallWatchdog() {
  while (!g_stall_stop.load()) {
    try {
      StallWatchdogImpl();
      return;
    } catch (const std::exception& e) {
      LogError("[fault] stall watchdog: %s", e.what());
    } catch (...) {
      LogError("[fault] stall watchdog: unknown");
    }
    if (g_stall_stop.load()) return;
    Sleep(250);
  }
}
HANDLE g_root = nullptr;
HANDLE g_liked = nullptr;
HANDLE g_daily = nullptr;
HANDLE g_fm = nullptr;
HANDLE g_recent = nullptr;
HANDLE g_created_playlists = nullptr;
HANDLE g_subscribed_playlists = nullptr;
HANDLE g_account = nullptr;
HANDLE g_account_settings = nullptr;
HANDLE g_albums = nullptr;
HANDLE g_online_search = nullptr;

struct PlaylistNode {
  HANDLE handle = nullptr;
  UINT_PTR node_id = 0;
  std::wstring name;
  int track_count = 0;
  bool subscribed = false;
};

std::map<UINT_PTR, long long> g_playlist_ids;        // node id -> playlist id
std::map<long long, PlaylistNode> g_playlist_nodes;  // playlist id -> node
std::vector<long long> g_playlist_order;             // current tree order
HANDLE g_empty_handle = nullptr;
HANDLE g_empty_subscribed_handle = nullptr;

// 媒体库「正在播放」：系统节点被替换成我们自己的节点。
// g_now_playing_item_id 是 gen_ml 在 INSERTW 之后分配的 ID，
// 与新节点的 ML_MSG_TREE_ONCLICK/ONCREATEVIEW 的 param1 对应。
HANDLE g_now_playing_item = nullptr;
UINT_PTR g_now_playing_item_id = 0;

bool IsNowPlayingId(UINT_PTR id) {
  return id == kNowPlayingId ||
         (g_now_playing_item_id != 0 && id == g_now_playing_item_id);
}

int NpIpcInt(HWND winamp, LPARAM command) {
  DWORD_PTR result = 0;
  if (!winamp ||
      !SendMessageTimeoutW(winamp, WM_WA_IPC, 0, command, SMTO_ABORTIFHUNG,
                           250, &result)) {
    return -1;
  }
  return static_cast<int>(result);
}

struct AlbumNode {
  HANDLE handle = nullptr;
  UINT_PTR node_id = 0;
  std::wstring name;
  std::wstring artist;
  std::wstring cover_url;
  int size = 0;
};

std::map<UINT_PTR, long long> g_album_ids;        // node id -> album id
std::map<long long, AlbumNode> g_album_nodes;     // album id -> node
std::vector<long long> g_album_order;             // current tree order
HANDLE g_album_empty_handle = nullptr;
HANDLE g_album_placeholder_handle = nullptr;
bool g_albums_loaded = false;
bool g_albums_materialized = false;
std::chrono::steady_clock::time_point g_albums_loaded_at;
std::atomic<bool> g_loading_albums{false};

UINT_PTR g_selected_id = 0;
bool g_playlists_loaded = false;
std::chrono::steady_clock::time_point g_playlists_loaded_at;
std::atomic<bool> g_loading_playlists{false};

std::atomic<bool> g_stop{false};
std::mutex g_jobs_mutex;
std::condition_variable g_jobs_cv;
std::deque<std::wstring> g_jobs;
std::deque<std::wstring> g_cover_jobs;
std::set<long long> g_prefetched_covers;
std::thread g_worker;

struct PlaylistEntry {
  long long id = 0;
  std::wstring name;
  int track_count = 0;
  int special_type = 0;
  bool subscribed = false;
};

struct AlbumEntry {
  long long id = 0;
  std::wstring name;
  std::wstring artist;
  std::wstring cover_url;
  int size = 0;
};

std::vector<AlbumEntry> g_album_entries;

struct StreamEntry {
  std::wstring url;
  std::wstring title;
  std::wstring artist;
  std::wstring album;
  std::wstring cover_url;
  long long album_id = 0;
  int duration = -1;
};

struct FmState {
  bool active = false;
  bool fetching = false;
  uint64_t generation = 0;
  ULONGLONG grace_until = 0;
  ULONGLONG retry_after = 0;
  int empty_ticks = 0;
  int foreign_ticks = 0;
  int batches = 0;
  size_t appended = 0;
  int cached_pos = -1;
  int cached_len = 0;
  bool cached_fm = false;
};
FmState g_fm_state;
bool g_fm_start_pending = false;
bool g_winamp_subclassed = false;

struct TrackEntry {
  long long id = 0;
  std::wstring name;
  std::wstring artist;
  std::wstring album;
  std::wstring cover_url;
  int duration = -1;
};

// 私人 FM 的镜像队列：与原生播放列表逐项对应（index = 播放列表位置）。
std::vector<TrackEntry> g_fm_queue;

enum class SearchKind { Song = 0, Album = 1, Playlist = 2 };

struct SearchEntity {
  long long id = 0;
  std::wstring title;
  std::wstring sub;
  std::wstring meta;
  std::wstring cover_url;
};

const wchar_t* SearchKindName(SearchKind kind) {
  switch (kind) {
    case SearchKind::Album:
      return L"album";
    case SearchKind::Playlist:
      return L"playlist";
    default:
      return L"song";
  }
}

// 专辑/歌单与歌曲共用封面缓存，但 id 空间不同：用高位区段合成缓存键，
// 不修改服务端接口，也避免和真实歌曲 id 撞车。
long long EntityCoverKey(SearchKind kind, long long id) {
  switch (kind) {
    case SearchKind::Album:
      return 0x4000000000000000LL + id;
    case SearchKind::Playlist:
      return 0x2000000000000000LL + id;
    default:
      return id;
  }
}

struct ViewState {
  HWND hwnd = nullptr;
  HWND list = nullptr;
  HWND search = nullptr;
  HWND search_button = nullptr;
  HWND locate_button = nullptr;
  HWND kind_buttons[3] = {nullptr, nullptr, nullptr};
  HWND back_button = nullptr;
  HWND status = nullptr;
  HWND toast = nullptr;
  HIMAGELIST covers = nullptr;
  UINT_PTR item = 0;
  std::vector<TrackEntry> tracks;
  // 列表行号只在 visible_indices 内有效；歌曲自身索引始终回到 tracks。
  std::vector<size_t> visible_indices;
  std::wstring filter;
  bool online_search = false;
  SearchKind search_kind = SearchKind::Song;
  std::vector<SearchEntity> entities;
  // 专辑/歌单详情态：列表回到曲目模型，返回时恢复搜索快照。
  bool detail_open = false;
  std::wstring detail_title;
  std::vector<SearchEntity> saved_entities;
  std::wstring saved_query;
  int saved_total = 0;
  bool saved_has_more = false;
  int saved_top = 0;
  std::wstring online_query;
  std::wstring search_error;
  uint64_t search_serial = 0;
  int search_total = 0;
  bool search_has_more = false;
  bool search_loading = false;
  // 在线搜索分页：search_next_offset 是下一页请求的服务端 offset；
  // search_loading_more 与首屏 search_loading 分开，避免状态栏误报。
  int search_next_offset = 0;
  bool search_loading_more = false;
  bool search_tail_repairing = false;
  bool search_tail_repair_done = false;
  std::wstring search_more_error;
  std::chrono::steady_clock::time_point search_retry_at;
  // 虚拟列表（LVS_OWNERDATA）按行取文本时的稳定存储。
  std::vector<std::wstring> row_index;
  std::vector<std::wstring> row_duration;
  std::map<long long, int> row_by_id;
  std::map<long long, int> cover_indices;
  std::set<long long> cover_requested;
  bool loaded = false;
  bool loading = false;
  // UIA/MSAA 客户端枚举该列表时，comctl32 v5 会在 UI 线程构造成百上千个
  // 无障碍对象（实测单次约 190 ms）。uia_opt_out 打开时对 WM_GETOBJECT
  // 直接返回 0，客户端不会继续枚举子项。
  bool uia_suppressed_logged = false;
  // 「正在播放」视图缓存：长度变化才重建，播放位置变化只挪选中行。
  int now_playing_pos = -1;
  int now_playing_row = -1;
  std::chrono::steady_clock::time_point loaded_at;
  WNDPROC list_proc = nullptr;
  WNDPROC search_proc = nullptr;
};

std::map<UINT_PTR, ViewState*> g_views;

// 原生「正在播放」节点：不改树，只把系统右侧视图用队列镜像盖住。
HWND g_np_overlay = nullptr;
HWND g_np_overlay_parent = nullptr;

// 收藏状态：账号级集合，只在 UI 线程读写。worker 只负责请求与回传。
std::set<long long> g_liked_ids;
bool g_liked_ids_loaded = false;
bool g_liked_ids_requested = false;

// 视图重建（换皮肤 / 重开媒体库）时复用已解码的 32x32 缩略图，
// 避免重新走 HTTP + GDI+ 解码。
std::mutex g_thumb_mutex;
std::map<long long, std::vector<uint8_t>> g_thumb_cache;
constexpr size_t kMaxThumbCache = 2048;

constexpr UINT_PTR kAccountTimer = 0x4E50;
unsigned g_session_epoch = 0;
long long g_caps_song = 0;
bool g_caps_requested = false;
bool g_caps_pending = false;
ULONGLONG g_next_auth_probe = 0;

struct UiAction {
  unsigned epoch = 0;
  login_ui::QualityCaps caps;
  bool expired = false;
  bool signed_in = false;
  std::wstring account_title;
  enum class Type {
    PlaylistsReady,
    PlaylistsFailed,
    AlbumsReady,
    AlbumsFailed,
    PlayStreams,
    TracksReady,
    SearchReady,
    SearchFailed,
    CoverReady,
    LikedIdsReady,
    LikedIdsFailed,
    LikeReady,
    LikeFailed,
    PlaylistAddReady,
    PlaylistAddFailed,
    AccountChecked,
    CapsReady
  };
  Type type = Type::PlaylistsFailed;
  UINT_PTR item = 0;
  long long track_id = 0;
  long long playlist_id = 0;
  bool ok = false;
  bool from_cache = false;
  bool complete = true;
  bool fm = false;
  bool append = false;
  uint64_t fm_generation = 0;
  std::vector<PlaylistEntry> playlists;
  std::vector<AlbumEntry> albums;
  std::vector<StreamEntry> streams;
  std::vector<TrackEntry> tracks;
  std::vector<SearchEntity> entities;
  std::vector<long long> ids;
  bool liked = false;
  SearchKind kind = SearchKind::Song;
  std::wstring query;
  uint64_t search_serial = 0;
  int total = 0;
  int offset = 0;
  bool has_more = false;
  // Decoded 32x32 BGRA thumbnail, produced on the worker thread.
  std::vector<unsigned char> thumb;
  int thumb_w = 0;
  int thumb_h = 0;
  std::string error;
};

// 在线搜索只做进程内短缓存，不把查询词写入磁盘。
struct SearchCacheEntry {
  std::vector<TrackEntry> tracks;
  std::vector<SearchEntity> entities;
  SearchKind kind = SearchKind::Song;
  int total = 0;
  bool has_more = false;
  std::chrono::steady_clock::time_point stored_at;
  uint64_t last_used = 0;
};

constexpr int kSearchCacheTtlSeconds = 300;
constexpr size_t kSearchCacheMaxEntries = 64;
std::map<std::wstring, SearchCacheEntry> g_search_cache;
uint64_t g_search_cache_tick = 0;
std::atomic<bool> g_clear_search_cache{false};

LRESULT CALLBACK UiWndProc(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam);

HANDLE AddItem(UINT_PTR parent_id, UINT_PTR id, const std::wstring& title,
               bool has_children) {
  if (!g_plugin.hwndLibraryParent || title.empty()) return nullptr;
  MLTREEITEMW item = {};
  item.size = sizeof(item);
  item.id = id;
  item.parentId = parent_id;
  item.title = const_cast<wchar_t*>(title.c_str());
  item.titleLen = title.size();
  item.hasChildren = has_children ? TRUE : FALSE;
  item.imageIndex = -1;
  HANDLE handle = reinterpret_cast<HANDLE>(SendMessageW(
      g_plugin.hwndLibraryParent, WM_ML_IPC,
      reinterpret_cast<WPARAM>(&item), ML_IPC_TREEITEM_ADDW));
  Log("[ml] add id=%llu parent=%llu handle=%p title=%s",
      static_cast<unsigned long long>(id),
      static_cast<unsigned long long>(parent_id), handle,
      WideToUtf8(title).c_str());
  return handle;
}

void DeleteItem(HANDLE handle) {
  if (!g_plugin.hwndLibraryParent || !handle) return;
  SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
               reinterpret_cast<WPARAM>(handle), ML_IPC_TREEITEM_DELETE);
}

bool SetItemTitle(HANDLE handle, const std::wstring& title) {
  if (!g_plugin.hwndLibraryParent || !handle || title.empty()) return false;
  MLTREEITEMINFOW info = {};
  info.item.size = sizeof(MLTREEITEMW);
  info.item.title = const_cast<wchar_t*>(title.c_str());
  info.item.titleLen = title.size();
  info.mask = MLTI_TEXT;
  info.handle = reinterpret_cast<UINT_PTR>(handle);
  INT_PTR result = SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
                                reinterpret_cast<WPARAM>(&info),
                                ML_IPC_TREEITEM_SETINFOW);
  Log("[ml] set title handle=%p result=%lld title=%s", handle,
      static_cast<long long>(result),
      handle == g_account ? "[account]" : WideToUtf8(title).c_str());
  return result != 0;
}

bool MlGetItemInfo(HANDLE handle, UINT_PTR* id, std::wstring* title) {
  if (!g_plugin.hwndLibraryParent || !handle) return false;
  wchar_t buffer[256] = {};
  MLTREEITEMINFOW info = {};
  info.item.size = sizeof(MLTREEITEMW);
  info.item.title = buffer;
  info.item.titleLen = _countof(buffer);
  info.mask = MLTI_TEXT | MLTI_ID;
  info.handle = reinterpret_cast<UINT_PTR>(handle);
  INT_PTR ok = SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
                            reinterpret_cast<WPARAM>(&info),
                            ML_IPC_TREEITEM_GETINFOW);
  if (!ok) return false;
  if (id) *id = info.item.id;
  if (title) *title = buffer;
  return true;
}

HANDLE MlRootItem() {
  if (!g_plugin.hwndLibraryParent) return nullptr;
  return reinterpret_cast<HANDLE>(SendMessageW(
      g_plugin.hwndLibraryParent, WM_ML_IPC, 0, ML_IPC_TREEITEM_GETROOT));
}

HANDLE MlNextItem(HANDLE handle) {
  if (!g_plugin.hwndLibraryParent || !handle) return nullptr;
  return reinterpret_cast<HANDLE>(SendMessageW(
      g_plugin.hwndLibraryParent, WM_ML_IPC,
      reinterpret_cast<WPARAM>(handle), ML_IPC_TREEITEM_GETNEXT));
}

bool IsBuiltinNowPlayingTitle(const std::wstring& title) {
  return title == L"正在播放" || title == L"Now Playing";
}

// 把系统自带的「正在播放」替换成本插件节点：
// 先在系统节点后面插入我们的节点（拿到 gen_ml 分配的 ID），再删掉系统节点，
// 这样我们的节点会占据媒体库最顶部的位置。
void EnsureNowPlayingNode() {
  if (!kReplaceBuiltinNowPlaying) return;
  if (!g_plugin.hwndLibraryParent) return;
  if (g_now_playing_item && g_now_playing_item_id) {
    // 系统节点可能被 gen_ml 重新创建；只清理不属于我们的同名节点。
    for (HANDLE h = MlRootItem(); h; h = MlNextItem(h)) {
      UINT_PTR id = 0;
      std::wstring title;
      if (!MlGetItemInfo(h, &id, &title)) continue;
      if (!IsBuiltinNowPlayingTitle(title)) continue;
      if (h == g_now_playing_item || id == g_now_playing_item_id) continue;
      DeleteItem(h);
      Log("[ml] builtin now playing removed again");
    }
    return;
  }

  HANDLE builtin = nullptr;
  UINT_PTR builtin_id = 0;
  for (HANDLE h = MlRootItem(); h; h = MlNextItem(h)) {
    UINT_PTR id = 0;
    std::wstring title;
    if (!MlGetItemInfo(h, &id, &title)) continue;
    if (!IsBuiltinNowPlayingTitle(title)) continue;
    builtin = h;
    builtin_id = id;
    break;
  }

  if (builtin) {
    MLTREEITEMW item = {};
    item.size = sizeof(item);
    item.id = builtin_id;  // INSERTW：插入到这个 ID 之后
    item.parentId = 0;
    item.title = const_cast<wchar_t*>(L"正在播放");
    item.titleLen = 4;
    item.hasChildren = FALSE;
    item.imageIndex = -1;
    HANDLE handle = reinterpret_cast<HANDLE>(SendMessageW(
        g_plugin.hwndLibraryParent, WM_ML_IPC,
        reinterpret_cast<WPARAM>(&item), ML_IPC_TREEITEM_INSERTW));
    if (!handle) return;
    UINT_PTR assigned_id = 0;
    std::wstring title;
    if (!MlGetItemInfo(handle, &assigned_id, &title)) {
      DeleteItem(handle);
      return;
    }
    DeleteItem(builtin);
    g_now_playing_item = handle;
    g_now_playing_item_id = assigned_id;
    Log("[ml] now playing replaced id=%llu builtin=%llu",
        static_cast<unsigned long long>(assigned_id),
        static_cast<unsigned long long>(builtin_id));
    return;
  }

  // 系统节点不存在（不同语言或已被替换过）：直接追加到根。
  HANDLE handle = AddItem(0, kNowPlayingId, L"正在播放", false);
  if (!handle) return;
  g_now_playing_item = handle;
  g_now_playing_item_id = kNowPlayingId;
  Log("[ml] now playing appended id=%llu",
      static_cast<unsigned long long>(kNowPlayingId));
}

// 节点 ID 由歌单 ID 稳定派生：歌单顺序变化、增删其它歌单都不会让已有节点换 ID，
// 因此选中状态、展开状态和点击分发都能保持。冲突时线性探测。
UINT_PTR AllocNodeId(long long playlist_id) {
  uint64_t x = static_cast<uint64_t>(playlist_id);
  uint32_t h = static_cast<uint32_t>(x ^ (x >> 32));
  h ^= h >> 16;
  h *= 0x7feb352du;
  h ^= h >> 15;
  h *= 0x846ca68bu;
  h ^= h >> 16;
  UINT_PTR id = kPlaylistBase + (h % kPlaylistSpan);
  while (g_playlist_ids.find(id) != g_playlist_ids.end()) {
    ++id;
    if (id >= kPlaylistBase + kPlaylistSpan) id = kPlaylistBase;
  }
  return id;
}

UINT_PTR AllocAlbumNodeId(long long album_id) {
  uint64_t x = static_cast<uint64_t>(album_id);
  uint32_t h = static_cast<uint32_t>(x ^ (x >> 32));
  h ^= h >> 16;
  h *= 0x7feb352du;
  h ^= h >> 15;
  h *= 0x846ca68bu;
  h ^= h >> 16;
  UINT_PTR id = kAlbumBase + (h % kAlbumSpan);
  while (g_album_ids.find(id) != g_album_ids.end()) {
    ++id;
    if (id >= kAlbumBase + kAlbumSpan) id = kAlbumBase;
  }
  return id;
}

int ServerPort() {
  int port = config::Current()->port;
  return port > 0 && port <= 65535 ? port : 8787;
}

// [ml] refresh_seconds：歌单树自动同步间隔，默认 300 秒，下限 5 秒。
int RefreshSeconds() {
  return config::Current()->refresh_seconds;
}

bool HttpGet(const std::wstring& path, std::string* body,
             std::string* error) {
  if (!body) return false;
  int port = ServerPort();
  std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port) + path;
  HttpResponse response;
  if (!HttpRequest(L"GET", url, {}, std::string(), &response, error)) {
    return false;
  }
  if (response.status != 200) {
    if (error) {
      *error = "HTTP " + std::to_string(response.status) + " from " +
               WideToUtf8(path);
    }
    return false;
  }
  *body = std::move(response.body);
  return true;
}

std::string UrlEncode(const std::string& text) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size() * 3);
  for (unsigned char c : text) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(hex[c >> 4]);
      out.push_back(hex[c & 0x0F]);
    }
  }
  return out;
}

std::string UrlDecode(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      const int high = hex(value[i + 1]);
      const int low = hex(value[i + 2]);
      if (high >= 0 && low >= 0) {
        out.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    out.push_back(value[i] == '+' ? ' ' : value[i]);
  }
  return out;
}

uint64_t SnapshotHash(const std::string& text) {
  uint64_t hash = 1469598103934665603ull;
  for (unsigned char c : text) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return hash;
}

void PruneSnapshots(const std::wstring& directory) {
  FILETIME now_filetime = {};
  GetSystemTimeAsFileTime(&now_filetime);
  ULARGE_INTEGER now = {};
  now.LowPart = now_filetime.dwLowDateTime;
  now.HighPart = now_filetime.dwHighDateTime;
  const ULONGLONG max_age =
      static_cast<ULONGLONG>(config::Current()->snapshot_max_age_days) * 24ull *
      60ull * 60ull * 10000000ull;

  WIN32_FIND_DATAW data = {};
  std::wstring pattern = directory + L"\\*.bin";
  HANDLE find = FindFirstFileW(pattern.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return;
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    ULARGE_INTEGER written = {};
    written.LowPart = data.ftLastWriteTime.dwLowDateTime;
    written.HighPart = data.ftLastWriteTime.dwHighDateTime;
    if (now.QuadPart > written.QuadPart &&
        now.QuadPart - written.QuadPart > max_age) {
      std::wstring path = directory + L"\\" + data.cFileName;
      DeleteFileW(path.c_str());
    }
  } while (FindNextFileW(find, &data));
  FindClose(find);
}

std::wstring SnapshotDirectory() {
  static const std::wstring directory = [] {
    std::wstring base = AppDataWinampDirectory();
    if (base.empty()) return std::wstring();
    std::wstring path = base + L"\\necloud_mlcache";
    CreateDirectoryW(path.c_str(), nullptr);
    PruneSnapshots(path);
    return path;
  }();
  return directory;
}

std::wstring SnapshotPathFor(const std::wstring& key) {
  std::wstring directory = SnapshotDirectory();
  if (directory.empty()) return std::wstring();
  uint64_t session_stamp = 0;
  std::wstring session_path =
      AppDataWinampDirectory() + L"\\necloud.session";
  WIN32_FILE_ATTRIBUTE_DATA attributes = {};
  if (GetFileAttributesExW(session_path.c_str(), GetFileExInfoStandard,
                           &attributes)) {
    ULARGE_INTEGER written = {};
    written.LowPart = attributes.ftLastWriteTime.dwLowDateTime;
    written.HighPart = attributes.ftLastWriteTime.dwHighDateTime;
    session_stamp = written.QuadPart;
  }
  uint64_t hash = SnapshotHash(
      WideToUtf8(key) + "|session=" + std::to_string(session_stamp));
  wchar_t name[48];
  swprintf_s(name, L"\\%016llx.bin",
             static_cast<unsigned long long>(hash));
  return directory + name;
}

bool ReadSnapshot(const std::wstring& path, std::string* body, int* age_seconds) {
  if (path.empty() || !body) return false;
  std::string data;
  if (!ReadFileUtf8(path, &data)) return false;
  size_t newline = data.find('\n');
  if (newline == std::string::npos || data.compare(0, 8, "MLCACHE1") != 0) {
    return false;
  }
  long long saved_at = std::strtoll(data.c_str() + 8, nullptr, 10);
  if (saved_at <= 0) return false;
  long long now = static_cast<long long>(std::time(nullptr));
  int age = now > saved_at ? static_cast<int>(now - saved_at) : 0;
  if (age > config::Current()->snapshot_max_age_days * 24 * 60 * 60) return false;
  body->assign(data, newline + 1, std::string::npos);
  if (body->empty()) return false;
  if (age_seconds) *age_seconds = age;
  return true;
}

void WriteSnapshot(const std::wstring& path, const std::string& body) {
  if (path.empty() || body.empty()) return;
  char header[40];
  int len = std::snprintf(header, sizeof(header), "MLCACHE1 %lld\n",
                          static_cast<long long>(std::time(nullptr)));
  std::string data(header, static_cast<size_t>(len));
  data += body;
  std::wstring temp = path + L".tmp." +
                      std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(GetTickCount64());
  if (!WriteFileUtf8(temp, data)) {
    DeleteFileW(temp.c_str());
    return;
  }
  if (!MoveFileExW(temp.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
  }
}

void ClearSnapshots() {
  std::wstring directory = SnapshotDirectory();
  if (directory.empty()) return;
  WIN32_FIND_DATAW data = {};
  std::wstring pattern = directory + L"\\*.bin";
  HANDLE find = FindFirstFileW(pattern.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return;
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    std::wstring path = directory + L"\\" + data.cFileName;
    DeleteFileW(path.c_str());
  } while (FindNextFileW(find, &data));
  FindClose(find);
}

bool IsPlaylistItem(UINT_PTR id, long long* playlist_id);
bool IsAlbumItem(UINT_PTR id, long long* album_id);
void EnqueueJob(std::wstring job);
void BeginFmSession();
void StopFmSession(bool restore);
void FmTick();
void AppendFmStreams(const std::vector<StreamEntry>& streams);
bool IsBuiltinNowPlayingId(UINT_PTR id);
void ShowNowPlayingOverlay();
void HideNowPlayingOverlay();
void SyncOverlayToView(HWND current);

std::wstring FormatDuration(int seconds) {
  if (seconds <= 0) return L"";
  wchar_t text[16];
  swprintf_s(text, L"%d:%02d", seconds / 60, seconds % 60);
  return text;
}

size_t VisibleCount(const ViewState* view) {
  return view ? view->visible_indices.size() : 0;
}

size_t TrackIndexAtRow(const ViewState* view, int row) {
  if (!view || row < 0 ||
      static_cast<size_t>(row) >= view->visible_indices.size()) {
    return 0;
  }
  return view->visible_indices[static_cast<size_t>(row)];
}

std::wstring TrimSearchQuery(const std::wstring& text) {
  size_t first = 0;
  while (first < text.size() &&
         std::iswspace(static_cast<wint_t>(text[first]))) {
    ++first;
  }
  size_t last = text.size();
  while (last > first &&
         std::iswspace(static_cast<wint_t>(text[last - 1]))) {
    --last;
  }
  return text.substr(first, last - first);
}

std::wstring FoldSearchText(const std::wstring& text) {
  std::wstring folded;
  folded.reserve(text.size());
  for (wchar_t ch : text) {
    folded.push_back(static_cast<wchar_t>(std::towlower(ch)));
  }
  return folded;
}

bool MatchFilter(const TrackEntry& track, const std::wstring& filter) {
  if (filter.empty()) return true;
  const std::wstring haystack =
      FoldSearchText(track.name + L"\n" + track.artist + L"\n" + track.album);
  size_t pos = 0;
  while (pos < filter.size()) {
    while (pos < filter.size() &&
           std::iswspace(static_cast<wint_t>(filter[pos]))) {
      ++pos;
    }
    const size_t start = pos;
    while (pos < filter.size() &&
           !std::iswspace(static_cast<wint_t>(filter[pos]))) {
      ++pos;
    }
    if (start == pos) continue;
    const std::wstring term =
        FoldSearchText(filter.substr(start, pos - start));
    if (haystack.find(term) == std::wstring::npos) return false;
  }
  return true;
}

void SetupColumns(ViewState* view) {
  if (!view || !view->list) return;
  while (ListView_DeleteColumn(view->list, 0)) {
  }
  struct Column {
    const wchar_t* text;
    int width;
  };
  const Column song_columns[] = {{L"封面", 42}, {L"#", 32},   {L"标题", 260},
                                 {L"歌手", 150}, {L"专辑", 180}, {L"时长", 48}};
  const Column album_columns[] = {
      {L"封面", 42}, {L"专辑", 260}, {L"歌手", 150}, {L"曲目数", 64}};
  const Column playlist_columns[] = {
      {L"封面", 42}, {L"歌单", 260}, {L"创建者", 150}, {L"歌曲数", 64}};
  const bool entity_mode =
      view->online_search && view->search_kind != SearchKind::Song;
  const Column* columns = song_columns;
  int count = static_cast<int>(_countof(song_columns));
  if (entity_mode) {
    if (view->search_kind == SearchKind::Album) {
      columns = album_columns;
      count = static_cast<int>(_countof(album_columns));
    } else {
      columns = playlist_columns;
      count = static_cast<int>(_countof(playlist_columns));
    }
  }
  for (int i = 0; i < count; ++i) {
    LVCOLUMNW column = {};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<wchar_t*>(columns[i].text);
    column.cx = columns[i].width;
    column.iSubItem = i;
    ListView_InsertColumn(view->list, i, &column);
  }
}

void LayoutColumns(ViewState* view, int width) {
  if (!view || !view->list || width < 120) return;
  if (view->online_search && view->search_kind != SearchKind::Song &&
      !view->detail_open) {
    const int cover_width = 42;
    const int meta_width = width >= 360 ? 64 : 52;
    const int remaining =
        std::max(0, width - cover_width - meta_width - 4);
    ListView_SetColumnWidth(view->list, 0, cover_width);
    ListView_SetColumnWidth(view->list, 1, remaining * 58 / 100);
    ListView_SetColumnWidth(view->list, 2, remaining * 42 / 100);
    ListView_SetColumnWidth(view->list, 3, meta_width);
    return;
  }
  const int cover_width = 42;
  const int index_width = 32;
  const int duration_width = 48;
  const int remaining =
      width - cover_width - index_width - duration_width - 4;
  ListView_SetColumnWidth(view->list, 0, cover_width);
  ListView_SetColumnWidth(view->list, 1, index_width);
  ListView_SetColumnWidth(view->list, 5, duration_width);
  if (width >= 660) {
    ListView_SetColumnWidth(view->list, 2, remaining * 42 / 100);
    ListView_SetColumnWidth(view->list, 3, remaining * 24 / 100);
    ListView_SetColumnWidth(view->list, 4, remaining * 34 / 100);
  } else {
    ListView_SetColumnWidth(view->list, 2, remaining * 60 / 100);
    ListView_SetColumnWidth(view->list, 3, remaining * 40 / 100);
    ListView_SetColumnWidth(view->list, 4, 0);
  }
}

void LayoutChildren(ViewState* view, int width, int height) {
  if (!view || !view->list) return;
  width = std::max(0, width);
  height = std::max(0, height);
  int top = 0;
  if (view->detail_open && view->back_button) {
    MoveWindow(view->back_button, 4, 3, 116, 24, TRUE);
    top = 30;
  } else if (view->search) {
    int edit_x = 4;
    if (view->kind_buttons[0]) {
      const int kind_width = 42;
      for (int i = 0; i < 3; ++i) {
        if (!view->kind_buttons[i]) continue;
        MoveWindow(view->kind_buttons[i], 4 + i * (kind_width + 2), 3,
                   kind_width, 24, TRUE);
      }
      edit_x = 4 + 3 * (kind_width + 2) + 4;
    }
    int edit_width = std::max(0, width - 8);
    // 右侧按钮从外往里排：「定位」在最右，「搜索」在它左边。
    int right = width - 4;
    if (view->locate_button) {
      const int button_width = 58;
      const int button_x = std::max(4, right - button_width);
      MoveWindow(view->locate_button, button_x, 3,
                 std::max(0, right - button_x), 24, TRUE);
      right = button_x - 4;
    }
    if (view->search_button) {
      const int button_width = 58;
      const int button_x = std::max(4, right - button_width);
      MoveWindow(view->search_button, button_x, 3,
                 std::max(0, right - button_x), 24, TRUE);
      right = button_x - 4;
    }
    edit_width = std::max(0, right - 4 - edit_x);
    MoveWindow(view->search, edit_x, 3, edit_width, 24, TRUE);
    top = 30;
  } else if (view->locate_button) {
    const int button_width = 58;
    MoveWindow(view->locate_button, std::max(4, width - 4 - button_width), 3,
               button_width, 24, TRUE);
    top = 30;
  }
  int status_height = 0;
  if (view->status) {
    status_height = 21;
    MoveWindow(view->status, 6, std::max(0, height - status_height),
               std::max(0, width - 12), status_height, TRUE);
  }
  if (view->toast && IsWindowVisible(view->toast)) {
    const int toast_width = std::max(160, std::min(360, width - 40));
    const int toast_x = std::max(0, (width - toast_width) / 2);
    const int toast_y =
        std::max(0, height - status_height - kToastHeight - 8);
    MoveWindow(view->toast, toast_x, toast_y, toast_width, kToastHeight, TRUE);
  }
  MoveWindow(view->list, 0, top, width,
             std::max(0, height - top - status_height), TRUE);
  LayoutColumns(view, width);
}

// 视图内浮动提示：动作完成后在底部中间显示 1.8 秒。
void ShowToast(ViewState* view, const std::wstring& text) {
  if (!view || !view->toast || text.empty()) return;
  SetWindowTextW(view->toast, text.c_str());
  RECT client = {};
  GetClientRect(view->hwnd, &client);
  const int width = std::max(0, static_cast<int>(client.right));
  const int height = std::max(0, static_cast<int>(client.bottom));
  const int status_height = view->status ? 21 : 0;
  const int toast_width = std::max(160, std::min(360, width - 40));
  const int toast_x = std::max(0, (width - toast_width) / 2);
  const int toast_y = std::max(0, height - status_height - kToastHeight - 8);
  MoveWindow(view->toast, toast_x, toast_y, toast_width, kToastHeight, TRUE);
  ShowWindow(view->toast, SW_SHOWNOACTIVATE);
  SetTimer(view->hwnd, kToastTimerId, 1800, nullptr);
}

// Runs on the worker thread: decode + high-quality downscale once, so the UI
// thread never touches a multi-hundred-KB JPEG/PNG.
bool DecodeCoverThumb(const std::string& data,
                      std::vector<unsigned char>* bgra) {
  if (data.empty() || !bgra || !g_gdiplus_token) return false;
  IStream* stream =
      SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()),
                        static_cast<UINT>(data.size()));
  if (!stream) return false;
  bool ok = false;
  {
    Gdiplus::Bitmap source(stream);
    if (source.GetLastStatus() == Gdiplus::Ok) {
      Gdiplus::Bitmap thumb(kCoverSize, kCoverSize,
                            PixelFormat32bppARGB);
      Gdiplus::Graphics graphics(&thumb);
      graphics.Clear(Gdiplus::Color(255, 255, 255));
      graphics.SetInterpolationMode(
          Gdiplus::InterpolationModeHighQualityBicubic);
      graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
      graphics.DrawImage(&source, 0, 0, kCoverSize, kCoverSize);
      Gdiplus::Rect rect(0, 0, kCoverSize, kCoverSize);
      Gdiplus::BitmapData locked = {};
      if (thumb.LockBits(&rect, Gdiplus::ImageLockModeRead,
                         PixelFormat32bppARGB, &locked) == Gdiplus::Ok) {
        const size_t row_bytes = static_cast<size_t>(kCoverSize) * 4;
        bgra->resize(row_bytes * kCoverSize);
        for (int y = 0; y < kCoverSize; ++y) {
          std::memcpy(bgra->data() + row_bytes * y,
                      static_cast<const unsigned char*>(locked.Scan0) +
                          static_cast<ptrdiff_t>(locked.Stride) * y,
                      row_bytes);
        }
        thumb.UnlockBits(&locked);
        ok = true;
      }
    }
  }
  stream->Release();
  return ok;
}

// Runs on the UI thread: one DIB copy plus ImageList_Add.
int AddCoverThumb(ViewState* view, int width, int height,
                  const std::vector<unsigned char>& bgra) {
  if (!view || !view->covers || width <= 0 || height <= 0 ||
      bgra.size() < static_cast<size_t>(width) * height * 4) {
    return -1;
  }
  BITMAPINFO info = {};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = width;
  info.bmiHeader.biHeight = -height;  // top-down
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bitmap =
      CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bitmap || !bits) {
    if (bitmap) DeleteObject(bitmap);
    return -1;
  }
  std::memcpy(bits, bgra.data(),
              static_cast<size_t>(width) * height * 4);
  int index = ImageList_Add(view->covers, bitmap, nullptr);
  DeleteObject(bitmap);
  return index;
}

void RequestCoversRange(ViewState* view, size_t first, size_t last) {
  if (!view) return;
  first = std::min(first, VisibleCount(view));
  last = std::min(last, VisibleCount(view));
  const bool entity_mode = view->online_search &&
                           view->search_kind != SearchKind::Song &&
                           !view->detail_open;
  for (size_t row = first; row < last; ++row) {
    const size_t index = TrackIndexAtRow(view, static_cast<int>(row));
    long long cover_key = 0;
    std::wstring cover_url;
    if (entity_mode) {
      if (index >= view->entities.size()) continue;
      const SearchEntity& entity = view->entities[index];
      cover_key = EntityCoverKey(view->search_kind, entity.id);
      cover_url = entity.cover_url;
    } else {
      if (index >= view->tracks.size()) continue;
      const TrackEntry& track = view->tracks[index];
      cover_key = track.id;
      cover_url = track.cover_url;
    }
    if (cover_key <= 0) continue;
    if (view->cover_indices.find(cover_key) != view->cover_indices.end()) {
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(g_thumb_mutex);
      auto cached = g_thumb_cache.find(cover_key);
      if (cached != g_thumb_cache.end()) {
        std::vector<uint8_t> thumb = cached->second;
        int index = AddCoverThumb(view, kCoverSize, kCoverSize, thumb);
        if (index >= 0) {
          view->cover_indices[cover_key] = index;
          ListView_RedrawItems(view->list, static_cast<int>(row),
                               static_cast<int>(row));
          continue;
        }
      }
    }
    // 在线条目可以只凭 song id 让服务端解析封面：
    // /api/cover?id=<id>&url= 时由 SongDetail 补齐 cover_url。
    // 本地文件 id=0 已在上面被 cover_key<=0 过滤。
    if (!view->cover_requested.insert(cover_key).second) continue;
    EnqueueJob(L"cover|" + std::to_wstring(view->item) + L"|" +
               std::to_wstring(cover_key) + L"|" + cover_url);
  }
}

void RequestCovers(ViewState* view) {
  if (!view) return;
  RequestCoversRange(
      view, 0, std::min(kMaxCoversPerView, VisibleCount(view)));
}

double MsSince(const std::chrono::steady_clock::time_point& start) {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - start)
      .count();
}

void OpenEntityDetail(ViewState* view, int row);
void CloseEntityDetail(ViewState* view);

// 「添加到歌单」子菜单：只列自己创建的歌单，命令 ID 由索引映射。
std::vector<long long> g_add_menu_ids;

HMENU BuildAddToPlaylistMenu() {
  HMENU sub = CreatePopupMenu();
  if (!sub) return nullptr;
  g_add_menu_ids.clear();
  for (long long id : g_playlist_order) {
    auto found = g_playlist_nodes.find(id);
    if (found == g_playlist_nodes.end() || found->second.subscribed) continue;
    if (g_add_menu_ids.size() >= 200) break;
    const UINT cmd =
        kMenuAddBase + static_cast<UINT>(g_add_menu_ids.size());
    AppendMenuW(sub, MF_STRING, cmd, found->second.name.c_str());
    g_add_menu_ids.push_back(id);
  }
  if (g_add_menu_ids.empty()) {
    AppendMenuW(sub, MF_STRING | MF_GRAYED, 0, L"（暂无我创建的歌单）");
  }
  return sub;
}

LRESULT CALLBACK ListViewHookImpl(HWND hwnd, UINT message, WPARAM wparam,
                                  LPARAM lparam) {
  auto* view =
      reinterpret_cast<ViewState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!view || !view->list_proc) {
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }
  if (message == WM_KEYDOWN && view->online_search) {
    int selected = ListView_GetNextItem(hwnd, -1, LVNI_SELECTED);
    if (selected < 0) selected = ListView_GetNextItem(hwnd, -1, LVNI_FOCUSED);
    if (selected < 0) selected = 0;
    if (wparam == VK_RETURN && view->search_kind != SearchKind::Song &&
        !view->detail_open) {
      OpenEntityDetail(view, selected);
      return 0;
    }
    if (wparam == VK_ESCAPE && view->detail_open) {
      CloseEntityDetail(view);
      return 0;
    }
  }
  if (message == WM_CONTEXTMENU &&
      reinterpret_cast<HWND>(wparam) == hwnd) {
    const bool entity_mode =
        view->online_search && view->search_kind != SearchKind::Song &&
        !view->detail_open;
    if (!entity_mode) {
      POINT pt = {};
      int row = -1;
      if (lparam != static_cast<LPARAM>(-1)) {
        pt.x = static_cast<short>(LOWORD(lparam));
        pt.y = static_cast<short>(HIWORD(lparam));
        POINT client = pt;
        ScreenToClient(hwnd, &client);
        LVHITTESTINFO hit = {};
        hit.pt = client;
        row = ListView_HitTest(hwnd, &hit);
      } else {
        row = ListView_GetNextItem(hwnd, -1, LVNI_SELECTED);
        if (row < 0) row = ListView_GetNextItem(hwnd, -1, LVNI_FOCUSED);
        if (row >= 0) {
          RECT item_rect = {};
          ListView_GetItemRect(hwnd, row, &item_rect, LVIR_BOUNDS);
          pt.x = item_rect.left;
          pt.y = item_rect.bottom;
          ClientToScreen(hwnd, &pt);
        }
      }
      if (row >= 0 &&
          static_cast<size_t>(row) < view->visible_indices.size()) {
        const size_t index = TrackIndexAtRow(view, row);
        if (index < view->tracks.size()) {
          const TrackEntry& track = view->tracks[index];
          if (track.id > 0) {
            if (!(ListView_GetItemState(hwnd, row, LVIS_SELECTED) &
                  LVIS_SELECTED)) {
              ListView_SetItemState(hwnd, -1, 0,
                                    LVIS_SELECTED | LVIS_FOCUSED);
              ListView_SetItemState(hwnd, row,
                                    LVIS_SELECTED | LVIS_FOCUSED,
                                    LVIS_SELECTED | LVIS_FOCUSED);
            }
            const bool liked =
                g_liked_ids.find(track.id) != g_liked_ids.end();
            HMENU menu = CreatePopupMenu();
            if (menu) {
              AppendMenuW(menu, MF_STRING, kMenuLike,
                          liked ? L"取消收藏"
                                : L"收藏到「我喜欢的音乐」");
              AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
              if (HMENU add_menu = BuildAddToPlaylistMenu()) {
                AppendMenuW(menu, MF_POPUP,
                            reinterpret_cast<UINT_PTR>(add_menu),
                            L"添加到歌单");
              }
              if (HMENU submenu = CreatePopupMenu()) {
                AppendMenuW(submenu, MF_STRING, 110, L"默认音质");
                for (int i = 1; i <= 5; ++i)
                  AppendMenuW(submenu, MF_STRING, 110 + i, downloads::labels[i]);
                AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(submenu), L"下载所选歌曲");
              }
              AppendMenuW(menu, MF_STRING, 116, L"下载当前列表（默认音质）");
              AppendMenuW(menu, MF_STRING, 117, L"打开下载目录");
              HWND root = GetAncestor(hwnd, GA_ROOT);
              if (root) SetForegroundWindow(root);
              const int cmd = TrackPopupMenu(
                  menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd,
                  nullptr);
              DestroyMenu(menu);
              if (root) PostMessageW(root, WM_NULL, 0, 0);
              if (cmd == 117) {
                downloads::Folder();
              } else if (cmd >= 110 && cmd <= 116) {
                std::vector<downloads::Track> batch;
                for (int r = 0; r < static_cast<int>(view->visible_indices.size()); ++r) {
                  if (cmd != 116 && !(ListView_GetItemState(hwnd, r, LVIS_SELECTED) & LVIS_SELECTED)) continue;
                  auto idx = TrackIndexAtRow(view, r);
                  if (idx >= view->tracks.size()) continue;
                  const auto& t = view->tracks[idx];
                  if (t.id > 0) batch.push_back({t.id,t.name,t.artist,t.album,t.cover_url});
                }
                if (batch.size() > 1 && MessageBoxW(hwnd,
                    (L"将 " + std::to_wstring(batch.size()) + L" 首歌曲加入下载队列？").c_str(),
                    L"批量下载", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 0;
                int count = downloads::Add(batch, cmd == 116 ? 0 : cmd - 110);
                ShowToast(view, count < 0 ? L"请检查下载设置" : !count ? L"没有新任务，请查看下载管理" :
                    L"已加入 " + std::to_wstring(count) + L" 首" +
                    (login_ui::status.blocked ? L"，等待登录" : L""));
              } else if (login_ui::status.blocked &&
                  (cmd == kMenuLike || cmd >= static_cast<int>(kMenuAddBase))) {
                ShowToast(view, login_ui::status.title);
              } else if (cmd == kMenuLike) {
                EnqueueJob(L"like|" + std::to_wstring(view->item) + L"|" +
                           std::to_wstring(track.id) + L"|" +
                           (liked ? L"0" : L"1"));
                Log("[ml] like request item=%llu id=%lld liked=%d",
                    static_cast<unsigned long long>(view->item), track.id,
                    liked ? 0 : 1);
              } else if (cmd >= static_cast<int>(kMenuAddBase)) {
                const size_t index =
                    static_cast<size_t>(cmd - static_cast<int>(kMenuAddBase));
                if (index < g_add_menu_ids.size()) {
                  EnqueueJob(L"pladd|" +
                             std::to_wstring(g_add_menu_ids[index]) + L"|" +
                             std::to_wstring(track.id) + L"|" +
                             std::to_wstring(view->item));
                  Log("[ml] playlist add request pid=%lld sid=%lld",
                      g_add_menu_ids[index], track.id);
                }
              }
            }
          }
        }
      }
    }
    return 0;
  }
  if (message == WM_PAINT || message == WM_ERASEBKGND) {
    const auto start = std::chrono::steady_clock::now();
    LRESULT result =
        CallWindowProcW(view->list_proc, hwnd, message, wparam, lparam);
    const double elapsed = MsSince(start);
    if (elapsed >= 25.0) {
      Log("[ml] list paint msg=0x%04X ms=%.1f", message, elapsed);
    }
    return result;
  }
  if (message == WM_GETOBJECT) {
    const LONG_PTR object_id = static_cast<LONG_PTR>(lparam);
    const bool client_object =
        (object_id == OBJID_CLIENT || object_id == UiaRootObjectIdValue);
    // 这里的窗口是 LVS_OWNERDATA 列表，comctl32 的 MSAA 代理每次被 UIA 客户端
    // 查询都会同步重建整屏行/列对象，UI 线程单次约 190 ms。经典 2.x 皮肤下
    // 这个开销会被放大成整窗重绘。WS_EX_COMPOSITED 曾用来把它挡在离屏表面，
    // 但在本宿主里会让列表完全不绘制（透明到桌面），因此改为直接不暴露
    // MSAA 对象：客户端拿到 0 就停止枚举，列表保持原生绘制路径。
    if (client_object && g_uia_opt_out) {
      if (!view->uia_suppressed_logged) {
        view->uia_suppressed_logged = true;
        Log("[ml] uia object suppressed item=%llu",
            static_cast<unsigned long long>(view->item));
      }
      return 0;
    }
  }
  return CallWindowProcW(view->list_proc, hwnd, message, wparam, lparam);
}

LRESULT CALLBACK ListViewHook(HWND hwnd, UINT message, WPARAM wparam,
                              LPARAM lparam) {
  try {
    return ListViewHookImpl(hwnd, message, wparam, lparam);
  } catch (const std::exception& e) {
    LogError("[fault] list wndproc msg=0x%04X: %s", message, e.what());
  } catch (...) {
    LogError("[fault] list wndproc msg=0x%04X: unknown", message);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void RequestVisibleCovers(ViewState* view) {
  if (!view || !view->list || view->visible_indices.empty()) return;
  int top = std::max(0, ListView_GetTopIndex(view->list));
  int visible = ListView_GetCountPerPage(view->list);
  if (visible <= 0) visible = 12;
  size_t first = top > 2 ? static_cast<size_t>(top - 2) : 0;
  size_t last = static_cast<size_t>(top + visible + 6);
  RequestCoversRange(view, first, last);
}

bool StreamSongId(const wchar_t* filename, long long* song_id) {
  if (!filename || !song_id) return false;
  const wchar_t* path = wcsstr(filename, L"/s/");
  if (!path) path = wcsstr(filename, L"/play/");
  if (!path) return false;
  const wchar_t* number = path + (path[1] == L's' ? 3 : 6);
  wchar_t* end = nullptr;
  long long id = wcstoll(number, &end, 10);
  if (end == number || id <= 0) return false;
  if (*end != L'\0' && *end != L'.' && *end != L'?' && *end != L'&') {
    return false;
  }
  *song_id = id;
  return true;
}

void QueuePrefetchCover(long long song_id, const std::wstring& cover_url,
                        bool front) {
  if (song_id <= 0) return;
  {
    std::lock_guard<std::mutex> lock(g_jobs_mutex);
    if (g_cover_jobs.size() >= kMaxCoverJobs) return;
    if (g_prefetched_covers.size() > 2048) g_prefetched_covers.clear();
    if (!g_prefetched_covers.insert(song_id).second) return;
    std::wstring job =
        L"cover|0|" + std::to_wstring(song_id) + L"|" + cover_url;
    if (front) {
      g_cover_jobs.push_front(std::move(job));
    } else {
      g_cover_jobs.push_back(std::move(job));
    }
  }
  g_jobs_cv.notify_one();
}

void PrefetchCurrentCover() {
  if (!g_plugin.hwndWinampParent) return;
  auto* filename = reinterpret_cast<const wchar_t*>(
      SendMessageW(g_plugin.hwndWinampParent, WM_WA_IPC, 0,
                   IPC_GET_PLAYING_FILENAME));
  long long song_id = 0;
  if (StreamSongId(filename, &song_id)) {
    QueuePrefetchCover(song_id, L"", false);
  }
}

// 切歌埋点：位置或文件变化就记一行，便于事后判断是谁切的。
int g_last_track_pos = -1;
std::wstring g_last_track_file;

void LogTrackChange() {
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  const int pos = NpIpcInt(winamp, IPC_GETLISTPOS);
  const int length = NpIpcInt(winamp, IPC_GETLISTLENGTH);
  if (pos < 0) return;
  DWORD_PTR file_ptr = 0;
  if (!SendMessageTimeoutW(winamp, WM_WA_IPC, static_cast<WPARAM>(pos),
                           IPC_GETPLAYLISTFILEW, SMTO_ABORTIFHUNG, 250,
                           &file_ptr) ||
      !file_ptr) {
    return;
  }
  const wchar_t* raw = reinterpret_cast<const wchar_t*>(file_ptr);
  const std::wstring file = raw ? raw : L"";
  if (pos == g_last_track_pos && file == g_last_track_file) return;
  Log("[track] pos=%d->%d len=%d fm=%d playing=%d file=%s", g_last_track_pos,
      pos, length, (g_fm_state.active && g_fm_state.cached_fm) ? 1 : 0,
      NpIpcInt(winamp, IPC_ISPLAYING), WideToUtf8(file).c_str());
  g_last_track_pos = pos;
  g_last_track_file = file;
}

// ---- 整曲预取：提前把下一首下到本地缓存 ----
std::mutex g_pf_mutex;
std::condition_variable g_pf_cv;
std::deque<long long> g_pf_queue;
std::atomic<bool> g_pf_stop{false};
std::thread g_pf_thread;
long long g_pf_last_id = 0;
ULONGLONG g_pf_last_at = 0;

void PrefetchMain() {
  for (;;) {
    long long id = 0;
    {
      std::unique_lock<std::mutex> lock(g_pf_mutex);
      g_pf_cv.wait(lock, [] {
        return g_pf_stop.load() || !g_pf_queue.empty();
      });
      if (g_pf_stop.load() && g_pf_queue.empty()) return;
      id = g_pf_queue.front();
      g_pf_queue.pop_front();
    }
    std::string body;
    std::string error;
    const std::wstring path = L"/prefetch?id=" + std::to_wstring(id) +
                              L"&level=" +
                              Utf8ToWide(config::Current()->quality);
    if (HttpGet(path, &body, &error)) {
      Log("[prefetch] ok id=%lld %s", id, body.substr(0, 140).c_str());
    } else {
      LogWarn("[prefetch] failed id=%lld: %s", id, error.c_str());
    }
  }
}

void EnqueuePrefetch(long long id) {
  if (id <= 0) return;
  {
    std::lock_guard<std::mutex> lock(g_pf_mutex);
    if (g_pf_queue.size() >= 2) return;
    g_pf_queue.push_back(id);
  }
  g_pf_cv.notify_one();
}

int NpIpcIntArg(HWND winamp, WPARAM arg, LPARAM command) {
  DWORD_PTR result = 0;
  if (!winamp ||
      !SendMessageTimeoutW(winamp, WM_WA_IPC, arg, command, SMTO_ABORTIFHUNG,
                           250, &result)) {
    return -1;
  }
  return static_cast<int>(result);
}

// 当前曲目剩余时间低于阈值时，把下一首（若是在线音频流）排进预取队列。
void MaybePrefetchNextTrack() {
  const auto settings = config::Current();
  if (!settings->prefetch) return;
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  if (NpIpcInt(winamp, IPC_ISPLAYING) != 1) return;
  const int pos = NpIpcInt(winamp, IPC_GETLISTPOS);
  const int length = NpIpcInt(winamp, IPC_GETLISTLENGTH);
  if (pos < 0 || length <= 0 || pos + 1 >= length) return;
  const int position_ms = NpIpcIntArg(winamp, 0, IPC_GETOUTPUTTIME);
  const int total_seconds = NpIpcIntArg(winamp, 1, IPC_GETOUTPUTTIME);
  if (position_ms < 0 || total_seconds <= 0) return;
  const int remaining = total_seconds - position_ms / 1000;
  if (remaining > settings->prefetch_lead_seconds) return;

  DWORD_PTR file_ptr = 0;
  if (!SendMessageTimeoutW(winamp, WM_WA_IPC, static_cast<WPARAM>(pos + 1),
                           IPC_GETPLAYLISTFILEW, SMTO_ABORTIFHUNG, 250,
                           &file_ptr) ||
      !file_ptr) {
    return;
  }
  long long id = 0;
  if (!StreamSongId(reinterpret_cast<const wchar_t*>(file_ptr), &id)) return;
  const ULONGLONG now = GetTickCount64();
  if (id == g_pf_last_id && now - g_pf_last_at < 10ull * 60ull * 1000ull) {
    return;
  }
  g_pf_last_id = id;
  g_pf_last_at = now;
  Log("[prefetch] request id=%lld remaining=%d", id, remaining);
  EnqueuePrefetch(id);
}

// 定位到当前播放曲目。通用实现：任一曲目视图都能用，入口按需打开。
enum class RevealState { Ok, NotNetease, NotInList, Filtered };

RevealState RevealCurrentTrack(ViewState* view) {
  if (!view || !view->list) return RevealState::NotNetease;
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return RevealState::NotNetease;
  const int pos = NpIpcInt(winamp, IPC_GETLISTPOS);
  if (pos < 0) return RevealState::NotNetease;
  DWORD_PTR file_ptr = 0;
  if (!SendMessageTimeoutW(winamp, WM_WA_IPC, static_cast<WPARAM>(pos),
                           IPC_GETPLAYLISTFILEW, SMTO_ABORTIFHUNG, 250,
                           &file_ptr) ||
      !file_ptr) {
    return RevealState::NotNetease;
  }
  long long id = 0;
  if (!StreamSongId(reinterpret_cast<const wchar_t*>(file_ptr), &id)) {
    return RevealState::NotNetease;
  }
  auto row = view->row_by_id.find(id);
  if (row == view->row_by_id.end()) {
    // 不在可见行里：区分「列表里没有」和「被搜索过滤掉了」。
    for (const TrackEntry& track : view->tracks) {
      if (track.id == id) return RevealState::Filtered;
    }
    return RevealState::NotInList;
  }
  ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
  ListView_SetItemState(view->list, row->second, LVIS_SELECTED | LVIS_FOCUSED,
                        LVIS_SELECTED | LVIS_FOCUSED);
  ListView_EnsureVisible(view->list, row->second, FALSE);
  // 让目标行停在列表垂直中间：取它的实际矩形，算出与中线的差值再滚动。
  // 列表控件没有“设置首行”的消息，只能靠 LVM_SCROLL 调整。
  RECT item = {};
  RECT client = {};
  if (ListView_GetItemRect(view->list, row->second, &item, LVIR_BOUNDS) &&
      GetClientRect(view->list, &client)) {
    // 行区域从表头下方开始，居中要按这块区域算，否则会偏一行。
    int header_height = 0;
    HWND header = reinterpret_cast<HWND>(
        SendMessageW(view->list, 0x1000 + 31, 0, 0));  // LVM_GETHEADER
    if (header) {
      RECT header_rect = {};
      if (GetWindowRect(header, &header_rect)) {
        header_height = header_rect.bottom - header_rect.top;
      }
    }
    const int item_height = item.bottom - item.top;
    const int row_area_height =
        std::max(0, static_cast<int>(client.bottom) - header_height);
    const int target_top =
        header_height + std::max(0, (row_area_height - item_height) / 2);
    const int dy = item.top - target_top;
    if (dy != 0) {
      SendMessageW(view->list, kLvmScroll, 0, static_cast<LPARAM>(dy));
    }
  }
  SetFocus(view->list);
  Log("[ml] locate id=%lld row=%d", id, row->second);
  return RevealState::Ok;
}

bool RevealNowPlayingRow(ViewState* view) {
  if (!view || !view->list) return false;
  int row = view->now_playing_pos;
  if (row < 0) {
    HWND winamp = g_plugin.hwndWinampParent;
    if (!winamp) return false;
    row = NpIpcInt(winamp, IPC_GETLISTPOS);
  }
  if (row < 0 || row >= static_cast<int>(view->visible_indices.size())) {
    return false;
  }
  ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
  ListView_SetItemState(view->list, row, LVIS_SELECTED | LVIS_FOCUSED,
                        LVIS_SELECTED | LVIS_FOCUSED);
  ListView_EnsureVisible(view->list, row, FALSE);

  RECT item = {};
  RECT client = {};
  if (ListView_GetItemRect(view->list, row, &item, LVIR_BOUNDS) &&
      GetClientRect(view->list, &client)) {
    int header_height = 0;
    HWND header = reinterpret_cast<HWND>(
        SendMessageW(view->list, 0x1000 + 31, 0, 0));  // LVM_GETHEADER
    if (header) {
      RECT header_rect = {};
      if (GetWindowRect(header, &header_rect)) {
        header_height = header_rect.bottom - header_rect.top;
      }
    }
    const int item_height = item.bottom - item.top;
    const int row_area_height =
        std::max(0, static_cast<int>(client.bottom) - header_height);
    const int target_top =
        header_height + std::max(0, (row_area_height - item_height) / 2);
    const int dy = item.top - target_top;
    if (dy != 0) {
      SendMessageW(view->list, kLvmScroll, 0, static_cast<LPARAM>(dy));
    }
  }
  SetFocus(view->list);
  return true;
}

void UpdateOnlineSearchStatus(ViewState* view) {
  if (!view || !view->status || !view->online_search || view->detail_open) {
    return;
  }
  const bool album = view->search_kind == SearchKind::Album;
  const bool playlist = view->search_kind == SearchKind::Playlist;
  const wchar_t* unit = playlist ? L"个歌单" : (album ? L"张专辑" : L"首");
  const wchar_t* suffix = playlist ? L"个" : (album ? L"张" : L"首");
  const size_t count =
      album || playlist ? view->entities.size() : view->tracks.size();

  std::wstring text;
  if (view->search_loading) {
    text = L"正在搜索…";
  } else if (!view->search_error.empty()) {
    text = L"搜索失败：" + view->search_error;
  } else if (view->online_query.empty()) {
    text = album ? L"输入关键词后按回车，搜索专辑"
                 : (playlist ? L"输入关键词后按回车，搜索歌单"
                             : L"输入关键词后按回车");
  } else if (count == 0 && !view->search_loading_more) {
    text = L"无结果";
  } else if (!view->search_more_error.empty()) {
    wchar_t buffer[240];
    swprintf_s(buffer, L"已加载 %llu %s / 共 %d %s；加载更多失败，"
                       L"稍后自动重试",
               static_cast<unsigned long long>(count), unit,
               view->search_total, suffix);
    text = buffer;
  } else if (view->search_total > 0) {
    wchar_t buffer[200];
    swprintf_s(buffer, L"已加载 %llu %s / 共 %d %s",
               static_cast<unsigned long long>(count), unit,
               view->search_total, suffix);
    text = buffer;
    if (view->search_loading_more) {
      text += L"（正在加载更多…）";
    } else if (view->search_has_more) {
      text += L"（滚动加载更多）";
    }
  } else {
    wchar_t buffer[180];
    swprintf_s(buffer, L"已加载 %llu %s",
               static_cast<unsigned long long>(count), unit);
    text = buffer;
    if (view->search_loading_more) {
      text += L"（正在加载更多…）";
    } else if (view->search_has_more) {
      text += L"（还有更多）";
    }
  }
  SetWindowTextW(view->status, text.c_str());
}

void FillEntityView(ViewState* view) {
  const auto fill_start = std::chrono::steady_clock::now();
  view->row_by_id.clear();
  view->row_index.clear();
  view->row_duration.clear();
  view->visible_indices.clear();
  view->visible_indices.reserve(view->entities.size());
  for (size_t i = 0; i < view->entities.size(); ++i) {
    view->visible_indices.push_back(i);
    // CoverReady 用封面缓存键回查行号：专辑/歌单的键是合成键，不是实体 id。
    view->row_by_id[EntityCoverKey(view->search_kind, view->entities[i].id)] =
        static_cast<int>(i);
  }
  UpdateOnlineSearchStatus(view);
  ListView_SetItemCountEx(view->list,
                          static_cast<int>(view->visible_indices.size()),
                          LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
  InvalidateRect(view->list, nullptr, FALSE);
  Log("[ml] fill entities item=%llu kind=%s rows=%zu total=%d ms=%.1f",
      static_cast<unsigned long long>(view->item),
      WideToUtf8(SearchKindName(view->search_kind)).c_str(),
      view->entities.size(), view->search_total, MsSince(fill_start));
}

void FillView(ViewState* view) {
#ifdef NECLOUD_FAULT_INJECT
  static std::atomic<bool> injected{false};
  if (!injected.exchange(true)) {
    throw std::runtime_error("injected FillView fault");
  }
#endif
  if (!view || !view->list) return;
  if (view->online_search && view->search_kind != SearchKind::Song &&
      !view->detail_open) {
    FillEntityView(view);
    return;
  }
  const auto fill_start = std::chrono::steady_clock::now();
  view->row_by_id.clear();
  view->row_index.clear();
  view->row_duration.clear();
  view->visible_indices.clear();
  view->row_index.reserve(view->tracks.size());
  view->row_duration.reserve(view->tracks.size());
  view->visible_indices.reserve(view->tracks.size());
  for (size_t i = 0; i < view->tracks.size(); ++i) {
    const TrackEntry& track = view->tracks[i];
    view->row_index.push_back(std::to_wstring(i + 1));
    view->row_duration.push_back(FormatDuration(track.duration));
    if (view->online_search || MatchFilter(track, view->filter)) {
      view->visible_indices.push_back(i);
    }
  }
  for (size_t row = 0; row < view->visible_indices.size(); ++row) {
    const TrackEntry& track = view->tracks[view->visible_indices[row]];
    view->row_by_id[track.id] = static_cast<int>(row);
  }
  if (view->status) {
    if (view->detail_open) {
      wchar_t buffer[200];
      swprintf_s(buffer, L"%s · %llu 首", view->detail_title.c_str(),
                 static_cast<unsigned long long>(view->tracks.size()));
      SetWindowTextW(view->status, buffer);
    } else if (view->online_search) {
      UpdateOnlineSearchStatus(view);
    } else {
      wchar_t text[160];
      if (view->item == kFmId) {
        swprintf_s(text, L"私人 FM · 共 %llu 首（播放到尾部自动续接）",
                   static_cast<unsigned long long>(view->tracks.size()));
      } else if (IsNowPlayingId(view->item)) {
        const int pos = view->now_playing_pos;
        if (pos >= 0) {
          swprintf_s(text, L"正在播放 · 第 %d 首 / 共 %llu 首", pos + 1,
                     static_cast<unsigned long long>(view->tracks.size()));
        } else {
          swprintf_s(text, L"正在播放 · 共 %llu 首",
                     static_cast<unsigned long long>(view->tracks.size()));
        }
      } else if (view->filter.empty()) {
        swprintf_s(text, L"共 %llu 首",
                   static_cast<unsigned long long>(view->tracks.size()));
      } else {
        swprintf_s(
            text, L"找到 %llu 首 / 共 %llu 首",
            static_cast<unsigned long long>(view->visible_indices.size()),
            static_cast<unsigned long long>(view->tracks.size()));
      }
      SetWindowTextW(view->status, text);
    }
  }
  ListView_SetItemCountEx(view->list,
                          static_cast<int>(view->visible_indices.size()),
                          LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
  InvalidateRect(view->list, nullptr, FALSE);
  Log("[ml] fill view item=%llu rows=%zu total=%zu ms=%.1f",
      static_cast<unsigned long long>(view->item),
      view->visible_indices.size(), view->tracks.size(),
      MsSince(fill_start));
}

TrackEntry TrackFromStream(const StreamEntry& stream) {
  TrackEntry track;
  StreamSongId(stream.url.c_str(), &track.id);
  track.name = stream.title;
  track.artist = stream.artist;
  track.album = stream.album;
  track.cover_url = stream.cover_url;
  track.duration = stream.duration;
  return track;
}

void SyncFmView(bool reset_view) {
  auto found = g_views.find(kFmId);
  if (found == g_views.end() || !found->second || !found->second->list) return;
  ViewState* view = found->second;
  view->tracks = g_fm_queue;
  view->loaded = true;
  view->loading = false;
  view->loaded_at = std::chrono::steady_clock::now();
  // 续接只追加行，保留已有缩略图，避免每批都重新拉取封面造成闪烁。
  std::set<long long> keep;
  for (const TrackEntry& track : g_fm_queue) {
    if (track.id > 0) keep.insert(track.id);
  }
  for (auto it = view->cover_indices.begin(); it != view->cover_indices.end();) {
    if (keep.find(it->first) == keep.end()) {
      it = view->cover_indices.erase(it);
    } else {
      ++it;
    }
  }
  FillView(view);
  if (reset_view) {
    ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (!view->visible_indices.empty()) {
      ListView_EnsureVisible(view->list, 0, FALSE);
    }
    ListView_SetItemState(view->list, -1, 0, 0);
  }
  RequestVisibleCovers(view);
}

void ApplyFilter(ViewState* view) {
  if (!view || !view->search) return;
  const int length = GetWindowTextLengthW(view->search);
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  if (length > 0) {
    GetWindowTextW(view->search, buffer.data(), length + 1);
  }
  std::wstring query(buffer.data(), static_cast<size_t>(length));
  if (query == view->filter) return;

  long long selected_track_id = 0;
  const int selected = ListView_GetNextItem(view->list, -1, LVNI_SELECTED);
  if (selected >= 0 &&
      static_cast<size_t>(selected) < view->visible_indices.size()) {
    const size_t track_index =
        TrackIndexAtRow(view, selected);
    if (track_index < view->tracks.size()) {
      selected_track_id = view->tracks[track_index].id;
    }
  }

  view->filter = std::move(query);
  FillView(view);
  ListView_SetItemState(view->list, -1, 0,
                        LVIS_SELECTED | LVIS_FOCUSED);

  bool restored = false;
  if (selected_track_id > 0) {
    auto found = view->row_by_id.find(selected_track_id);
    if (found != view->row_by_id.end()) {
      const int row = found->second;
      ListView_SetItemState(view->list, row,
                            LVIS_SELECTED | LVIS_FOCUSED,
                            LVIS_SELECTED | LVIS_FOCUSED);
      ListView_EnsureVisible(view->list, row, FALSE);
      restored = true;
    }
  }
  if (!restored && !view->visible_indices.empty()) {
    ListView_EnsureVisible(view->list, 0, FALSE);
  }
  Log("[ml] filter item=%llu query=%s matched=%zu total=%zu",
      static_cast<unsigned long long>(view->item),
      WideToUtf8(view->filter).c_str(), view->visible_indices.size(),
      view->tracks.size());
}

void PlayTrackAt(ViewState* view, int index) {
  if (!view || index < 0 ||
      index >= static_cast<int>(view->visible_indices.size()) ||
      !g_plugin.hwndLibraryParent) {
    return;
  }
  const size_t track_index = TrackIndexAtRow(view, index);
  if (track_index >= view->tracks.size()) return;
  const TrackEntry& selected_track = view->tracks[track_index];
  QueuePrefetchCover(selected_track.id, selected_track.cover_url, true);
  // 「正在播放」是原生播放列表的镜像：定位到对应行并播放，不重建队列。
  if (IsNowPlayingId(view->item)) {
    PostMessageW(g_plugin.hwndWinampParent, WM_WA_IPC,
                 static_cast<WPARAM>(track_index), IPC_SETPLAYLISTPOS);
    PostMessageW(g_plugin.hwndWinampParent, WM_COMMAND,
                 MAKEWPARAM(kWinampPlayCommand, 0), 0);
    Log("[ml] play from now playing pos=%zu", track_index);
    return;
  }
  // FM 视图是原生播放列表的镜像：直接定位，不重建列表，避免打断续接会话。
  if (view->item == kFmId && g_fm_state.active &&
      static_cast<int>(track_index) < g_fm_state.cached_len) {
    PostMessageW(g_plugin.hwndWinampParent, WM_WA_IPC,
                 static_cast<WPARAM>(track_index), IPC_SETPLAYLISTPOS);
    PostMessageW(g_plugin.hwndWinampParent, WM_COMMAND,
                 MAKEWPARAM(kWinampPlayCommand, 0), 0);
    Log("[fm] play from view pos=%zu", track_index);
    return;
  }
  const int port = ServerPort();
  const size_t count = view->visible_indices.size();
  std::vector<itemRecordW> records(count);
  std::vector<std::wstring> urls(count);
  std::vector<std::wstring> titles(count);
  std::vector<std::wstring> artists(count);
  for (size_t i = 0; i < count; ++i) {
    const TrackEntry& track =
        view->tracks[view->visible_indices[i]];
    urls[i] = L"http://127.0.0.1:" + std::to_wstring(port) + L"/s/" +
              std::to_wstring(track.id) + L".mp3";
    auto local = downloads::Local(track.id);
    if (!local.empty()) urls[i] = std::move(local);
    // 空标题会让 Winamp 退回显示 URL；这里必须给一个可读标题。
    titles[i] = track.name.empty()
                    ? L"歌曲 " + std::to_wstring(track.id)
                    : track.name;
    artists[i] = track.artist;
    records[i].filename = urls[i].data();
    records[i].title = titles[i].data();
    records[i].artist = artists[i].data();
    records[i].album = const_cast<wchar_t*>(track.album.c_str());
    // itemRecordW.length 与 M3U EXTINF 一样是秒；乘 1000 会让编辑器显示成毫秒。
    records[i].length = track.duration > 0 ? track.duration : -1;
    records[i].bitrate = 320;
    records[i].type = 0;
  }
  itemRecordListW list = {};
  list.Items = records.data();
  list.Size = static_cast<int>(records.size());
  list.Alloc = static_cast<int>(records.size());
  mlSendToWinampStruct send = {};
  send.type = ML_TYPE_ITEMRECORDLISTW;
  send.data = &list;
  send.enqueue = 2;
  SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
               reinterpret_cast<WPARAM>(&send), ML_IPC_SENDTOWINAMP);
  if (g_plugin.hwndWinampParent) {
    PostMessageW(g_plugin.hwndWinampParent, WM_WA_IPC,
                 static_cast<WPARAM>(index), IPC_SETPLAYLISTPOS);
    PostMessageW(g_plugin.hwndWinampParent, WM_COMMAND,
                 MAKEWPARAM(kWinampPlayCommand, 0), 0);
  }
  Log("[ml] play view item=%llu row=%d track=%zu",
      static_cast<unsigned long long>(view->item), index, track_index);
}

// "4:25" / "1:02:03" -> 秒；无法解析返回 -1。
int ParseLengthText(const wchar_t* text) {
  if (!text || !*text) return -1;
  int parts[3] = {0, 0, 0};
  int count = 0;
  const wchar_t* p = text;
  while (*p && count < 3) {
    wchar_t* end = nullptr;
    long value = wcstol(p, &end, 10);
    if (end == p) return -1;
    parts[count++] = static_cast<int>(value);
    if (*end != L':') break;
    p = end + 1;
  }
  if (count == 2) return parts[0] * 60 + parts[1];
  if (count == 3) return parts[0] * 3600 + parts[1] * 60 + parts[2];
  return -1;
}

// 读取 Winamp 原生播放列表，作为媒体库「正在播放」的数据源。
// 标题/时长走 IPC_PE_GETINDEXTITLEW（进程内），文件名用于识别在线曲目 id。
void BuildNowPlayingTracks(std::vector<TrackEntry>* out) {
  if (!out) return;
  out->clear();
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  const int length = NpIpcInt(winamp, IPC_GETLISTLENGTH);
  if (length <= 0) return;
  HWND pe = reinterpret_cast<HWND>(
      SendMessageW(winamp, WM_WA_IPC, IPC_GETWND_PE, IPC_GETWND));
  out->reserve(static_cast<size_t>(length));
  for (int i = 0; i < length; ++i) {
    TrackEntry track;
    std::wstring title;
    if (pe) {
      PeFileInfo2W info = {};
      info.fileindex = i;
      LRESULT ok = SendMessageW(pe, WM_WA_IPC, kIpcPeGetIndexTitleW,
                                reinterpret_cast<LPARAM>(&info));
      if (ok > 0) {
        title.assign(info.filetitle);
        track.duration = ParseLengthText(info.filelength);
      }
    }
    if (title.empty()) {
      const wchar_t* raw = reinterpret_cast<const wchar_t*>(
          SendMessageW(winamp, WM_WA_IPC, static_cast<WPARAM>(i),
                       IPC_GETPLAYLISTTITLEW));
      if (raw) title.assign(raw);
    }
    if (title.empty()) title = L"（未命名）";
    // Winamp 播放列表标题通常是「歌手 - 歌名」；拆开填到歌手列。
    const size_t split = title.find(L" - ");
    if (split != std::wstring::npos && split > 0 &&
        split + 3 < title.size()) {
      track.artist = title.substr(0, split);
      track.name = title.substr(split + 3);
    } else {
      track.name = title;
    }
    const wchar_t* file = reinterpret_cast<const wchar_t*>(
        SendMessageW(winamp, WM_WA_IPC, static_cast<WPARAM>(i),
                     IPC_GETPLAYLISTFILEW));
    if (file) {
      long long id = 0;
      if (StreamSongId(file, &id)) track.id = id;
    }
    out->push_back(std::move(track));
  }
}

void SyncNowPlayingRow(ViewState* view, int pos, bool scroll) {
  if (!view || !view->list || pos < 0) return;
  if (pos >= static_cast<int>(view->visible_indices.size())) return;
  const int old_row = view->now_playing_row;
  const int selected = ListView_GetNextItem(view->list, -1, LVNI_SELECTED);
  // 用户手动选了别的行时不抢回选区，只更新记录。
  if (selected < 0 || selected == view->now_playing_row) {
    ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(view->list, pos, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
  }
  if (scroll) ListView_EnsureVisible(view->list, pos, FALSE);
  view->now_playing_row = pos;
  if (old_row >= 0 && old_row != pos) {
    ListView_RedrawItems(view->list, old_row, old_row);
  }
  ListView_RedrawItems(view->list, pos, pos);
}

void UpdateNowPlayingStatus(ViewState* view, int pos) {
  if (!view || !view->status) return;
  const int count = static_cast<int>(view->tracks.size());
  wchar_t text[360] = {};
  if (pos >= 0 && pos < count) {
    const TrackEntry& track = view->tracks[static_cast<size_t>(pos)];
    if (track.artist.empty()) {
      swprintf_s(text, L"正在播放：%ls · 第 %d 首 / 共 %d 首",
                 track.name.c_str(), pos + 1, count);
    } else {
      swprintf_s(text, L"正在播放：%ls - %ls · 第 %d 首 / 共 %d 首",
                 track.artist.c_str(), track.name.c_str(), pos + 1, count);
    }
  } else {
    swprintf_s(text, L"正在播放 · 共 %d 首", count);
  }
  SetWindowTextW(view->status, text);
}

void RefreshNowPlayingView(ViewState* view, bool force) {
  if (!view || !view->list) return;
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  const int length = NpIpcInt(winamp, IPC_GETLISTLENGTH);
  const int pos = NpIpcInt(winamp, IPC_GETLISTPOS);
  if (force || static_cast<int>(view->tracks.size()) != std::max(0, length)) {
    BuildNowPlayingTracks(&view->tracks);
    view->loading = false;
    view->loaded = true;
    view->loaded_at = std::chrono::steady_clock::now();
    view->now_playing_pos = pos;
    FillView(view);
    RequestVisibleCovers(view);
    SyncNowPlayingRow(view, pos, true);
    UpdateNowPlayingStatus(view, pos);
    Log("[ml] now playing fill rows=%zu pos=%d",
        view->tracks.size(), pos);
    return;
  }
  if (pos != view->now_playing_pos) {
    view->now_playing_pos = pos;
    SyncNowPlayingRow(view, pos, true);
  }
  UpdateNowPlayingStatus(view, pos);
}

std::wstring ReadSearchText(ViewState* view) {
  if (!view || !view->search) return std::wstring();
  const int length = GetWindowTextLengthW(view->search);
  std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
  if (length > 0) {
    GetWindowTextW(view->search, buffer.data(), length + 1);
  }
  return TrimSearchQuery(
      std::wstring(buffer.data(), static_cast<size_t>(length)));
}

void UpdateKindButtons(ViewState* view) {
  if (!view) return;
  const int ids[3] = {kKindSongId, kKindAlbumId, kKindPlaylistId};
  for (int i = 0; i < 3; ++i) {
    if (!view->kind_buttons[i]) continue;
    SendMessageW(view->kind_buttons[i], BM_SETCHECK,
                 static_cast<WPARAM>(view->search_kind ==
                                             static_cast<SearchKind>(i)
                                         ? BST_CHECKED
                                         : BST_UNCHECKED),
                 0);
  }
}

void StartOnlineSearch(ViewState* view) {
  if (!view || !view->online_search || !view->search) return;
  const std::wstring query = ReadSearchText(view);
  ++view->search_serial;
  view->search_error.clear();
  view->search_loading = false;
  view->search_total = 0;
  view->search_has_more = false;
  view->search_next_offset = 0;
  view->search_loading_more = false;
  view->search_tail_repairing = false;
  view->search_tail_repair_done = false;
  view->search_more_error.clear();
  view->detail_open = false;

  if (query.empty()) {
    view->online_query.clear();
    view->tracks.clear();
    view->entities.clear();
    view->cover_indices.clear();
    view->cover_requested.clear();
    if (view->covers) ImageList_RemoveAll(view->covers);
    FillView(view);
    if (view->status) {
      SetWindowTextW(view->status, L"输入关键词后按回车");
    }
    Log("[ml] online search empty item=%llu",
        static_cast<unsigned long long>(view->item));
    return;
  }
  const std::string utf8 = WideToUtf8(query);
  if (utf8.size() > 512) {
    view->search_error = L"关键词过长（最多 512 字节）";
    if (view->status) {
      SetWindowTextW(view->status, view->search_error.c_str());
    }
    Log("[ml] online search rejected item=%llu bytes=%zu",
        static_cast<unsigned long long>(view->item), utf8.size());
    return;
  }

  view->online_query = query;
  view->search_loading = true;
  if (view->status) SetWindowTextW(view->status, L"正在搜索…");
  ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
  EnqueueJob(L"search|" + std::to_wstring(view->item) + L"|" +
             std::to_wstring(view->search_serial) + L"|" +
             std::to_wstring(static_cast<int>(view->search_kind)) + L"|" +
             std::to_wstring(0) + L"|" +
             Utf8ToWide(UrlEncode(utf8)));
  Log("[ml] online search item=%llu serial=%llu kind=%s q=%s",
      static_cast<unsigned long long>(view->item),
      static_cast<unsigned long long>(view->search_serial),
      WideToUtf8(SearchKindName(view->search_kind)).c_str(), utf8.c_str());
}

int SearchRequestOffset(const ViewState* view) {
  if (!view) return 0;
  if (view->search_tail_repairing && view->search_total > 0) {
    return std::max(0, view->search_total - kOnlineSearchPageSize);
  }
  return std::max(0, view->search_next_offset);
}

void MaybeLoadMore(ViewState* view) {
  if (!view || !view->online_search || view->detail_open || !view->list) {
    return;
  }
  if (view->search_loading || view->search_loading_more ||
      view->online_query.empty()) {
    return;
  }
  const int count = static_cast<int>(VisibleCount(view));
  if (count <= 0) return;
  const bool needs_repair =
      !view->search_has_more && view->search_total > count &&
      !view->search_tail_repair_done;
  if (!view->search_has_more && !needs_repair) return;
  if (!needs_repair &&
      (view->search_next_offset <= 0 || view->search_next_offset >= 10000)) {
    if (view->search_next_offset >= 10000) {
      view->search_has_more = false;
      UpdateOnlineSearchStatus(view);
      Log("[ml] search more capped item=%llu offset=%d",
          static_cast<unsigned long long>(view->item),
          view->search_next_offset);
    }
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!view->search_more_error.empty() && now < view->search_retry_at) {
    return;
  }

  int top = ListView_GetTopIndex(view->list);
  if (top < 0) top = 0;
  int page = ListView_GetCountPerPage(view->list);
  if (page <= 0) page = 12;
  constexpr int kPrefetchRows = 8;
  if (top + page + kPrefetchRows < count) return;

  view->search_loading_more = true;
  view->search_more_error.clear();
  view->search_tail_repairing = needs_repair;
  if (needs_repair) view->search_tail_repair_done = true;
  UpdateOnlineSearchStatus(view);
  const int request_offset = SearchRequestOffset(view);
  EnqueueJob(L"search|" + std::to_wstring(view->item) + L"|" +
             std::to_wstring(view->search_serial) + L"|" +
             std::to_wstring(static_cast<int>(view->search_kind)) + L"|" +
             std::to_wstring(request_offset) + L"|" +
             Utf8ToWide(UrlEncode(WideToUtf8(view->online_query))));
  Log("[ml] search more request item=%llu serial=%llu kind=%s offset=%d "
      "next=%d loaded=%d total=%d repair=%d",
      static_cast<unsigned long long>(view->item),
      static_cast<unsigned long long>(view->search_serial),
      WideToUtf8(SearchKindName(view->search_kind)).c_str(),
      request_offset, view->search_next_offset, count, view->search_total,
      needs_repair ? 1 : 0);
}

void OpenEntityDetail(ViewState* view, int row) {
  if (!view || !view->online_search || view->detail_open) return;
  const size_t index = TrackIndexAtRow(view, row);
  if (index >= view->entities.size()) return;
  const SearchEntity entity = view->entities[index];
  view->saved_entities = view->entities;
  view->saved_query = view->online_query;
  view->saved_total = view->search_total;
  view->saved_has_more = view->search_has_more;
  view->saved_top = ListView_GetTopIndex(view->list);
  // 打开详情后，搜索列表的续页响应不能再回填到详情曲目里。
  ++view->search_serial;
  view->search_loading_more = false;
  if (view->search_tail_repairing) view->search_tail_repair_done = false;
  view->search_tail_repairing = false;
  view->search_more_error.clear();

  view->detail_open = true;
  view->detail_title =
      (view->search_kind == SearchKind::Album ? L"专辑：" : L"歌单：") +
      entity.title;
  for (int i = 0; i < 3; ++i) {
    if (view->kind_buttons[i]) ShowWindow(view->kind_buttons[i], SW_HIDE);
  }
  if (view->search) ShowWindow(view->search, SW_HIDE);
  if (view->search_button) ShowWindow(view->search_button, SW_HIDE);
  if (view->back_button) ShowWindow(view->back_button, SW_SHOW);

  SetupColumns(view);
  view->tracks.clear();
  view->cover_indices.clear();
  view->cover_requested.clear();
  if (view->covers) ImageList_RemoveAll(view->covers);
  view->loading = true;
  view->loaded = false;

  const std::wstring query =
      (view->search_kind == SearchKind::Album ? L"album=" : L"playlist=") +
      std::to_wstring(entity.id);
  EnqueueJob(L"tracks|" + query + L"|" + std::to_wstring(view->item));
  Log("[ml] entity detail item=%llu kind=%s id=%lld",
      static_cast<unsigned long long>(view->item),
      WideToUtf8(SearchKindName(view->search_kind)).c_str(), entity.id);

  RECT client = {};
  GetClientRect(view->hwnd, &client);
  LayoutChildren(view, client.right, client.bottom);
  FillView(view);
  if (view->status) SetWindowTextW(view->status, L"正在加载…");
}

void CloseEntityDetail(ViewState* view) {
  if (!view || !view->detail_open) return;
  view->detail_open = false;
  view->entities = view->saved_entities;
  view->online_query = view->saved_query;
  view->search_total = view->saved_total;
  view->search_has_more = view->saved_has_more;
  view->search_loading = false;
  view->search_loading_more = false;
  view->search_tail_repairing = false;
  view->search_more_error.clear();
  view->loading = false;
  if (view->back_button) ShowWindow(view->back_button, SW_HIDE);
  for (int i = 0; i < 3; ++i) {
    if (view->kind_buttons[i]) ShowWindow(view->kind_buttons[i], SW_SHOW);
  }
  if (view->search) ShowWindow(view->search, SW_SHOW);
  if (view->search_button) ShowWindow(view->search_button, SW_SHOW);
  SetupColumns(view);
  RECT client = {};
  GetClientRect(view->hwnd, &client);
  LayoutChildren(view, client.right, client.bottom);
  FillView(view);
  if (view->saved_top >= 0 &&
      view->saved_top < static_cast<int>(view->visible_indices.size())) {
    ListView_EnsureVisible(view->list, view->saved_top, FALSE);
  }
  Log("[ml] entity detail closed item=%llu kind=%s rows=%zu",
      static_cast<unsigned long long>(view->item),
      WideToUtf8(SearchKindName(view->search_kind)).c_str(),
      view->entities.size());
}

void SwitchSearchKind(ViewState* view, SearchKind kind) {
  if (!view || !view->online_search || view->detail_open) return;
  if (view->search_kind == kind) return;
  // 切换类型即作废在途请求，避免旧类型结果把页签状态改回去。
  ++view->search_serial;
  view->search_loading = false;
  view->search_kind = kind;
  UpdateKindButtons(view);
  SetupColumns(view);
  view->entities.clear();
  view->tracks.clear();
  view->cover_indices.clear();
  view->cover_requested.clear();
  if (view->covers) ImageList_RemoveAll(view->covers);
  view->search_error.clear();
  view->search_total = 0;
  view->search_has_more = false;
  view->search_next_offset = 0;
  view->search_loading_more = false;
  view->search_tail_repairing = false;
  view->search_tail_repair_done = false;
  view->search_more_error.clear();
  Log("[ml] search kind item=%llu kind=%s",
      static_cast<unsigned long long>(view->item),
      WideToUtf8(SearchKindName(kind)).c_str());
  if (!ReadSearchText(view).empty()) {
    StartOnlineSearch(view);
  } else {
    FillView(view);
  }
  RECT client = {};
  GetClientRect(view->hwnd, &client);
  LayoutChildren(view, client.right, client.bottom);
}

LRESULT CALLBACK SearchEditHook(HWND hwnd, UINT message, WPARAM wparam,
                                LPARAM lparam) {
  auto* view = reinterpret_cast<ViewState*>(
      GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (view && view->online_search && message == WM_GETDLGCODE) {
    // 媒体库视图挂在 #32770 对话框下；不声明 WANTALLKEYS 时，
    // Enter 会被对话框默认按钮逻辑吞掉，EDIT 收不到 WM_KEYDOWN。
    return DLGC_WANTALLKEYS;
  }
  if (view && view->online_search && message == WM_KEYDOWN &&
      wparam == VK_RETURN) {
    StartOnlineSearch(view);
    return 0;
  }
  if (view && view->online_search && message == WM_CHAR &&
      (wparam == L'\r' || wparam == L'\n')) {
    return 0;
  }
  if (view && view->search_proc) {
    return CallWindowProcW(view->search_proc, hwnd, message, wparam, lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool ShouldShowLikeMark(const ViewState* view, int row) {
  if (!view || view->item == kLikedId) return false;
  const bool entity_mode =
      view->online_search && view->search_kind != SearchKind::Song &&
      !view->detail_open;
  if (entity_mode) return false;
  if (row < 0 || static_cast<size_t>(row) >= view->visible_indices.size()) {
    return false;
  }
  const size_t index = TrackIndexAtRow(view, row);
  if (index >= view->tracks.size()) return false;
  return g_liked_ids.find(view->tracks[index].id) != g_liked_ids.end();
}

void DrawLikeMark(ViewState* view, NMLVCUSTOMDRAW* draw) {
  if (!view || !draw) return;
  const int row = static_cast<int>(draw->nmcd.dwItemSpec);
  if (!ShouldShowLikeMark(view, row)) return;
  const size_t index = TrackIndexAtRow(view, row);
  if (index >= view->tracks.size()) return;
  const std::wstring& title = view->tracks[index].name;
  HDC dc = draw->nmcd.hdc;
  HFONT font = reinterpret_cast<HFONT>(
      SendMessageW(view->list, WM_GETFONT, 0, 0));
  HGDIOBJ old_font = font ? SelectObject(dc, font) : nullptr;
  SIZE text_size = {};
  SIZE heart_size = {};
  if (!title.empty()) {
    GetTextExtentPoint32W(dc, title.c_str(),
                          static_cast<int>(title.size()), &text_size);
  }
  GetTextExtentPoint32W(dc, L"\x2665", 1, &heart_size);
  const RECT& cell = draw->nmcd.rc;
  const int x = cell.left + 6 + text_size.cx + 4;
  const int y =
      cell.top + ((cell.bottom - cell.top) - heart_size.cy) / 2;
  if (x + heart_size.cx <= cell.right) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(214, 48, 48));
    TextOutW(dc, x, y, L"\x2665", 1);
  }
  if (old_font) SelectObject(dc, old_font);
}

LRESULT HandleListCustomDraw(ViewState* view, NMLVCUSTOMDRAW* draw) {
  if (!draw) return CDRF_DODEFAULT;
  switch (draw->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
      return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
      return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
      if (draw->iSubItem == 2 &&
          ShouldShowLikeMark(view, static_cast<int>(draw->nmcd.dwItemSpec))) {
        return CDRF_NOTIFYPOSTPAINT;
      }
      return CDRF_DODEFAULT;
    case CDDS_ITEMPOSTPAINT | CDDS_SUBITEM:
      if (draw->iSubItem == 2) DrawLikeMark(view, draw);
      return CDRF_DODEFAULT;
    default:
      return CDRF_DODEFAULT;
  }
}

LRESULT CALLBACK ViewWndProcImpl(HWND hwnd, UINT message, WPARAM wparam,
                                 LPARAM lparam) {
  auto* view =
      reinterpret_cast<ViewState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_SIZE:
      if (view && view->list) {
        LayoutChildren(view, LOWORD(lparam), HIWORD(lparam));
      }
      return 0;
    case WM_TIMER:
      if (wparam == kToastTimerId) {
        KillTimer(hwnd, kToastTimerId);
        if (view && view->toast) ShowWindow(view->toast, SW_HIDE);
        return 0;
      }
      if (wparam == kFilterTimerId) {
        KillTimer(hwnd, kFilterTimerId);
        ApplyFilter(view);
        return 0;
      }
      if (wparam == kCoverTimerId) {
        const auto timer_start = std::chrono::steady_clock::now();
        MaybeLoadMore(view);
        RequestVisibleCovers(view);
        const double elapsed = MsSince(timer_start);
        if (elapsed >= 25.0) {
          Log("[ml] cover timer slow ms=%.1f", elapsed);
        }
      }
      return 0;
    case WM_CTLCOLORSTATIC:
      if (view && reinterpret_cast<HWND>(lparam) == view->toast) {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_INFOTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_INFOBK));
      }
      break;
    case WM_COMMAND:
      if (view && !view->online_search && view->search &&
          LOWORD(wparam) == kSearchEditId &&
          HIWORD(wparam) == EN_CHANGE) {
        SetTimer(hwnd, kFilterTimerId, 120, nullptr);
        return 0;
      }
      if (view && view->online_search &&
          LOWORD(wparam) == kSearchButtonId &&
          HIWORD(wparam) == BN_CLICKED) {
        StartOnlineSearch(view);
        return 0;
      }
      if (view && view->locate_button &&
          LOWORD(wparam) == kLocateButtonId &&
          HIWORD(wparam) == BN_CLICKED) {
        if (view->item == kNowPlayingId) {
          if (!RevealNowPlayingRow(view) && view->status) {
            SetWindowTextW(view->status, L"当前没有正在播放的曲目");
          }
          return 0;
        }
        switch (RevealCurrentTrack(view)) {
          case RevealState::Ok:
            // 成功时不覆盖「共 N 首」状态，滚动和选中本身就是反馈。
            break;
          case RevealState::Filtered:
            if (view->status) {
              SetWindowTextW(view->status,
                              L"当前播放曲目被搜索条件过滤掉了");
            }
            break;
          case RevealState::NotInList:
            if (view->status) {
              SetWindowTextW(view->status, L"当前播放曲目不在本列表中");
            }
            break;
          default:
            if (view->status) {
              SetWindowTextW(view->status, L"当前播放的不是在线曲目");
            }
            break;
        }
        return 0;
      }
      if (view && view->online_search && HIWORD(wparam) == BN_CLICKED) {
        const int id = LOWORD(wparam);
        if (id == kKindSongId) {
          SwitchSearchKind(view, SearchKind::Song);
          return 0;
        }
        if (id == kKindAlbumId) {
          SwitchSearchKind(view, SearchKind::Album);
          return 0;
        }
        if (id == kKindPlaylistId) {
          SwitchSearchKind(view, SearchKind::Playlist);
          return 0;
        }
        if (id == kBackButtonId && view->detail_open) {
          CloseEntityDetail(view);
          return 0;
        }
      }
      break;
    case WM_NOTIFY: {
      auto* header = reinterpret_cast<NMHDR*>(lparam);
      if (view && header && header->idFrom == kListId &&
          header->code == LVN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMLVDISPINFOW*>(lparam);
        const int row = info->item.iItem;
        if (row < 0 ||
            static_cast<size_t>(row) >= view->visible_indices.size()) {
          return 0;
        }
        const size_t index = TrackIndexAtRow(view, row);
        const bool entity_mode = view->online_search &&
                                 view->search_kind != SearchKind::Song &&
                                 !view->detail_open;
        if (info->item.mask & LVIF_TEXT) {
          const wchar_t* text = L"";
          if (entity_mode && index < view->entities.size()) {
            const SearchEntity& entity = view->entities[index];
            switch (info->item.iSubItem) {
              case 1:
                text = entity.title.c_str();
                break;
              case 2:
                text = entity.sub.c_str();
                break;
              case 3:
                text = entity.meta.c_str();
                break;
              default:
                break;
            }
          } else if (index < view->tracks.size()) {
            const TrackEntry& track = view->tracks[index];
            switch (info->item.iSubItem) {
              case 0:
                text = L"";
                break;
              case 1:
                text = (view->item == kNowPlayingId &&
                        row == view->now_playing_row)
                           ? L"▶"
                           : view->row_index[index].c_str();
                break;
              case 2:
                text = track.name.c_str();
                break;
              case 3:
                text = track.artist.c_str();
                break;
              case 4:
                text = track.album.c_str();
                break;
              case 5:
                text = view->row_duration[index].c_str();
                break;
              default:
                break;
            }
          }
          info->item.pszText = const_cast<wchar_t*>(text);
        }
        if ((info->item.mask & LVIF_IMAGE) && info->item.iSubItem == 0) {
          const long long cover_key =
              entity_mode && index < view->entities.size()
                  ? EntityCoverKey(view->search_kind, view->entities[index].id)
                  : (index < view->tracks.size() ? view->tracks[index].id : 0);
          auto cover = view->cover_indices.find(cover_key);
          info->item.iImage =
              cover == view->cover_indices.end() ? -1 : cover->second;
        }
        return 0;
      }
      // comctl32 v5 会发 ANSI 版本的通知，同样需要应答。
      if (view && header && header->idFrom == kListId &&
          header->code == LVN_GETDISPINFOA) {
        static thread_local std::string ansi_text;
        auto* info = reinterpret_cast<NMLVDISPINFOA*>(lparam);
        const int row = info->item.iItem;
        if (row < 0 ||
            static_cast<size_t>(row) >= view->visible_indices.size()) {
          return 0;
        }
        const size_t index = TrackIndexAtRow(view, row);
        const bool entity_mode = view->online_search &&
                                 view->search_kind != SearchKind::Song &&
                                 !view->detail_open;
        bool playing_marker = false;
        if (info->item.mask & LVIF_TEXT) {
          const std::wstring* text = nullptr;
          if (entity_mode && index < view->entities.size()) {
            const SearchEntity& entity = view->entities[index];
            switch (info->item.iSubItem) {
              case 1:
                text = &entity.title;
                break;
              case 2:
                text = &entity.sub;
                break;
              case 3:
                text = &entity.meta;
                break;
              default:
                break;
            }
          } else if (index < view->tracks.size()) {
            const TrackEntry& track = view->tracks[index];
            switch (info->item.iSubItem) {
              case 1:
                if (view->item == kNowPlayingId &&
                    row == view->now_playing_row) {
                  playing_marker = true;
                } else {
                  text = &view->row_index[index];
                }
                break;
              case 2:
                text = &track.name;
                break;
              case 3:
                text = &track.artist;
                break;
              case 4:
                text = &track.album;
                break;
              case 5:
                text = &view->row_duration[index];
                break;
              default:
                break;
            }
          }
          ansi_text = playing_marker
                          ? std::string(">")
                          : (text ? WideToUtf8(*text) : std::string());
          info->item.pszText = const_cast<char*>(ansi_text.c_str());
        }
        if ((info->item.mask & LVIF_IMAGE) && info->item.iSubItem == 0) {
          const long long cover_key =
              entity_mode && index < view->entities.size()
                  ? EntityCoverKey(view->search_kind, view->entities[index].id)
                  : (index < view->tracks.size() ? view->tracks[index].id : 0);
          auto cover = view->cover_indices.find(cover_key);
          info->item.iImage =
              cover == view->cover_indices.end() ? -1 : cover->second;
        }
        return 0;
      }
      if (view && header && header->idFrom == kListId &&
          header->code == NM_CUSTOMDRAW) {
        return HandleListCustomDraw(
            view, reinterpret_cast<NMLVCUSTOMDRAW*>(lparam));
      }
      if (view && header && header->idFrom == kListId &&
          header->code == NM_DBLCLK) {
        int index = ListView_GetNextItem(view->list, -1, LVNI_SELECTED);
        if (index >= 0) {
          if (view->online_search && view->search_kind != SearchKind::Song &&
              !view->detail_open) {
            OpenEntityDetail(view, index);
          } else {
            PlayTrackAt(view, index);
          }
        }
      }
      return 0;
    }
    case WM_NCDESTROY:
      if (view) {
        Log("[ml] view destroy item=%llu hwnd=%p",
            static_cast<unsigned long long>(view->item), hwnd);
        KillTimer(hwnd, kCoverTimerId);
        KillTimer(hwnd, kFilterTimerId);
        for (auto it = g_views.begin(); it != g_views.end(); ++it) {
          if (it->second == view) {
            g_views.erase(it);
            break;
          }
        }
        if (view->covers) ImageList_Destroy(view->covers);
        delete view;
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK ViewWndProc(HWND hwnd, UINT message, WPARAM wparam,
                             LPARAM lparam) {
  try {
    return ViewWndProcImpl(hwnd, message, wparam, lparam);
  } catch (const std::exception& e) {
    LogError("[fault] view wndproc msg=0x%04X: %s", message, e.what());
  } catch (...) {
    LogError("[fault] view wndproc msg=0x%04X: unknown", message);
  }
  if (message == WM_NCDESTROY) return 0;
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void RequestLikedIds(bool force) {
  if (!force && g_liked_ids_requested) return;
  g_liked_ids_requested = true;
  EnqueueJob(L"liked_ids|" + std::wstring(force ? L"force" : L""));
}

ViewState* CreateView(UINT_PTR item, HWND parent) {
  const auto create_start = std::chrono::steady_clock::now();
  HWND hwnd = CreateWindowExW(0, kViewClass, L"",
                              WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0,
                              0, parent, nullptr, g_instance, nullptr);
  if (!hwnd) return nullptr;
  auto* view = new ViewState();
  view->hwnd = hwnd;
  view->item = item;
  view->list = CreateWindowExW(
      WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
      WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS |
          LVS_OWNERDATA,
      0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)),
      g_instance, nullptr);
  if (!view->list) {
    DestroyWindow(hwnd);
    delete view;
    return nullptr;
  }
  view->covers =
      ImageList_Create(kCoverSize, kCoverSize, ILC_COLOR32 | ILC_MASK, 0, 16);
  if (view->covers) {
    ListView_SetImageList(view->list, view->covers, LVSIL_SMALL);
  }
  SetWindowLongPtrW(view->list, GWLP_USERDATA,
                    reinterpret_cast<LONG_PTR>(view));
  view->list_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
      view->list, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ListViewHook)));
  SetTimer(hwnd, kCoverTimerId, 700, nullptr);
  ListView_SetExtendedListViewStyle(
      view->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
  HFONT font = reinterpret_cast<HFONT>(
      SendMessageW(g_plugin.hwndLibraryParent, WM_GETFONT, 0, 0));
  if (!font) font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  SendMessageW(view->list, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  const bool online_search = item == kOnlineSearchId;
  view->online_search = online_search;
  if (item == kLikedId || online_search) {
    view->search = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL, 0, 0,
        0, 24, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSearchEditId)),
        g_instance, nullptr);
    if (view->search) {
      SendMessageW(view->search, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
      SendMessageW(view->search, 0x1501, TRUE,
                   reinterpret_cast<LPARAM>(
                       online_search ? L"搜索在线音乐，回车确认"
                                     : L"在我喜欢的音乐中搜索…"));
      if (online_search) {
        SetWindowLongPtrW(view->search, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(view));
        view->search_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            view->search, GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(SearchEditHook)));
        view->search_button = CreateWindowExW(
            0, L"BUTTON", L"搜索",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0,
            24,
            hwnd,
            reinterpret_cast<HMENU>(
                static_cast<INT_PTR>(kSearchButtonId)),
            g_instance, nullptr);
        if (view->search_button) {
          SendMessageW(view->search_button, WM_SETFONT,
                       reinterpret_cast<WPARAM>(font), TRUE);
        }
        const wchar_t* kind_text[3] = {L"单曲", L"专辑", L"歌单"};
        const int kind_ids[3] = {kKindSongId, kKindAlbumId, kKindPlaylistId};
        for (int i = 0; i < 3; ++i) {
          DWORD style =
              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON;
          if (i == 0) style |= WS_GROUP;
          view->kind_buttons[i] = CreateWindowExW(
              0, L"BUTTON", kind_text[i], style, 0, 0, 0, 24, hwnd,
              reinterpret_cast<HMENU>(static_cast<INT_PTR>(kind_ids[i])),
              g_instance, nullptr);
          if (view->kind_buttons[i]) {
            SendMessageW(view->kind_buttons[i], WM_SETFONT,
                         reinterpret_cast<WPARAM>(font), TRUE);
          }
        }
        if (view->kind_buttons[0]) {
          SendMessageW(view->kind_buttons[0], BM_SETCHECK, BST_CHECKED, 0);
        }
        view->back_button = CreateWindowExW(
            0, L"BUTTON", L"← 返回搜索", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 24,
            hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBackButtonId)),
            g_instance, nullptr);
        if (view->back_button) {
          SendMessageW(view->back_button, WM_SETFONT,
                       reinterpret_cast<WPARAM>(font), TRUE);
        }
      } else if (item == kLikedId) {
        // 「我喜欢的音乐」：一键定位到当前正在播放的那首。
        view->locate_button = CreateWindowExW(
            0, L"BUTTON", L"定位",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 24,
            hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kLocateButtonId)),
            g_instance, nullptr);
        if (view->locate_button) {
          SendMessageW(view->locate_button, WM_SETFONT,
                       reinterpret_cast<WPARAM>(font), TRUE);
        }
      }
    }
  }
  if (item == kNowPlayingId) {
    // 「正在播放」：定位到原生队列里当前播放的那一行。
    view->locate_button = CreateWindowExW(
        0, L"BUTTON", L"定位",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 24, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kLocateButtonId)),
        g_instance, nullptr);
    if (view->locate_button) {
      SendMessageW(view->locate_button, WM_SETFONT,
                   reinterpret_cast<WPARAM>(font), TRUE);
    }
  }
  if (item == kLikedId || online_search || item == kFmId ||
      item == kNowPlayingId) {
    view->status = CreateWindowExW(
        0, L"STATIC", online_search ? L"输入关键词后按回车" : L"共 0 首",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX |
            SS_ENDELLIPSIS,
        0, 0, 0, 21, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStatusId)), g_instance,
        nullptr);
    if (view->status) {
      SendMessageW(view->status, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
    }
  }
  // 浮动提示：默认隐藏，动作完成时短暂显示。
  view->toast = CreateWindowExW(
      WS_EX_NOACTIVATE | WS_EX_CLIENTEDGE, L"STATIC", L"",
      WS_CHILD | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX, 0, 0, 0,
      kToastHeight, hwnd,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kToastId)), g_instance,
      nullptr);
  if (view->toast) {
    SendMessageW(view->toast, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  }
  SetupColumns(view);
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(view));
  g_views[item] = view;
  RequestLikedIds(false);
  Log("[ml] view created item=%llu hwnd=%p parent=%p ms=%.1f",
      static_cast<unsigned long long>(item), hwnd, parent,
      MsSince(create_start));
  return view;
}

ViewState* FindView(UINT_PTR item) {
  auto found = g_views.find(item);
  return found == g_views.end() ? nullptr : found->second;
}

void DestroyView(UINT_PTR item) {
  ViewState* view = FindView(item);
  if (!view) return;
  if (IsWindow(view->hwnd)) {
    DestroyWindow(view->hwnd);
  } else {
    delete view;
    g_views.erase(item);
  }
}

// 判断某个树节点是不是 gen_ml 自带的「正在播放」。
bool IsBuiltinNowPlayingId(UINT_PTR id) {
  if (!id || id == kNowPlayingId || !g_plugin.hwndLibraryParent) return false;
  HANDLE handle = reinterpret_cast<HANDLE>(SendMessageW(
      g_plugin.hwndLibraryParent, WM_ML_IPC, static_cast<WPARAM>(id),
      ML_IPC_TREEITEM_GETHANDLE));
  if (!handle) return false;
  UINT_PTR read_id = 0;
  std::wstring title;
  if (!MlGetItemInfo(handle, &read_id, &title)) return false;
  return read_id == id && IsBuiltinNowPlayingTitle(title);
}

LRESULT CALLBACK NpParentSubclass(HWND hwnd, UINT message, WPARAM wparam,
                                  LPARAM lparam, UINT_PTR subclass_id,
                                  DWORD_PTR ref_data) {
  if (message == WM_SIZE && g_np_overlay && IsWindow(g_np_overlay) &&
      GetParent(g_np_overlay) == hwnd && g_plugin.hwndLibraryParent) {
    HWND current = reinterpret_cast<HWND>(SendMessageW(
        g_plugin.hwndLibraryParent, WM_ML_IPC, 0, ML_IPC_GETCURRENTVIEW));
    if (current && current != g_np_overlay && IsWindow(current)) {
      SyncOverlayToView(current);
    }
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

void HideNowPlayingOverlay() {
  if (g_np_overlay && IsWindow(g_np_overlay)) {
    ShowWindow(g_np_overlay, SW_HIDE);
  }
}

// gen_ml 的视图是媒体库窗口的直接子窗口，按它的矩形摆放覆盖层。
void SyncOverlayToView(HWND current) {
  if (!g_np_overlay || !IsWindow(g_np_overlay) || !current) return;
  HWND parent = GetParent(g_np_overlay);
  if (!parent) return;
  RECT rect = {};
  if (!GetWindowRect(current, &rect)) return;
  MapWindowPoints(HWND_DESKTOP, parent, reinterpret_cast<LPPOINT>(&rect), 2);
  SetWindowPos(g_np_overlay, HWND_TOP, rect.left, rect.top,
               rect.right - rect.left, rect.bottom - rect.top, SWP_SHOWWINDOW);
}

// 原生「正在播放」节点：gen_ml 会先建它自己的视图，我们随后用队列镜像盖上去。
void ShowNowPlayingOverlay() {
  if (!g_plugin.hwndLibraryParent) return;
  HWND current = reinterpret_cast<HWND>(SendMessageW(
      g_plugin.hwndLibraryParent, WM_ML_IPC, 0, ML_IPC_GETCURRENTVIEW));
  if (!current || !IsWindow(current)) {
    LogWarn("[ml] np overlay: current view unavailable");
    return;
  }
  if (current == g_np_overlay) {
    ShowWindow(g_np_overlay, SW_SHOWNA);
    return;
  }
  HWND parent = GetParent(current);
  if (!parent || !IsWindow(parent)) parent = current;
  if (!g_np_overlay || !IsWindow(g_np_overlay) ||
      g_np_overlay_parent != parent) {
    if (g_np_overlay && IsWindow(g_np_overlay)) DestroyWindow(g_np_overlay);
    g_np_overlay = nullptr;
    g_np_overlay_parent = nullptr;
    ViewState* view = CreateView(kNowPlayingId, parent);
    if (!view) {
      LogWarn("[ml] np overlay: create view failed");
      return;
    }
    g_np_overlay = view->hwnd;
    g_np_overlay_parent = parent;
    SetWindowSubclass(parent, NpParentSubclass, kNpParentSubclassId, 0);
  }
  SyncOverlayToView(current);
  if (ViewState* view = FindView(kNowPlayingId)) {
    RefreshNowPlayingView(view, true);
  }
  Log("[ml] np overlay parent=%p view=%p", parent, g_np_overlay);
}

bool IsTrackNode(UINT_PTR id) {
  return id == kLikedId || id == kRecentId || id == kRecentWeekId ||
         id == kDailyId ||
         IsPlaylistItem(id, nullptr) || IsAlbumItem(id, nullptr);
}

bool IsSearchNode(UINT_PTR id) { return id == kOnlineSearchId; }

bool HasNativeView(UINT_PTR id) {
  return IsTrackNode(id) || IsSearchNode(id) || id == kFmId ||
         IsNowPlayingId(id);
}

std::wstring TracksQuery(UINT_PTR id) {
  if (id == kLikedId) return L"liked=1";
  if (id == kDailyId) return L"daily=1";
  if (id == kRecentId) return L"recent=1";
  if (id == kRecentWeekId) return L"recent=1&week=1";
  long long playlist_id = 0;
  if (IsPlaylistItem(id, &playlist_id)) {
    return L"playlist=" + std::to_wstring(playlist_id);
  }
  long long album_id = 0;
  if (IsAlbumItem(id, &album_id)) {
    return L"album=" + std::to_wstring(album_id);
  }
  return {};
}

void RequestTracks(UINT_PTR item, bool force) {
  ViewState* view = FindView(item);
  if (!view || view->loading) return;
  if (!force && view->loaded &&
      std::chrono::steady_clock::now() - view->loaded_at <
          std::chrono::seconds(kTrackRefreshSeconds)) {
    return;
  }
  std::wstring query = TracksQuery(item);
  if (query.empty()) return;
  view->loading = true;
  EnqueueJob(L"tracks|" + query + L"|" + std::to_wstring(item) +
             (force ? L"|force" : L""));
}

bool WaitForServer() {
  std::string body;
  std::string error;
  for (int attempt = 0; attempt < 40 && !g_stop.load(); ++attempt) {
    if (HttpGet(L"/help", &body, &error)) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  Log("[ml] server not ready: %s", error.c_str());
  return false;
}

void PostUi(UiAction* action) {
  if (!action) return;
  if (!g_ui_window ||
      !PostMessageW(g_ui_window, WM_NECLOUD_UI, 0,
                    reinterpret_cast<LPARAM>(action))) {
    delete action;
  }
}

void ClearPlaylistChildren() {
  for (const auto& entry : g_playlist_nodes) DeleteItem(entry.second.handle);
  g_playlist_nodes.clear();
  g_playlist_order.clear();
  g_playlist_ids.clear();
  if (g_empty_handle) {
    DeleteItem(g_empty_handle);
    g_empty_handle = nullptr;
  }
  if (g_empty_subscribed_handle) {
    DeleteItem(g_empty_subscribed_handle);
    g_empty_subscribed_handle = nullptr;
  }
}

void ClearAlbumChildren() {
  for (const auto& entry : g_album_nodes) {
    DestroyView(entry.second.node_id);
    DeleteItem(entry.second.handle);
  }
  g_album_nodes.clear();
  g_album_order.clear();
  g_album_ids.clear();
  if (g_album_empty_handle) {
    DeleteItem(g_album_empty_handle);
    g_album_empty_handle = nullptr;
  }
  if (g_album_placeholder_handle) {
    DeleteItem(g_album_placeholder_handle);
    g_album_placeholder_handle = nullptr;
  }
}

bool SameTrack(const TrackEntry& a, const TrackEntry& b) {
  return a.id == b.id && a.name == b.name && a.artist == b.artist &&
         a.album == b.album && a.cover_url == b.cover_url &&
         a.duration == b.duration;
}

bool SameTracks(const std::vector<TrackEntry>& a,
                const std::vector<TrackEntry>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (!SameTrack(a[i], b[i])) return false;
  }
  return true;
}

size_t MergeTracks(std::vector<TrackEntry>* destination,
                   std::vector<TrackEntry>&& incoming) {
  if (!destination) return 0;
  std::set<long long> seen;
  for (const TrackEntry& track : *destination) {
    if (track.id > 0) seen.insert(track.id);
  }
  size_t added = 0;
  for (TrackEntry& track : incoming) {
    if (track.id <= 0 || !seen.insert(track.id).second) continue;
    destination->push_back(std::move(track));
    ++added;
  }
  return added;
}

size_t MergeEntities(std::vector<SearchEntity>* destination,
                     std::vector<SearchEntity>&& incoming) {
  if (!destination) return 0;
  std::set<long long> seen;
  for (const SearchEntity& entity : *destination) {
    if (entity.id > 0) seen.insert(entity.id);
  }
  size_t added = 0;
  for (SearchEntity& entity : incoming) {
    if (entity.id <= 0 || !seen.insert(entity.id).second) continue;
    destination->push_back(std::move(entity));
    ++added;
  }
  return added;
}

void ApplyAlbums(UiAction* action) {
  if (!action) return;
  g_album_entries = action->albums;
  if (!g_albums_materialized) {
    wchar_t text[96];
    if (g_album_entries.empty()) {
      swprintf_s(text, L"（暂无收藏专辑）");
    } else {
      swprintf_s(text, L"（%zu 张专辑，点击展开）",
                 g_album_entries.size());
    }
    if (!g_album_placeholder_handle) {
      g_album_placeholder_handle =
          AddItem(kAlbumsId, kAlbumPlaceholderId, text, false);
    } else {
      SetItemTitle(g_album_placeholder_handle, text);
    }
    g_albums_loaded = true;
    g_albums_loaded_at = std::chrono::steady_clock::now();
    if (action->complete) g_loading_albums.store(false);
    Log("[ml] albums cached count=%zu materialized=0 cached=%d complete=%d",
        g_album_entries.size(), action->from_cache ? 1 : 0,
        action->complete ? 1 : 0);
    return;
  }

  std::vector<const AlbumEntry*> wanted;
  wanted.reserve(action->albums.size());
  for (const AlbumEntry& entry : action->albums) {
    if (entry.id > 0 && !entry.name.empty()) wanted.push_back(&entry);
  }

  // 云端已取消收藏的专辑：连节点和可能存在的右侧视图一起删掉。
  for (auto it = g_album_nodes.begin(); it != g_album_nodes.end();) {
    bool keep = false;
    for (const AlbumEntry* entry : wanted) {
      if (entry->id == it->first) {
        keep = true;
        break;
      }
    }
    if (keep) {
      ++it;
      continue;
    }
    Log("[ml] album removed id=%lld name=%s", it->first,
        WideToUtf8(it->second.name).c_str());
    DestroyView(it->second.node_id);
    DeleteItem(it->second.handle);
    g_album_ids.erase(it->second.node_id);
    it = g_album_nodes.erase(it);
  }

  std::vector<long long> incoming;
  incoming.reserve(wanted.size());
  for (const AlbumEntry* entry : wanted) incoming.push_back(entry->id);

  std::vector<long long> surviving_order;
  for (long long id : g_album_order) {
    if (g_album_nodes.find(id) != g_album_nodes.end()) {
      surviving_order.push_back(id);
    }
  }
  std::vector<long long> incoming_surviving;
  for (long long id : incoming) {
    if (g_album_nodes.find(id) != g_album_nodes.end()) {
      incoming_surviving.push_back(id);
    }
  }
  const bool reorder = surviving_order != incoming_surviving;

  long long selected_album = 0;
  {
    auto found = g_album_ids.find(g_selected_id);
    if (found != g_album_ids.end()) selected_album = found->second;
  }
  if (reorder) {
    Log("[ml] album order changed, rebuilding subtree");
    ClearAlbumChildren();
  }

  size_t added = 0;
  size_t renamed = 0;
  for (const AlbumEntry* entry : wanted) {
    auto found = g_album_nodes.find(entry->id);
    if (found != g_album_nodes.end()) {
      if (found->second.name != entry->name) {
        SetItemTitle(found->second.handle, entry->name);
        found->second.name = entry->name;
        ++renamed;
      }
      found->second.artist = entry->artist;
      found->second.cover_url = entry->cover_url;
      found->second.size = entry->size;
      continue;
    }
    UINT_PTR node_id = AllocAlbumNodeId(entry->id);
    HANDLE handle = AddItem(kAlbumsId, node_id, entry->name, false);
    if (!handle) continue;
    AlbumNode node;
    node.handle = handle;
    node.node_id = node_id;
    node.name = entry->name;
    node.artist = entry->artist;
    node.cover_url = entry->cover_url;
    node.size = entry->size;
    g_album_ids[node_id] = entry->id;
    g_album_nodes[entry->id] = std::move(node);
    ++added;
  }

  g_album_order.clear();
  for (long long id : incoming) {
    if (g_album_nodes.find(id) != g_album_nodes.end()) {
      g_album_order.push_back(id);
    }
  }

  if (g_album_nodes.empty()) {
    if (!g_album_empty_handle) {
      g_album_empty_handle =
          AddItem(kAlbumsId, kEmptyId + 1, L"（暂无收藏专辑）", false);
    }
  } else if (g_album_empty_handle) {
    DeleteItem(g_album_empty_handle);
    g_album_empty_handle = nullptr;
  }

  if (reorder && selected_album != 0) {
    auto found = g_album_nodes.find(selected_album);
    if (found != g_album_nodes.end()) {
      HANDLE handle = reinterpret_cast<HANDLE>(SendMessageW(
          g_plugin.hwndLibraryParent, WM_ML_IPC, found->second.node_id,
          ML_IPC_TREEITEM_GETHANDLE));
      if (!handle) handle = found->second.handle;
      if (handle) {
        SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
                     reinterpret_cast<WPARAM>(handle), ML_IPC_TREEITEM_SELECT);
      }
    }
  }

  g_albums_loaded = true;
  g_albums_loaded_at = std::chrono::steady_clock::now();
  if (action->complete) g_loading_albums.store(false);
  Log("[ml] albums ready count=%zu added=%zu renamed=%zu reorder=%d "
      "cached=%d complete=%d",
      g_album_nodes.size(), added, renamed, reorder ? 1 : 0,
      action->from_cache ? 1 : 0, action->complete ? 1 : 0);
}

void MaterializeAlbums() {
  if (g_albums_materialized) return;
  g_albums_materialized = true;
  if (g_album_placeholder_handle) {
    DeleteItem(g_album_placeholder_handle);
    g_album_placeholder_handle = nullptr;
  }
  UiAction action;
  action.type = UiAction::Type::AlbumsReady;
  action.albums = g_album_entries;
  action.from_cache = true;
  action.complete = g_albums_loaded;
  ApplyAlbums(&action);
  Log("[ml] albums materialized count=%zu", g_album_entries.size());
}

void ApplyPlaylists(UiAction* action) {
  if (!action) return;
  if (action->type == UiAction::Type::LikedIdsReady) {
    g_liked_ids.clear();
    for (long long id : action->ids) {
      if (id > 0) g_liked_ids.insert(id);
    }
    g_liked_ids_loaded = true;
    for (auto& entry : g_views) {
      ViewState* view = entry.second;
      if (view->list && !view->tracks.empty()) {
        InvalidateRect(view->list, nullptr, FALSE);
      }
    }
    Log("[ml] liked ids applied count=%zu", g_liked_ids.size());
    return;
  }
  if (action->type == UiAction::Type::LikedIdsFailed) {
    // 未登录 / 服务未就绪时不锁死，下次创建视图会重试。
    g_liked_ids_requested = false;
    Log("[ml] liked ids failed: %s", action->error.c_str());
    return;
  }
  if (action->type == UiAction::Type::LikeReady) {
    if (action->liked) {
      g_liked_ids.insert(action->track_id);
    } else {
      g_liked_ids.erase(action->track_id);
    }
    ViewState* view = FindView(action->item);
    if (view) {
      auto row = view->row_by_id.find(action->track_id);
      if (row != view->row_by_id.end()) {
        ListView_RedrawItems(view->list, row->second, row->second);
        UpdateWindow(view->list);
      }
      std::wstring name;
      for (const TrackEntry& track : view->tracks) {
        if (track.id == action->track_id) {
          name = track.name;
          break;
        }
      }
      std::wstring text = action->liked ? L"已收藏：" : L"已取消收藏：";
      text += name.empty() ? std::to_wstring(action->track_id) : name;
      if (view->status) SetWindowTextW(view->status, text.c_str());
      ShowToast(view, text);
    }
    Log("[ml] like applied item=%llu id=%lld liked=%d",
        static_cast<unsigned long long>(action->item), action->track_id,
        action->liked ? 1 : 0);
    return;
  }
  if (action->type == UiAction::Type::LikeFailed) {
    ViewState* view = FindView(action->item);
    if (view) {
      const std::wstring reason =
          action->error == "not logged in" ? L"未登录"
                                           : Utf8ToWide(action->error);
      const std::wstring text = L"收藏失败：" + reason;
      if (view->status) SetWindowTextW(view->status, text.c_str());
      ShowToast(view, text);
    }
    Log("[ml] like failed item=%llu id=%lld liked=%d error=%s",
        static_cast<unsigned long long>(action->item), action->track_id,
        action->liked ? 1 : 0, action->error.c_str());
    return;
  }
  if (action->type == UiAction::Type::PlaylistAddReady) {
    std::wstring list_name = std::to_wstring(action->playlist_id);
    auto found = g_playlist_nodes.find(action->playlist_id);
    if (found != g_playlist_nodes.end()) list_name = found->second.name;
    ViewState* view = FindView(action->item);
    const std::wstring added_text = L"已添加到「" + list_name + L"」";
    if (view) {
      if (view->status) SetWindowTextW(view->status, added_text.c_str());
      ShowToast(view, added_text);
    }
    // 歌单曲目数变了：强制刷新歌单树和该歌单的曲目快照。
    EnqueueJob(L"playlists|force");
    for (const auto& entry : g_playlist_ids) {
      if (entry.second == action->playlist_id) {
        RequestTracks(entry.first, true);
        break;
      }
    }
    Log("[ml] playlist add applied pid=%lld sid=%lld",
        action->playlist_id, action->track_id);
    return;
  }
  if (action->type == UiAction::Type::PlaylistAddFailed) {
    ViewState* view = FindView(action->item);
    if (view) {
      const std::wstring reason =
          action->error == "not logged in" ? L"未登录"
                                           : Utf8ToWide(action->error);
      const std::wstring text = L"添加到歌单失败：" + reason;
      if (view->status) SetWindowTextW(view->status, text.c_str());
      ShowToast(view, text);
    }
    Log("[ml] playlist add failed pid=%lld sid=%lld error=%s",
        action->playlist_id, action->track_id, action->error.c_str());
    return;
  }
  if (action->type == UiAction::Type::AlbumsReady) {
    ApplyAlbums(action);
    return;
  }
  if (action->type == UiAction::Type::AlbumsFailed) {
    g_loading_albums.store(false);
    static std::string last_album_error;
    if (action->error != last_album_error) {
      Log("[ml] albums load failed: %s", action->error.c_str());
      last_album_error = action->error;
    }
    return;
  }
  if (action->type == UiAction::Type::SearchReady) {
    ViewState* view = FindView(action->item);
    if (!view || !view->online_search ||
        view->search_serial != action->search_serial || view->detail_open) {
      return;
    }
    const bool append = action->offset > 0;
    const size_t received =
        action->kind == SearchKind::Song ? action->tracks.size()
                                         : action->entities.size();
    if (append) {
      const int expected_offset = SearchRequestOffset(view);
      if (!view->search_loading_more ||
          action->offset != expected_offset ||
          action->kind != view->search_kind) {
        view->search_loading_more = false;
        Log("[ml] search page stale item=%llu serial=%llu offset=%d "
            "expected=%d kind=%s",
            static_cast<unsigned long long>(action->item),
            static_cast<unsigned long long>(action->search_serial),
            action->offset, expected_offset,
            WideToUtf8(SearchKindName(action->kind)).c_str());
        return;
      }
      const int top_before = ListView_GetTopIndex(view->list);
      const int selected_before =
          ListView_GetNextItem(view->list, -1, LVNI_SELECTED);
      const int focused_before =
          ListView_GetNextItem(view->list, -1, LVNI_FOCUSED);
      const size_t before =
          action->kind == SearchKind::Song ? view->tracks.size()
                                           : view->entities.size();
      size_t added = 0;
      if (action->kind == SearchKind::Song) {
        added = MergeTracks(&view->tracks, std::move(action->tracks));
      } else {
        added =
            MergeEntities(&view->entities, std::move(action->entities));
      }
      const bool repairing = view->search_tail_repairing;
      view->search_loading_more = false;
      view->search_tail_repairing = false;
      view->search_more_error.clear();
      view->search_total = action->total;
      view->search_next_offset =
          action->offset + static_cast<int>(received);
      view->search_has_more =
          action->has_more && received > 0 &&
          (action->total <= 0 ||
           view->search_next_offset < action->total);
      view->loaded = true;
      view->loaded_at = std::chrono::steady_clock::now();
      FillView(view);
      const int count_after = static_cast<int>(VisibleCount(view));
      if (top_before >= 0 && top_before < count_after) {
        ListView_EnsureVisible(view->list, top_before, FALSE);
      }
      if (selected_before >= 0 && selected_before < count_after) {
        ListView_SetItemState(view->list, selected_before,
                              LVIS_SELECTED, LVIS_SELECTED);
      }
      if (focused_before >= 0 && focused_before < count_after) {
        ListView_SetItemState(view->list, focused_before, LVIS_FOCUSED,
                              LVIS_FOCUSED);
      }
      if (added > 0) {
        RequestCoversRange(
            view, before,
            std::min(VisibleCount(view), before + added));
      }
      RequestVisibleCovers(view);
      Log("[ml] search page item=%llu serial=%llu kind=%s offset=%d "
          "received=%zu added=%zu count=%zu total=%d more=%d repair=%d",
          static_cast<unsigned long long>(action->item),
          static_cast<unsigned long long>(action->search_serial),
          WideToUtf8(SearchKindName(view->search_kind)).c_str(),
          action->offset, received, added, before + added,
          view->search_total, view->search_has_more ? 1 : 0,
          repairing ? 1 : 0);
      if (repairing &&
          VisibleCount(view) <
              static_cast<size_t>(std::max(0, view->search_total))) {
        Log("[ml] search tail repair short item=%llu count=%zu total=%d",
            static_cast<unsigned long long>(view->item),
            VisibleCount(view), view->search_total);
      }
      MaybeLoadMore(view);
      return;
    }
    view->search_loading = false;
    view->search_loading_more = false;
    view->search_tail_repairing = false;
    view->search_tail_repair_done = false;
    view->search_more_error.clear();
    view->search_error.clear();
    view->online_query = action->query;
    view->search_total = action->total;
    view->search_kind = action->kind;
    view->search_next_offset =
        action->offset + static_cast<int>(received);
    view->search_has_more =
        action->has_more && received > 0 &&
        (action->total <= 0 ||
         view->search_next_offset < action->total);
    view->entities.clear();
    view->tracks.clear();
    size_t added = 0;
    if (action->kind == SearchKind::Song) {
      added = MergeTracks(&view->tracks, std::move(action->tracks));
    } else {
      added = MergeEntities(&view->entities, std::move(action->entities));
    }
    view->detail_open = false;
    view->loaded = true;
    view->loaded_at = std::chrono::steady_clock::now();
    view->cover_indices.clear();
    view->cover_requested.clear();
    if (view->covers) ImageList_RemoveAll(view->covers);
    FillView(view);
    ListView_SetItemState(view->list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (!view->visible_indices.empty()) {
      ListView_EnsureVisible(view->list, 0, FALSE);
    }
    RequestCovers(view);
    MaybeLoadMore(view);
    Log("[ml] search ready item=%llu serial=%llu kind=%s offset=%d "
        "received=%zu added=%zu count=%zu total=%d more=%d",
        static_cast<unsigned long long>(action->item),
        static_cast<unsigned long long>(action->search_serial),
        WideToUtf8(SearchKindName(view->search_kind)).c_str(),
        action->offset, received, added,
        view->search_kind == SearchKind::Song ? view->tracks.size()
                                              : view->entities.size(),
        view->search_total,
        view->search_has_more ? 1 : 0);
    return;
  }
  if (action->type == UiAction::Type::SearchFailed) {
    ViewState* view = FindView(action->item);
    if (!view || !view->online_search ||
        view->search_serial != action->search_serial || view->detail_open) {
      return;
    }
    if (action->offset > 0) {
      const bool repairing = view->search_tail_repairing;
      view->search_loading_more = false;
      view->search_tail_repairing = false;
      if (repairing) view->search_tail_repair_done = false;
      view->search_more_error = Utf8ToWide(action->error);
      view->search_retry_at =
          std::chrono::steady_clock::now() + std::chrono::seconds(5);
      UpdateOnlineSearchStatus(view);
      Log("[ml] search more failed item=%llu serial=%llu offset=%d "
          "repair=%d error=%s retry_s=5",
          static_cast<unsigned long long>(action->item),
          static_cast<unsigned long long>(action->search_serial),
          action->offset, repairing ? 1 : 0, action->error.c_str());
      return;
    }
    view->search_loading = false;
    view->search_error = Utf8ToWide(action->error);
    if (view->status) {
      const std::wstring text = L"搜索失败：" + view->search_error;
      SetWindowTextW(view->status, text.c_str());
    }
    Log("[ml] search failed item=%llu serial=%llu error=%s",
        static_cast<unsigned long long>(action->item),
        static_cast<unsigned long long>(action->search_serial),
        action->error.c_str());
    return;
  }
  if (action->type == UiAction::Type::TracksReady) {
    const auto ready_start = std::chrono::steady_clock::now();
    ViewState* view = FindView(action->item);
    if (!view) return;
    if (action->item == kLikedId && action->complete) {
      g_liked_ids.clear();
      for (const TrackEntry& track : action->tracks) {
        if (track.id > 0) g_liked_ids.insert(track.id);
      }
      g_liked_ids_loaded = true;
      Log("[ml] liked ids from tracks count=%zu", g_liked_ids.size());
    }
    const bool changed =
        !view->loaded || !SameTracks(view->tracks, action->tracks);
    view->loading = !action->complete;
    view->loaded = true;
    view->loaded_at = std::chrono::steady_clock::now();
    if (changed) {
      int top = ListView_GetTopIndex(view->list);
      int selected = ListView_GetNextItem(view->list, -1, LVNI_SELECTED);
      int page = ListView_GetCountPerPage(view->list);
      if (page <= 0) page = 12;
      long long selected_track_id = 0;
      long long top_track_id = 0;
      bool selected_was_visible = false;
      if (top >= 0 &&
          static_cast<size_t>(top) < view->visible_indices.size()) {
        const size_t old_index = TrackIndexAtRow(view, top);
        if (old_index < view->tracks.size()) {
          top_track_id = view->tracks[old_index].id;
        }
      }
      if (selected >= 0 &&
          static_cast<size_t>(selected) < view->visible_indices.size()) {
        const size_t old_index = TrackIndexAtRow(view, selected);
        if (old_index < view->tracks.size()) {
          selected_track_id = view->tracks[old_index].id;
        }
        selected_was_visible =
            top >= 0 && selected >= top && selected < top + page;
      }
      view->tracks = std::move(action->tracks);
      view->cover_indices.clear();
      view->cover_requested.clear();
      if (view->covers) ImageList_RemoveAll(view->covers);
      FillView(view);
      ListView_SetItemState(view->list, -1, 0,
                            LVIS_SELECTED | LVIS_FOCUSED);
      int selected_row = -1;
      int top_row = -1;
      if (selected_track_id > 0) {
        auto found = view->row_by_id.find(selected_track_id);
        if (found != view->row_by_id.end()) {
          selected_row = found->second;
          ListView_SetItemState(view->list, selected_row,
                                LVIS_SELECTED | LVIS_FOCUSED,
                                LVIS_SELECTED | LVIS_FOCUSED);
        }
      }
      if (top_track_id > 0) {
        auto found = view->row_by_id.find(top_track_id);
        if (found != view->row_by_id.end()) top_row = found->second;
      }
      if (top_row < 0 && top > 0 && !view->visible_indices.empty()) {
        top_row =
            std::min(top, static_cast<int>(view->visible_indices.size()) - 1);
      }
      if (top_row >= 0) {
        ListView_EnsureVisible(view->list, top_row, FALSE);
      }
      if (selected_row >= 0 && selected_was_visible) {
        ListView_EnsureVisible(view->list, selected_row, FALSE);
      }
      if (selected_track_id > 0 || top_track_id > 0) {
        Log("[ml] tracks preserve item=%llu top_row=%d selected_row=%d "
            "top_id=%lld selected_id=%lld selected_visible=%d",
            static_cast<unsigned long long>(action->item), top_row,
            selected_row, top_track_id, selected_track_id,
            selected_was_visible ? 1 : 0);
      }
      RequestCovers(view);
    }
    Log("[ml] tracks ready item=%llu count=%zu changed=%d cached=%d complete=%d ms=%.1f",
        static_cast<unsigned long long>(action->item), view->tracks.size(),
        changed ? 1 : 0, action->from_cache ? 1 : 0,
        action->complete ? 1 : 0, MsSince(ready_start));
    return;
  }
  if (action->type == UiAction::Type::CoverReady) {
    if (action->item == 0) {
      // Current-track preheat finished: ask the native Album Art object to
      // re-query so a first-play cache miss is replaced without a track change.
      if (g_plugin.hwndWinampParent) {
        auto* filename = reinterpret_cast<const wchar_t*>(
            SendMessageW(g_plugin.hwndWinampParent, WM_WA_IPC, 0,
                         IPC_GET_PLAYING_FILENAME));
        if (filename) necloud_ml::NotifyAlbumArtUpdated(filename);
      }
      return;
    }
    ViewState* view = FindView(action->item);
    if (!view || !view->covers || action->track_id <= 0 ||
        action->thumb.empty()) {
      return;
    }
    int index = AddCoverThumb(view, action->thumb_w, action->thumb_h,
                              action->thumb);
    if (index < 0) return;
    if (action->thumb_w == kCoverSize && action->thumb_h == kCoverSize) {
      std::lock_guard<std::mutex> lock(g_thumb_mutex);
      if (g_thumb_cache.size() >= kMaxThumbCache) g_thumb_cache.clear();
      g_thumb_cache[action->track_id] = action->thumb;
    }
    view->cover_indices[action->track_id] = index;
    int row_index = -1;
    auto row = view->row_by_id.find(action->track_id);
    if (row != view->row_by_id.end()) {
      row_index = row->second;
    } else {
      // 兜底：实体列表行号可能按 cover key 或 id 存，逐一比对可见行。
      const bool entity_mode = view->online_search &&
                               view->search_kind != SearchKind::Song &&
                               !view->detail_open;
      for (size_t r = 0; r < view->visible_indices.size(); ++r) {
        const size_t idx = view->visible_indices[r];
        long long key = 0;
        if (entity_mode && idx < view->entities.size()) {
          key = EntityCoverKey(view->search_kind, view->entities[idx].id);
        } else if (idx < view->tracks.size()) {
          key = view->tracks[idx].id;
        }
        if (key == action->track_id) {
          row_index = static_cast<int>(r);
          break;
        }
      }
    }
    if (row_index >= 0) {
      ListView_RedrawItems(view->list, row_index, row_index);
      UpdateWindow(view->list);
    } else {
      Log("[ml] cover row missing item=%llu key=%lld rows=%zu kind=%s",
          static_cast<unsigned long long>(action->item),
          static_cast<long long>(action->track_id),
          view->visible_indices.size(),
          WideToUtf8(SearchKindName(view->search_kind)).c_str());
    }
    return;
  }
  if (action->type == UiAction::Type::PlaylistsFailed) {
    if (action->item) {
      ViewState* view = FindView(action->item);
      if (view) view->loading = false;
    } else {
      g_loading_playlists.store(false);
    }
    static std::string last_error;
    if (action->error != last_error) {
      Log("[ml] playlists load failed: %s", action->error.c_str());
      last_error = action->error;
    }
    return;
  }
  if (action->type == UiAction::Type::PlayStreams) {
    if (action->fm && action->append) {
      if (!g_fm_state.active ||
          action->fm_generation != g_fm_state.generation) {
        Log("[fm] stale batch ignored gen=%llu active=%d",
            static_cast<unsigned long long>(action->fm_generation),
            g_fm_state.active ? 1 : 0);
        return;
      }
      if (action->streams.empty()) {
        g_fm_state.fetching = false;
        g_fm_state.retry_after = GetTickCount64() + 5000;
        LogWarn("[fm] next batch empty, retry in 5s");
      } else {
        AppendFmStreams(action->streams);
        g_fm_state.fetching = false;
      }
      return;
    }
    if (action->fm && !g_fm_start_pending) {
      Log("[fm] stale initial playlist ignored");
      return;
    }
    if (action->fm) g_fm_start_pending = false;
    if (!action->streams.empty() && g_plugin.hwndLibraryParent) {
      if (action->fm) {
        BeginFmSession();
        g_fm_queue.clear();
        for (const StreamEntry& stream : action->streams) {
          TrackEntry track = TrackFromStream(stream);
          if (track.name.empty()) {
            track.name = track.id > 0
                             ? L"歌曲 " + std::to_wstring(track.id)
                             : L"未知曲目";
          }
          g_fm_queue.push_back(std::move(track));
        }
      }
      std::vector<itemRecordW> records(action->streams.size());
      std::vector<std::wstring> urls;
      std::vector<std::wstring> titles;
      std::vector<std::wstring> artists;
      urls.reserve(action->streams.size());
      titles.reserve(action->streams.size());
      artists.reserve(action->streams.size());
      for (size_t i = 0; i < action->streams.size(); ++i) {
        const StreamEntry& stream = action->streams[i];
        urls.push_back(stream.url);
        titles.push_back(stream.title);
        artists.push_back(stream.artist);
        records[i].filename = urls.back().data();
        records[i].title = titles.back().data();
        records[i].artist = artists.back().data();
        // itemRecordW.length 与 M3U EXTINF 一样是秒（乘 1000 会显示成毫秒）。
        records[i].length = stream.duration > 0 ? stream.duration : -1;
        records[i].bitrate = 320;
        records[i].type = 0;
      }
      itemRecordListW list = {};
      list.Items = records.data();
      list.Size = static_cast<int>(records.size());
      list.Alloc = static_cast<int>(records.size());
      mlSendToWinampStruct send = {};
      send.type = ML_TYPE_ITEMRECORDLISTW;
      send.data = &list;
      send.enqueue = 2;
      INT_PTR result = SendMessageW(
          g_plugin.hwndLibraryParent, WM_ML_IPC,
          reinterpret_cast<WPARAM>(&send), ML_IPC_SENDTOWINAMP);
      Log("[ml] send %zu streams result=%lld",
          action->streams.size(), static_cast<long long>(result));
      if (action->fm) {
        // shuffle 打开时 Winamp 可能从随机项开始；FM 固定从首批第 1 首起播。
        PostMessageW(g_plugin.hwndWinampParent, WM_WA_IPC, 0,
                     IPC_SETPLAYLISTPOS);
        PostMessageW(g_plugin.hwndWinampParent, WM_COMMAND,
                     MAKEWPARAM(kWinampPlayCommand, 0), 0);
        g_fm_state.grace_until = GetTickCount64() + 3000;
        g_fm_state.cached_pos = 0;
        g_fm_state.cached_len = static_cast<int>(action->streams.size());
        g_fm_state.cached_fm = true;
        Log("[fm] initial playlist loaded streams=%zu", action->streams.size());
        SyncFmView(true);
        for (const StreamEntry& stream : action->streams) {
          long long id = 0;
          if (StreamSongId(stream.url.c_str(), &id)) {
            Log("[fm] initial id=%lld", id);
          }
        }
      }
    } else if (action->fm) {
      LogWarn("[fm] initial playlist empty");
    }
    return;
  }

  // 分成「我创建的歌单」与「我收藏的歌单」两组，组内保持云端顺序。
  std::vector<const PlaylistEntry*> created;
  std::vector<const PlaylistEntry*> subscribed;
  created.reserve(action->playlists.size());
  subscribed.reserve(action->playlists.size());
  for (const PlaylistEntry& entry : action->playlists) {
    if (entry.id <= 0 || entry.name.empty() || entry.special_type == 5) {
      continue;
    }
    (entry.subscribed ? subscribed : created).push_back(&entry);
  }
  std::vector<const PlaylistEntry*> wanted;
  wanted.reserve(created.size() + subscribed.size());
  wanted.insert(wanted.end(), created.begin(), created.end());
  wanted.insert(wanted.end(), subscribed.begin(), subscribed.end());

  // 1) 云端已删除的歌单：删掉对应节点。
  for (auto it = g_playlist_nodes.begin(); it != g_playlist_nodes.end();) {
    bool keep = false;
    for (const PlaylistEntry* entry : wanted) {
      if (entry->id == it->first) {
        keep = true;
        break;
      }
    }
    if (keep) {
      ++it;
      continue;
    }
    Log("[ml] playlist removed id=%lld name=%s", it->first,
        WideToUtf8(it->second.name).c_str());
    DestroyView(it->second.node_id);
    DeleteItem(it->second.handle);
    g_playlist_ids.erase(it->second.node_id);
    it = g_playlist_nodes.erase(it);
  }

  // 2) 顺序变化才重建子树；仅新增/改名/删除时原地更新，保住选中与展开状态。
  std::vector<long long> incoming;
  incoming.reserve(wanted.size());
  for (const PlaylistEntry* entry : wanted) incoming.push_back(entry->id);

  std::vector<long long> surviving_order;
  for (long long id : g_playlist_order) {
    if (g_playlist_nodes.find(id) != g_playlist_nodes.end()) {
      surviving_order.push_back(id);
    }
  }
  std::vector<long long> incoming_surviving;
  for (long long id : incoming) {
    if (g_playlist_nodes.find(id) != g_playlist_nodes.end()) {
      incoming_surviving.push_back(id);
    }
  }
  const bool reorder = surviving_order != incoming_surviving;

  long long selected_playlist = 0;
  {
    auto found = g_playlist_ids.find(g_selected_id);
    if (found != g_playlist_ids.end()) selected_playlist = found->second;
  }

  if (reorder) {
    Log("[ml] playlist order changed, rebuilding subtree");
    ClearPlaylistChildren();
  }

  size_t added = 0;
  size_t renamed = 0;
  for (const PlaylistEntry* entry : wanted) {
    const UINT_PTR parent_id =
        entry->subscribed ? kSubscribedPlaylistsId : kCreatedPlaylistsId;
    auto found = g_playlist_nodes.find(entry->id);
    if (found != g_playlist_nodes.end()) {
      // 收藏 / 取消收藏会改变所属分组，节点需要换父节点，直接重建。
      if (found->second.subscribed != entry->subscribed) {
        DestroyView(found->second.node_id);
        DeleteItem(found->second.handle);
        g_playlist_ids.erase(found->second.node_id);
        g_playlist_nodes.erase(found);
        found = g_playlist_nodes.end();
      }
    }
    if (found != g_playlist_nodes.end()) {
      if (found->second.name != entry->name) {
        SetItemTitle(found->second.handle, entry->name);
        found->second.name = entry->name;
        ++renamed;
      }
      found->second.track_count = entry->track_count;
      continue;
    }
    UINT_PTR node_id = AllocNodeId(entry->id);
    HANDLE handle = AddItem(parent_id, node_id, entry->name, false);
    if (!handle) continue;
    PlaylistNode node;
    node.handle = handle;
    node.node_id = node_id;
    node.name = entry->name;
    node.track_count = entry->track_count;
    node.subscribed = entry->subscribed;
    g_playlist_ids[node_id] = entry->id;
    g_playlist_nodes[entry->id] = std::move(node);
    ++added;
  }

  g_playlist_order.clear();
  for (long long id : incoming) {
    if (g_playlist_nodes.find(id) != g_playlist_nodes.end()) {
      g_playlist_order.push_back(id);
    }
  }

  if (created.empty()) {
    if (!g_empty_handle) {
      g_empty_handle =
          AddItem(kCreatedPlaylistsId, kEmptyId, L"（暂无歌单）", false);
    }
  } else if (g_empty_handle) {
    DeleteItem(g_empty_handle);
    g_empty_handle = nullptr;
  }
  if (subscribed.empty()) {
    if (!g_empty_subscribed_handle) {
      g_empty_subscribed_handle = AddItem(kSubscribedPlaylistsId,
                                          kEmptySubscribedId,
                                          L"（暂无收藏歌单）", false);
    }
  } else if (g_empty_subscribed_handle) {
    DeleteItem(g_empty_subscribed_handle);
    g_empty_subscribed_handle = nullptr;
  }

  // 重建后按稳定节点 ID 找回原选中项。
  if (reorder && selected_playlist != 0) {
    auto found = g_playlist_nodes.find(selected_playlist);
    if (found != g_playlist_nodes.end()) {
      HANDLE handle = reinterpret_cast<HANDLE>(SendMessageW(
          g_plugin.hwndLibraryParent, WM_ML_IPC, found->second.node_id,
          ML_IPC_TREEITEM_GETHANDLE));
      if (!handle) handle = found->second.handle;
      if (handle) {
        SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
                     reinterpret_cast<WPARAM>(handle), ML_IPC_TREEITEM_SELECT);
      }
    }
  }

  g_playlists_loaded = true;
  g_playlists_loaded_at = std::chrono::steady_clock::now();
  if (action->complete) g_loading_playlists.store(false);
  Log("[ml] playlists ready count=%zu created=%zu subscribed=%zu added=%zu "
      "renamed=%zu reorder=%d cached=%d complete=%d",
      g_playlist_nodes.size(), created.size(), subscribed.size(), added,
      renamed, reorder ? 1 : 0, action->from_cache ? 1 : 0,
      action->complete ? 1 : 0);
}

void EnqueueJob(std::wstring job) {
  {
    std::lock_guard<std::mutex> lock(g_jobs_mutex);
    if (job.rfind(L"cover|", 0) == 0) {
      if (g_cover_jobs.size() >= kMaxCoverJobs) return;
      g_cover_jobs.push_back(std::move(job));
    } else {
      g_jobs.push_back(std::move(job));
    }
  }
  g_jobs_cv.notify_one();
}

int IpcGetInt(HWND winamp, LPARAM command) {
  DWORD_PTR result = 0;
  if (!winamp ||
      !SendMessageTimeoutW(winamp, WM_WA_IPC, 0, command, SMTO_ABORTIFHUNG,
                           250, &result)) {
    return -1;
  }
  return static_cast<int>(result);
}

void ParseM3uStreams(const std::string& body,
                     std::vector<StreamEntry>* streams) {
  if (!streams) return;
  streams->clear();
  size_t start = 0;
  std::wstring pending_title;
  std::wstring pending_album;
  std::wstring pending_cover;
  long long pending_album_id = 0;
  int pending_duration = -1;
  while (start < body.size()) {
    size_t end = body.find('\n', start);
    std::string line =
        body.substr(start, end == std::string::npos ? std::string::npos
                                                    : end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("#NECLOUD-META:", 0) == 0) {
      const std::string meta = line.substr(14);
      size_t first = meta.find('\t');
      size_t second =
          first == std::string::npos ? std::string::npos
                                     : meta.find('\t', first + 1);
      if (first != std::string::npos && second != std::string::npos) {
        pending_album_id = std::atoll(meta.substr(0, first).c_str());
        pending_album = Utf8ToWide(meta.substr(first + 1, second - first - 1));
        pending_cover = Utf8ToWide(meta.substr(second + 1));
      }
    } else if (line.rfind("#EXTINF:", 0) == 0) {
      size_t comma = line.find(',');
      if (comma != std::string::npos) {
        pending_duration = std::atoi(line.substr(7, comma - 7).c_str());
        pending_title = Utf8ToWide(line.substr(comma + 1));
      }
    } else if (line.rfind("http://", 0) == 0 ||
               line.rfind("https://", 0) == 0) {
      StreamEntry entry;
      entry.url = Utf8ToWide(line);
      // 缺 EXTINF 时不要把 URL 当标题，否则播放列表里会出现一长串地址。
      const std::wstring full_title =
          pending_title.empty() ? L"未知曲目" : pending_title;
      entry.title = full_title;
      entry.duration = pending_duration;
      entry.album = pending_album;
      entry.cover_url = pending_cover;
      entry.album_id = pending_album_id;
      size_t split = full_title.find(L" - ");
      if (split != std::wstring::npos && split > 0 &&
          split + 3 < full_title.size()) {
        entry.artist = full_title.substr(0, split);
        entry.title = full_title.substr(split + 3);
      }
      streams->push_back(std::move(entry));
      pending_title.clear();
      pending_album.clear();
      pending_cover.clear();
      pending_album_id = 0;
      pending_duration = -1;
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
}

uint64_t g_fm_generation_counter = 1;

void BeginFmSession() {
  if (g_fm_state.active) StopFmSession(true);
  FmState next;
  next.active = true;
  next.generation = g_fm_generation_counter++;
  next.grace_until = GetTickCount64() + 3000;
  g_fm_state = next;
  g_fm_start_pending = false;
  Log("[fm] session start gen=%llu",
      static_cast<unsigned long long>(g_fm_state.generation));
}

void StopFmSession(bool restore) {
  const bool was_active = g_fm_state.active;
  g_fm_start_pending = false;
  if (!was_active) return;
  Log("[fm] session stop gen=%llu appended=%zu batches=%d restore=%d",
      static_cast<unsigned long long>(g_fm_state.generation),
      g_fm_state.appended, g_fm_state.batches, restore ? 1 : 0);
  g_fm_state = FmState{};
}

void AppendFmStreams(const std::vector<StreamEntry>& streams) {
  if (!g_fm_state.active || streams.empty()) return;
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  size_t added = 0;
  for (const StreamEntry& stream : streams) {
    if (stream.url.empty()) continue;
    std::wstring display = stream.title;
    if (!stream.artist.empty()) {
      display = display.empty() ? stream.artist
                                : stream.artist + L" - " + display;
    }
    // 这里刻意不把 URL 当标题：Winamp 播放列表里会直接显示一串地址。
    if (display.empty()) {
      long long fallback_id = 0;
      StreamSongId(stream.url.c_str(), &fallback_id);
      display = fallback_id > 0 ? L"歌曲 " + std::to_wstring(fallback_id)
                                : L"未知曲目";
    }
    enqueueFileWithMetaStructW item = {};
    item.filename = stream.url.c_str();
    item.title = display.c_str();
    // enqueueFileWithMetaStructW.length 的单位是秒（itemRecordW 才是毫秒）。
    item.length = stream.duration > 0 ? stream.duration : -1;
    SendMessageW(winamp, WM_WA_IPC, reinterpret_cast<WPARAM>(&item),
                 IPC_ENQUEUEFILEW);
    long long id = 0;
    if (StreamSongId(stream.url.c_str(), &id)) {
      Log("[fm] append id=%lld dur=%d title=%s", id, stream.duration,
          WideToUtf8(display).c_str());
      TrackEntry track = TrackFromStream(stream);
      if (track.name.empty()) track.name = display;
      g_fm_queue.push_back(std::move(track));
    }
    ++added;
  }
  g_fm_state.appended += added;
  g_fm_state.batches++;
  g_fm_state.cached_len += static_cast<int>(added);
  SyncFmView(false);
  Log("[fm] appended=%zu total=%zu batches=%d", added,
      g_fm_state.appended, g_fm_state.batches);
}

void FmTick() {
  if (!g_fm_state.active || g_fm_start_pending) return;
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) {
    StopFmSession(false);
    return;
  }
  const ULONGLONG now = GetTickCount64();
  if (now < g_fm_state.grace_until) return;
  const int length = IpcGetInt(winamp, IPC_GETLISTLENGTH);
  const int pos = IpcGetInt(winamp, IPC_GETLISTPOS);
  if (length < 0 || pos < 0) return;
  g_fm_state.cached_pos = pos;
  g_fm_state.cached_len = length;
  if (length <= 0) {
    if (++g_fm_state.empty_ticks >= 10) {
      Log("[fm] playlist empty, stop");
      StopFmSession(true);
    }
    return;
  }
  g_fm_state.empty_ticks = 0;

  DWORD_PTR file_ptr = 0;
  if (!SendMessageTimeoutW(winamp, WM_WA_IPC, static_cast<WPARAM>(pos),
                           IPC_GETPLAYLISTFILEW, SMTO_ABORTIFHUNG, 250,
                           &file_ptr) ||
      !file_ptr) {
    if (++g_fm_state.foreign_ticks >= 6) {
      Log("[fm] playing file unknown, stop");
      StopFmSession(true);
    }
    return;
  }
  const wchar_t* file = reinterpret_cast<const wchar_t*>(file_ptr);
  if (!file || !wcsstr(file, L"fm=1")) {
    g_fm_state.cached_fm = false;
    if (++g_fm_state.foreign_ticks >= 6) {
      Log("[fm] foreign playlist detected, stop");
      StopFmSession(true);
    }
    return;
  }
  g_fm_state.cached_fm = true;
  g_fm_state.foreign_ticks = 0;
  if (g_fm_state.fetching || now < g_fm_state.retry_after) return;
  if (length - pos <= kFmLeadTracks) {
    g_fm_state.fetching = true;
    const uint64_t generation = g_fm_state.generation;
    EnqueueJob(L"fm_next|" + std::to_wstring(generation) + L"|" +
               std::to_wstring(kFmNextTracks));
    Log("[fm] tail pos=%d len=%d request=%d gen=%llu", pos, length,
        kFmNextTracks, static_cast<unsigned long long>(generation));
  }
}

LRESULT CALLBACK WinampSubclassProc(HWND hwnd, UINT message, WPARAM wparam,
                                    LPARAM lparam, UINT_PTR subclass_id,
                                    DWORD_PTR ref_data) {
  if (message == WM_COMMAND && LOWORD(wparam) == necloud_ml::kLyricMenuCommand) {
    necloud_ml::ToggleLyricWindow();
    return 0;
  }
  try {
    if (message == WM_WA_IPC && lparam == IPC_SKIN_CHANGED) {
      necloud_ml::NotifySkinChanged();
    }
    if (message == WM_WA_IPC && g_fm_state.active && g_fm_state.cached_fm) {
      if (lparam == IPC_SETPLAYLISTPOS) {
        g_fm_state.cached_pos = static_cast<int>(wparam);
        return DefSubclassProc(hwnd, message, wparam, lparam);
      }
      if (lparam == IPC_GET_NEXT_PLITEM) {
        const int length = g_fm_state.cached_len;
        const int pos = g_fm_state.cached_pos;
        Log("[fm] ipc next pos=%d len=%d", pos, length);
        if (length > 0 && pos >= 0 && pos + 1 < length) return pos + 1;
        return -1;
      }
      if (lparam == IPC_GET_PREVIOUS_PLITEM) {
        const int pos = g_fm_state.cached_pos;
        Log("[fm] ipc prev pos=%d", pos);
        return pos > 0 ? pos - 1 : -1;
      }
    }
    // Winamp 自身的 637 返回值会被主窗口 IPC 处理覆盖，外部查询恒为 -1。
    // 因此在 FM 会话内直接接管“上一首”按钮，按播放列表顺序回退。
    if (message == WM_COMMAND && g_fm_state.active && g_fm_state.cached_fm &&
        LOWORD(wparam) == kWinampPrevCommand) {
      const int pos = g_fm_state.cached_pos;
      if (pos > 0) {
        g_fm_state.cached_pos = pos - 1;
        PostMessageW(hwnd, WM_WA_IPC, static_cast<WPARAM>(pos - 1),
                     IPC_SETPLAYLISTPOS);
        PostMessageW(hwnd, WM_COMMAND,
                     MAKEWPARAM(kWinampPlayCommand, 0), 0);
        Log("[fm] prev command pos=%d -> %d", pos, pos - 1);
        return 0;
      }
    }
  } catch (const std::exception& e) {
    LogError("[fault] winamp subclass: %s", e.what());
  } catch (...) {
    LogError("[fault] winamp subclass: unknown");
  }
  return DefSubclassProc(hwnd, message, wparam, lparam);
}

// gen_jumpex 等插件也会 subclass 主窗口并吞掉 637 的返回值。
// 重新注册一次可让本插件位于 subclass 链最外层，保证 FM 顺序上一首生效。
void ReinstallWinampSubclass() {
  HWND winamp = g_plugin.hwndWinampParent;
  if (!winamp) return;
  if (g_winamp_subclassed) {
    RemoveWindowSubclass(winamp, WinampSubclassProc, kWinampSubclassId);
    g_winamp_subclassed = false;
  }
  g_winamp_subclassed =
      SetWindowSubclass(winamp, WinampSubclassProc, kWinampSubclassId, 0);
  Log("[fm] winamp subclass reinstalled=%d",
      g_winamp_subclassed ? 1 : 0);
}

UiAction* ParsePlaylistsBody(const std::string& body, bool from_cache) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  cJSON* ok =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
  cJSON* playlists =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "playlists") : nullptr;
  if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok) ||
      !cJSON_IsArray(playlists)) {
    if (parsed) cJSON_Delete(parsed);
    return nullptr;
  }
  auto* action = new UiAction();
  action->type = UiAction::Type::PlaylistsReady;
  action->from_cache = from_cache;
  cJSON* item = nullptr;
  cJSON_ArrayForEach(item, playlists) {
    if (!cJSON_IsObject(item)) continue;
    PlaylistEntry entry;
    cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
    cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
    cJSON* count = cJSON_GetObjectItemCaseSensitive(item, "trackCount");
    cJSON* special = cJSON_GetObjectItemCaseSensitive(item, "specialType");
    cJSON* subscribed = cJSON_GetObjectItemCaseSensitive(item, "subscribed");
    if (cJSON_IsNumber(id)) {
      entry.id = static_cast<long long>(id->valuedouble);
    }
    if (cJSON_IsString(name) && name->valuestring) {
      entry.name = Utf8ToWide(name->valuestring);
    }
    if (cJSON_IsNumber(count)) {
      entry.track_count = static_cast<int>(count->valuedouble);
    }
    if (cJSON_IsNumber(special)) {
      entry.special_type = static_cast<int>(special->valuedouble);
    }
    if (cJSON_IsBool(subscribed)) {
      entry.subscribed = cJSON_IsTrue(subscribed) != 0;
    }
    if (entry.id > 0 && !entry.name.empty()) {
      action->playlists.push_back(std::move(entry));
    }
  }
  cJSON_Delete(parsed);
  return action;
}

UiAction* ParseAlbumsBody(const std::string& body, bool from_cache) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  cJSON* ok =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
  cJSON* albums =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "albums") : nullptr;
  if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok) ||
      !cJSON_IsArray(albums)) {
    if (parsed) cJSON_Delete(parsed);
    return nullptr;
  }
  auto* action = new UiAction();
  action->type = UiAction::Type::AlbumsReady;
  action->from_cache = from_cache;
  cJSON* item = nullptr;
  cJSON_ArrayForEach(item, albums) {
    if (!cJSON_IsObject(item)) continue;
    AlbumEntry entry;
    cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
    cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
    cJSON* artist = cJSON_GetObjectItemCaseSensitive(item, "artist");
    cJSON* cover = cJSON_GetObjectItemCaseSensitive(item, "cover");
    cJSON* size = cJSON_GetObjectItemCaseSensitive(item, "size");
    if (cJSON_IsNumber(id)) {
      entry.id = static_cast<long long>(id->valuedouble);
    }
    if (cJSON_IsString(name) && name->valuestring) {
      entry.name = Utf8ToWide(name->valuestring);
    }
    if (cJSON_IsString(artist) && artist->valuestring) {
      entry.artist = Utf8ToWide(artist->valuestring);
    }
    if (cJSON_IsString(cover) && cover->valuestring) {
      entry.cover_url = Utf8ToWide(cover->valuestring);
    }
    if (cJSON_IsNumber(size)) {
      entry.size = static_cast<int>(size->valuedouble);
    }
    if (entry.id > 0 && !entry.name.empty()) {
      action->albums.push_back(std::move(entry));
    }
  }
  cJSON_Delete(parsed);
  return action;
}

UiAction* ParseTracksBody(const std::string& body, UINT_PTR item,
                          bool from_cache) {
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  cJSON* ok =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
  cJSON* tracks =
      parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "tracks") : nullptr;
  if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok) || !cJSON_IsArray(tracks)) {
    if (parsed) cJSON_Delete(parsed);
    return nullptr;
  }
  auto* action = new UiAction();
  action->type = UiAction::Type::TracksReady;
  action->item = item;
  action->from_cache = from_cache;
  cJSON* total = cJSON_GetObjectItemCaseSensitive(parsed, "total");
  cJSON* offset = cJSON_GetObjectItemCaseSensitive(parsed, "offset");
  cJSON* has_more = cJSON_GetObjectItemCaseSensitive(parsed, "hasMore");
  if (cJSON_IsNumber(total)) {
    action->total = static_cast<int>(total->valuedouble);
  }
  if (cJSON_IsNumber(offset)) {
    action->offset = static_cast<int>(offset->valuedouble);
  }
  action->has_more = cJSON_IsBool(has_more) && cJSON_IsTrue(has_more);
  cJSON* entry = nullptr;
  cJSON_ArrayForEach(entry, tracks) {
    if (!cJSON_IsObject(entry)) continue;
    TrackEntry track;
    cJSON* id = cJSON_GetObjectItemCaseSensitive(entry, "id");
    cJSON* name = cJSON_GetObjectItemCaseSensitive(entry, "name");
    cJSON* artist = cJSON_GetObjectItemCaseSensitive(entry, "artist");
    cJSON* album = cJSON_GetObjectItemCaseSensitive(entry, "album");
    cJSON* cover = cJSON_GetObjectItemCaseSensitive(entry, "cover");
    cJSON* duration = cJSON_GetObjectItemCaseSensitive(entry, "duration");
    if (cJSON_IsNumber(id)) {
      track.id = static_cast<long long>(id->valuedouble);
    }
    if (cJSON_IsString(name) && name->valuestring) {
      track.name = Utf8ToWide(name->valuestring);
    }
    if (cJSON_IsString(artist) && artist->valuestring) {
      track.artist = Utf8ToWide(artist->valuestring);
    }
    if (cJSON_IsString(album) && album->valuestring) {
      track.album = Utf8ToWide(album->valuestring);
    }
    if (cJSON_IsString(cover) && cover->valuestring) {
      track.cover_url = Utf8ToWide(cover->valuestring);
    }
    if (cJSON_IsNumber(duration)) {
      track.duration = static_cast<int>(duration->valuedouble);
    }
    // 标题为空时 Winamp 会退回显示文件名/URL，这里先兜底。
    if (track.name.empty()) {
      track.name = L"歌曲 " + std::to_wstring(track.id);
    }
    if (track.id > 0) action->tracks.push_back(std::move(track));
  }
  cJSON_Delete(parsed);
  return action;
}

UiAction* ParseSearchBody(const std::string& body, UINT_PTR item,
                          SearchKind kind, bool from_cache) {
  if (kind == SearchKind::Song) {
    UiAction* action = ParseTracksBody(body, item, from_cache);
    if (action) {
      action->type = UiAction::Type::SearchReady;
      action->kind = kind;
    }
    return action;
  }
  cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
  if (!parsed) return nullptr;
  cJSON* ok = cJSON_GetObjectItemCaseSensitive(parsed, "ok");
  const char* array_name =
      kind == SearchKind::Album ? "albums" : "playlists";
  cJSON* array = cJSON_GetObjectItemCaseSensitive(parsed, array_name);
  if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok) || !cJSON_IsArray(array)) {
    cJSON_Delete(parsed);
    return nullptr;
  }
  auto* action = new UiAction();
  action->type = UiAction::Type::SearchReady;
  action->item = item;
  action->from_cache = from_cache;
  action->kind = kind;
  cJSON* total = cJSON_GetObjectItemCaseSensitive(parsed, "total");
  cJSON* offset = cJSON_GetObjectItemCaseSensitive(parsed, "offset");
  cJSON* has_more = cJSON_GetObjectItemCaseSensitive(parsed, "hasMore");
  if (cJSON_IsNumber(total)) {
    action->total = static_cast<int>(total->valuedouble);
  }
  if (cJSON_IsNumber(offset)) {
    action->offset = static_cast<int>(offset->valuedouble);
  }
  action->has_more = cJSON_IsBool(has_more) && cJSON_IsTrue(has_more);
  cJSON* entry = nullptr;
  cJSON_ArrayForEach(entry, array) {
    if (!cJSON_IsObject(entry)) continue;
    SearchEntity entity;
    cJSON* id = cJSON_GetObjectItemCaseSensitive(entry, "id");
    cJSON* name = cJSON_GetObjectItemCaseSensitive(entry, "name");
    cJSON* cover = cJSON_GetObjectItemCaseSensitive(entry, "cover");
    if (cJSON_IsNumber(id)) {
      entity.id = static_cast<long long>(id->valuedouble);
    }
    if (cJSON_IsString(name) && name->valuestring) {
      entity.title = Utf8ToWide(name->valuestring);
    }
    if (cJSON_IsString(cover) && cover->valuestring) {
      entity.cover_url = Utf8ToWide(cover->valuestring);
    }
    if (kind == SearchKind::Album) {
      cJSON* artist = cJSON_GetObjectItemCaseSensitive(entry, "artist");
      cJSON* size = cJSON_GetObjectItemCaseSensitive(entry, "size");
      if (cJSON_IsString(artist) && artist->valuestring) {
        entity.sub = Utf8ToWide(artist->valuestring);
      }
      if (cJSON_IsNumber(size) && size->valuedouble > 0) {
        entity.meta = std::to_wstring(static_cast<int>(size->valuedouble)) +
                      L" 首";
      }
    } else {
      cJSON* creator = cJSON_GetObjectItemCaseSensitive(entry, "creator");
      cJSON* count = cJSON_GetObjectItemCaseSensitive(entry, "trackCount");
      if (cJSON_IsString(creator) && creator->valuestring) {
        entity.sub = Utf8ToWide(creator->valuestring);
      }
      if (cJSON_IsNumber(count) && count->valuedouble > 0) {
        entity.meta = std::to_wstring(static_cast<int>(count->valuedouble)) +
                      L" 首";
      }
    }
    if (entity.id > 0) action->entities.push_back(std::move(entity));
  }
  cJSON_Delete(parsed);
  return action;
}

std::wstring SearchCacheKey(const std::wstring& query, SearchKind kind,
                            int offset, int limit) {
  return FoldSearchText(TrimSearchQuery(query)) + L"|" +
         std::to_wstring(static_cast<int>(kind)) + L"|" +
         std::to_wstring(offset) + L"|" + std::to_wstring(limit);
}

bool LookupSearchCache(const std::wstring& key, UiAction* action) {
  auto found = g_search_cache.find(key);
  if (found == g_search_cache.end()) return false;
  const auto now = std::chrono::steady_clock::now();
  if (now - found->second.stored_at >
      std::chrono::seconds(kSearchCacheTtlSeconds)) {
    g_search_cache.erase(found);
    return false;
  }
  found->second.last_used = ++g_search_cache_tick;
  action->tracks = found->second.tracks;
  action->entities = found->second.entities;
  action->kind = found->second.kind;
  action->total = found->second.total;
  action->has_more = found->second.has_more;
  action->from_cache = true;
  return true;
}

void StoreSearchCache(const std::wstring& key, const UiAction& action) {
  const auto now = std::chrono::steady_clock::now();
  for (auto it = g_search_cache.begin(); it != g_search_cache.end();) {
    if (now - it->second.stored_at >
        std::chrono::seconds(kSearchCacheTtlSeconds)) {
      it = g_search_cache.erase(it);
    } else {
      ++it;
    }
  }
  if (g_search_cache.size() >= kSearchCacheMaxEntries) {
    auto oldest = g_search_cache.begin();
    for (auto it = g_search_cache.begin(); it != g_search_cache.end(); ++it) {
      if (it->second.last_used < oldest->second.last_used) oldest = it;
    }
    g_search_cache.erase(oldest);
  }
  SearchCacheEntry& entry = g_search_cache[key];
  entry.tracks = action.tracks;
  entry.entities = action.entities;
  entry.kind = action.kind;
  entry.total = action.total;
  entry.has_more = action.has_more;
  entry.stored_at = now;
  entry.last_used = ++g_search_cache_tick;
}

void CheckAccount(UiAction* result) {
  std::string body, error;
  if (!WaitForServer() || !HttpGet(L"/status", &body, &error)) return;
  auto* root = cJSON_ParseWithLength(body.data(), body.size());
  if (!root) return;
  auto field = [root](const char* key) {
    return cJSON_GetObjectItemCaseSensitive(root, key);
  };
  if (cJSON_IsTrue(field("accountQuery")) && cJSON_IsBool(field("loggedIn"))) {
    result->signed_in = cJSON_IsTrue(field("loggedIn"));
    result->expired = cJSON_IsTrue(field("expired"));
    result->ok = true;
    if (result->signed_in) {
      const auto* name = field("nickname");
      result->account_title = L"已登录";
      if (cJSON_IsString(name) && name->valuestring && *name->valuestring)
        result->account_title += L"：" + Utf8ToWide(name->valuestring);
      const auto* vip = field("vip");
      if (cJSON_IsNumber(vip) && vip->valueint > 0)
        result->account_title += L" [VIP]";
    }
  }
  cJSON_Delete(root);
}

void WorkerMainImpl() {
  for (;;) {
    std::wstring job;
    {
      std::unique_lock<std::mutex> lock(g_jobs_mutex);
      g_jobs_cv.wait(lock, [&] {
        return g_stop.load() || !g_jobs.empty() || !g_cover_jobs.empty();
      });
      if (g_stop.load()) return;
      if (!g_jobs.empty()) {
        job = std::move(g_jobs.front());
        g_jobs.pop_front();
      } else {
        job = std::move(g_cover_jobs.front());
        g_cover_jobs.pop_front();
      }
    }
    if (g_clear_search_cache.exchange(false)) {
      g_search_cache.clear();
      Log("[ml] search cache cleared");
    }

    if (job.rfind(L"account|", 0) == 0 || job.rfind(L"caps|", 0) == 0) {
      auto* result = new UiAction();
      const bool account = job.front() == L'a';
      result->epoch = wcstoul(job.c_str() + (account ? 8 : 5), nullptr, 10);
      result->type = account ? UiAction::Type::AccountChecked : UiAction::Type::CapsReady;
      try {
        if (account) CheckAccount(result);
        else result->caps = login_ui::FetchCaps(_wtoi64(job.c_str() + job.rfind(L'|') + 1));
      } catch (...) {
        result->ok = false;
        LogError("[ml] account worker failed");
      }
      PostUi(result);
      continue;
    }
    if (job.rfind(L"liked_ids|", 0) == 0) {
      auto* action = new UiAction();
      action->type = UiAction::Type::LikedIdsFailed;
      if (!WaitForServer()) {
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      if (!HttpGet(L"/api/liked/ids", &body, &error)) {
        action->error = error;
        PostUi(action);
        continue;
      }
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      cJSON* ok =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
      cJSON* ids =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ids") : nullptr;
      if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok) || !cJSON_IsArray(ids)) {
        cJSON* error_item =
            parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "error")
                   : nullptr;
        action->error =
            cJSON_IsString(error_item) && error_item->valuestring
                ? error_item->valuestring
                : "invalid /api/liked/ids response";
        if (parsed) cJSON_Delete(parsed);
        PostUi(action);
        continue;
      }
      action->type = UiAction::Type::LikedIdsReady;
      cJSON* id = nullptr;
      cJSON_ArrayForEach(id, ids) {
        long long value = 0;
        if (cJSON_IsNumber(id)) {
          value = static_cast<long long>(id->valuedouble);
        } else if (cJSON_IsString(id) && id->valuestring) {
          value = _wtoi64(Utf8ToWide(id->valuestring).c_str());
        }
        if (value > 0) action->ids.push_back(value);
      }
      cJSON_Delete(parsed);
      Log("[ml] liked ids ready count=%zu", action->ids.size());
      PostUi(action);
      continue;
    }
    if (job.rfind(L"like|", 0) == 0) {
      const size_t item_sep = job.find(L'|', 5);
      const size_t liked_sep =
          item_sep == std::wstring::npos
              ? std::wstring::npos
              : job.find(L'|', item_sep + 1);
      if (item_sep == std::wstring::npos || liked_sep == std::wstring::npos) {
        continue;
      }
      const UINT_PTR item = static_cast<UINT_PTR>(
          _wtoi64(job.substr(5, item_sep - 5).c_str()));
      const long long track_id = _wtoi64(
          job.substr(item_sep + 1, liked_sep - item_sep - 1).c_str());
      const bool liked = _wtoi64(job.substr(liked_sep + 1).c_str()) != 0;
      auto* action = new UiAction();
      action->type = UiAction::Type::LikeFailed;
      action->item = item;
      action->track_id = track_id;
      action->liked = liked;
      if (track_id <= 0) {
        action->error = "invalid song id";
        PostUi(action);
        continue;
      }
      if (!WaitForServer()) {
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      const std::wstring path = L"/api/like?id=" +
                                std::to_wstring(track_id) + L"&like=" +
                                (liked ? L"1" : L"0");
      if (!HttpGet(path, &body, &error)) {
        action->error = error;
        PostUi(action);
        continue;
      }
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      cJSON* ok =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
      if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok)) {
        cJSON* error_item =
            parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "error")
                   : nullptr;
        action->error = cJSON_IsString(error_item) && error_item->valuestring
                            ? error_item->valuestring
                            : "like request failed";
        if (parsed) cJSON_Delete(parsed);
        PostUi(action);
        continue;
      }
      cJSON_Delete(parsed);
      action->type = UiAction::Type::LikeReady;
      Log("[ml] like ok item=%llu id=%lld liked=%d",
          static_cast<unsigned long long>(item), track_id, liked ? 1 : 0);
      PostUi(action);
      continue;
    }

    if (job.rfind(L"pladd|", 0) == 0) {
      const size_t pid_sep = job.find(L'|', 6);
      const size_t sid_sep =
          pid_sep == std::wstring::npos
              ? std::wstring::npos
              : job.find(L'|', pid_sep + 1);
      if (pid_sep == std::wstring::npos || sid_sep == std::wstring::npos) {
        continue;
      }
      const long long playlist_id =
          _wtoi64(job.substr(6, pid_sep - 6).c_str());
      const long long track_id = _wtoi64(
          job.substr(pid_sep + 1, sid_sep - pid_sep - 1).c_str());
      const UINT_PTR item =
          static_cast<UINT_PTR>(_wtoi64(job.c_str() + sid_sep + 1));
      auto* action = new UiAction();
      action->type = UiAction::Type::PlaylistAddFailed;
      action->item = item;
      action->track_id = track_id;
      action->playlist_id = playlist_id;
      if (playlist_id <= 0 || track_id <= 0) {
        action->error = "invalid playlist or song id";
        PostUi(action);
        continue;
      }
      if (!WaitForServer()) {
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      const std::wstring path =
          L"/api/playlist/add?id=" + std::to_wstring(playlist_id) +
          L"&song=" + std::to_wstring(track_id);
      if (!HttpGet(path, &body, &error)) {
        action->error = error;
        PostUi(action);
        continue;
      }
      cJSON* parsed = cJSON_ParseWithLength(body.data(), body.size());
      cJSON* ok =
          parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "ok") : nullptr;
      if (!cJSON_IsBool(ok) || !cJSON_IsTrue(ok)) {
        cJSON* error_item =
            parsed ? cJSON_GetObjectItemCaseSensitive(parsed, "error")
                   : nullptr;
        action->error =
            cJSON_IsString(error_item) && error_item->valuestring
                ? error_item->valuestring
                : "playlist add failed";
        if (parsed) cJSON_Delete(parsed);
        PostUi(action);
        continue;
      }
      cJSON_Delete(parsed);
      action->type = UiAction::Type::PlaylistAddReady;
      Log("[ml] playlist add ok pid=%lld sid=%lld", playlist_id, track_id);
      PostUi(action);
      continue;
    }

    if (job == L"albums" || job == L"albums|force") {
      const bool force = job != L"albums";
      const std::wstring snapshot = SnapshotPathFor(L"v1|albums");
      std::string cached;
      int cache_age = -1;
      bool have_cache = ReadSnapshot(snapshot, &cached, &cache_age);
      if (have_cache) {
        UiAction* cached_action = ParseAlbumsBody(cached, true);
        if (cached_action) {
          const bool complete =
              !force && cache_age >= 0 && cache_age < RefreshSeconds();
          cached_action->complete = complete;
          PostUi(cached_action);
          Log("[ml] snapshot albums age=%d complete=%d", cache_age,
              complete ? 1 : 0);
        } else {
          have_cache = false;
        }
      }
      if (!force && have_cache && cache_age >= 0 &&
          cache_age < RefreshSeconds()) {
        continue;
      }
      if (!WaitForServer()) {
        auto* action = new UiAction();
        action->type = UiAction::Type::AlbumsFailed;
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      if (!HttpGet(L"/api/albums", &body, &error)) {
        auto* action = new UiAction();
        action->type = UiAction::Type::AlbumsFailed;
        action->error = error;
        PostUi(action);
        continue;
      }
      UiAction* action = ParseAlbumsBody(body, false);
      if (!action) {
        auto* failed = new UiAction();
        failed->type = UiAction::Type::AlbumsFailed;
        failed->error = "invalid /api/albums response";
        PostUi(failed);
        continue;
      }
      WriteSnapshot(snapshot, body);
      Log("[ml] snapshot store albums count=%zu", action->albums.size());
      PostUi(action);
    } else if (job == L"playlists" || job == L"playlists|force") {
      const bool force = job != L"playlists";
      const std::wstring snapshot = SnapshotPathFor(L"v1|playlists");
      std::string cached;
      int cache_age = -1;
      bool have_cache = ReadSnapshot(snapshot, &cached, &cache_age);
      if (have_cache) {
        UiAction* cached_action = ParsePlaylistsBody(cached, true);
        if (cached_action) {
          const bool complete =
              !force && cache_age >= 0 && cache_age < RefreshSeconds();
          cached_action->complete = complete;
          PostUi(cached_action);
          Log("[ml] snapshot playlists age=%d complete=%d", cache_age,
              complete ? 1 : 0);
        } else {
          have_cache = false;
        }
      }
      if (!force && have_cache && cache_age >= 0 &&
          cache_age < RefreshSeconds()) {
        continue;
      }
      if (!WaitForServer()) {
        auto* action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      if (!HttpGet(force ? L"/api/playlists?force=1" : L"/api/playlists",
                   &body, &error)) {
        auto* action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->error = error;
        PostUi(action);
        continue;
      }
      UiAction* action = ParsePlaylistsBody(body, false);
      if (!action) {
        auto* failed = new UiAction();
        failed->type = UiAction::Type::PlaylistsFailed;
        failed->error = "invalid /api/playlists response";
        PostUi(failed);
        continue;
      }
      WriteSnapshot(snapshot, body);
      Log("[ml] snapshot store playlists count=%zu",
          action->playlists.size());
      PostUi(action);
    } else if (job.rfind(L"search|", 0) == 0) {
      const size_t item_sep = job.find(L'|', 7);
      const size_t serial_sep =
          item_sep == std::wstring::npos
              ? std::wstring::npos
              : job.find(L'|', item_sep + 1);
      const size_t kind_sep =
          serial_sep == std::wstring::npos
              ? std::wstring::npos
              : job.find(L'|', serial_sep + 1);
      const size_t offset_sep =
          kind_sep == std::wstring::npos
              ? std::wstring::npos
              : job.find(L'|', kind_sep + 1);
      if (item_sep == std::wstring::npos || serial_sep == std::wstring::npos ||
          kind_sep == std::wstring::npos) {
        continue;
      }
      const UINT_PTR item = static_cast<UINT_PTR>(
          _wtoi64(job.substr(7, item_sep - 7).c_str()));
      const uint64_t serial = static_cast<uint64_t>(
          _wtoi64(job.substr(item_sep + 1, serial_sep - item_sep - 1).c_str()));
      const int kind_value = static_cast<int>(_wtoi64(
          job.substr(serial_sep + 1, kind_sep - serial_sep - 1).c_str()));
      const SearchKind kind =
          kind_value == 1 ? SearchKind::Album
                          : (kind_value == 2 ? SearchKind::Playlist
                                             : SearchKind::Song);
      int offset = 0;
      std::wstring encoded_query_part;
      if (offset_sep == std::wstring::npos) {
        encoded_query_part = job.substr(kind_sep + 1);
      } else {
        offset = static_cast<int>(_wtoi64(
            job.substr(kind_sep + 1, offset_sep - kind_sep - 1).c_str()));
        offset = std::max(0, std::min(offset, 10000));
        encoded_query_part = job.substr(offset_sep + 1);
      }
      const std::string encoded_query = WideToUtf8(encoded_query_part);
      const std::wstring query = TrimSearchQuery(Utf8ToWide(UrlDecode(encoded_query)));
      auto fail = [item, serial, offset, &query](const std::string& text) {
        auto* action = new UiAction();
        action->type = UiAction::Type::SearchFailed;
        action->item = item;
        action->search_serial = serial;
        action->offset = offset;
        action->query = query;
        action->error = text;
        PostUi(action);
      };
      if (query.empty()) {
        fail("empty search query");
        continue;
      }
      const std::wstring cache_key =
          SearchCacheKey(query, kind, offset, kOnlineSearchPageSize);
      auto* action = new UiAction();
      action->type = UiAction::Type::SearchReady;
      action->item = item;
      action->search_serial = serial;
      action->offset = offset;
      action->query = query;
      action->kind = kind;
      if (LookupSearchCache(cache_key, action)) {
        Log("[ml] search cache hit item=%llu serial=%llu kind=%s offset=%d "
            "q=%s count=%zu",
            static_cast<unsigned long long>(item),
            static_cast<unsigned long long>(serial),
            WideToUtf8(SearchKindName(kind)).c_str(),
            offset,
            WideToUtf8(query).c_str(),
            kind == SearchKind::Song ? action->tracks.size()
                                     : action->entities.size());
        PostUi(action);
        continue;
      }
      delete action;
      if (!WaitForServer()) {
        fail("server not ready");
        continue;
      }
      std::string body;
      std::string error;
      const std::wstring path = L"/api/search?q=" +
                                Utf8ToWide(encoded_query) +
                                L"&type=" +
                                std::wstring(SearchKindName(kind)) +
                                L"&limit=" +
                                std::to_wstring(kOnlineSearchPageSize) +
                                L"&offset=" + std::to_wstring(offset);
      if (!HttpGet(path, &body, &error)) {
        fail(error);
        continue;
      }
      UiAction* parsed = ParseSearchBody(body, item, kind, false);
      if (!parsed) {
        fail("invalid /api/search response");
        continue;
      }
      parsed->type = UiAction::Type::SearchReady;
      parsed->search_serial = serial;
      if (parsed->offset <= 0) parsed->offset = offset;
      parsed->query = query;
      StoreSearchCache(cache_key, *parsed);
      Log("[ml] search response item=%llu serial=%llu kind=%s offset=%d q=%s "
          "count=%zu total=%d",
          static_cast<unsigned long long>(item),
          static_cast<unsigned long long>(serial),
          WideToUtf8(SearchKindName(kind)).c_str(), offset,
          WideToUtf8(query).c_str(),
          kind == SearchKind::Song ? parsed->tracks.size()
                                   : parsed->entities.size(),
          parsed->total);
      PostUi(parsed);
    } else if (job.rfind(L"tracks|", 0) == 0) {
      const bool force = job.find(L"|force") != std::wstring::npos;
      size_t separator = job.find(L'|', 7);
      std::wstring query =
          job.substr(7, separator == std::wstring::npos
                            ? std::wstring::npos
                            : separator - 7);
      UINT_PTR item =
          separator == std::wstring::npos
              ? 0
              : static_cast<UINT_PTR>(_wtoi64(job.c_str() + separator + 1));
      auto fail = [item](const std::string& text) {
        auto* action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->item = item;
        action->error = text;
        PostUi(action);
      };
      const std::wstring snapshot =
          SnapshotPathFor(L"v1|tracks|" + query);
      std::string cached;
      int cache_age = -1;
      bool have_cache = ReadSnapshot(snapshot, &cached, &cache_age);
      if (have_cache) {
        UiAction* cached_action = ParseTracksBody(cached, item, true);
        if (cached_action) {
          const bool complete =
              !force && cache_age >= 0 &&
              cache_age < kTrackRefreshSeconds;
          const size_t count = cached_action->tracks.size();
          cached_action->complete = complete;
          PostUi(cached_action);
          Log("[ml] snapshot tracks item=%llu count=%zu age=%d complete=%d",
              static_cast<unsigned long long>(item),
              count, cache_age, complete ? 1 : 0);
        } else {
          have_cache = false;
        }
      }
      if (!force && have_cache && cache_age >= 0 &&
          cache_age < kTrackRefreshSeconds) {
        continue;
      }
      if (!WaitForServer()) {
        fail("server not ready");
        continue;
      }
      std::string body;
      std::string error;
      if (!HttpGet(L"/api/tracks?" + query + (force ? L"&force=1" : L""),
                   &body, &error)) {
        fail(error);
        continue;
      }
      UiAction* action = ParseTracksBody(body, item, false);
      if (!action) {
        fail("invalid /api/tracks response");
        continue;
      }
      WriteSnapshot(snapshot, body);
      Log("[ml] snapshot store tracks item=%llu count=%zu",
          static_cast<unsigned long long>(item), action->tracks.size());
      PostUi(action);
    } else if (job.rfind(L"cover|", 0) == 0) {
      size_t item_sep = job.find(L'|', 6);
      size_t id_sep = item_sep == std::wstring::npos
                          ? std::wstring::npos
                          : job.find(L'|', item_sep + 1);
      if (item_sep == std::wstring::npos || id_sep == std::wstring::npos) {
        continue;
      }
      UINT_PTR item =
          static_cast<UINT_PTR>(_wtoi64(job.c_str() + 6));
      long long track_id =
          _wtoi64(job.substr(item_sep + 1, id_sep - item_sep - 1).c_str());
      std::wstring url = job.substr(id_sep + 1);
      std::string body;
      std::string error;
      std::wstring cover_path =
          L"/api/cover?id=" + std::to_wstring(track_id) + L"&url=" +
          Utf8ToWide(UrlEncode(WideToUtf8(url)));
      if (!HttpGet(cover_path, &body, &error) || body.empty() ||
          body.size() > 4 * 1024 * 1024) {
        continue;
      }
      auto* action = new UiAction();
      action->type = UiAction::Type::CoverReady;
      action->item = item;
      action->track_id = track_id;
      if (!DecodeCoverThumb(body, &action->thumb)) {
        delete action;
        continue;
      }
      action->thumb_w = kCoverSize;
      action->thumb_h = kCoverSize;
      PostUi(action);
    } else if (job.rfind(L"fm_next|", 0) == 0) {
      size_t first = job.find(L'|', 7);
      size_t second =
          first == std::wstring::npos ? std::wstring::npos
                                      : job.find(L'|', first + 1);
      uint64_t generation =
          first == std::wstring::npos
              ? 0
              : _wcstoui64(
                    job.substr(first + 1,
                               second == std::wstring::npos
                                   ? std::wstring::npos
                                   : second - first - 1)
                        .c_str(),
                    nullptr, 10);
      int count = second == std::wstring::npos
                      ? kFmNextTracks
                      : _wtoi(job.c_str() + second + 1);
      count = std::max(1, std::min(count, 50));
      auto* action = new UiAction();
      action->type = UiAction::Type::PlayStreams;
      action->fm = true;
      action->append = true;
      action->fm_generation = generation;
      if (!WaitForServer()) {
        LogWarn("[fm] next batch server not ready gen=%llu",
                static_cast<unsigned long long>(generation));
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      const std::wstring path = L"/pl.m3u?fm=1&count=" +
                                std::to_wstring(count);
      if (!HttpGet(path, &body, &error)) {
        LogWarn("[fm] next batch failed gen=%llu: %s",
                static_cast<unsigned long long>(generation),
                error.c_str());
        PostUi(action);
        continue;
      }
      ParseM3uStreams(body, &action->streams);
      Log("[fm] next batch gen=%llu count=%zu",
          static_cast<unsigned long long>(generation), action->streams.size());
      PostUi(action);
    } else if (!job.empty()) {
      if (!WaitForServer()) {
        auto* action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->error = "server not ready";
        PostUi(action);
        continue;
      }
      std::string body;
      std::string error;
      std::wstring path = L"/pl.m3u?" + job;
      if (!HttpGet(path, &body, &error)) {
        auto* action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->error = error;
        PostUi(action);
        continue;
      }
      auto* action = new UiAction();
      action->type = UiAction::Type::PlayStreams;
      action->fm = job.rfind(L"fm=", 0) == 0;
      ParseM3uStreams(body, &action->streams);
      if (action->streams.empty()) {
        delete action;
        action = new UiAction();
        action->type = UiAction::Type::PlaylistsFailed;
        action->error = "playlist has no streams";
      }
      PostUi(action);
    }
  }
}

void WorkerMain() {
  while (!g_stop.load()) {
    try {
      WorkerMainImpl();
      return;
    } catch (const std::exception& e) {
      LogError("[fault] worker: %s", e.what());
    } catch (...) {
      LogError("[fault] worker: unknown");
    }
    if (g_stop.load()) return;
    // 单个任务异常已被吞掉，休息一下后继续服务后续任务。
    Sleep(250);
  }
}

void RequestPlaylists(bool force) {
  if (g_loading_playlists.exchange(true)) return;
  if (!force && g_playlists_loaded &&
      std::chrono::steady_clock::now() - g_playlists_loaded_at <
          std::chrono::seconds(RefreshSeconds())) {
    g_loading_playlists.store(false);
    return;
  }
  EnqueueJob(force ? L"playlists|force" : L"playlists");
}

void RequestAlbums(bool force) {
  if (g_loading_albums.exchange(true)) return;
  if (!force && g_albums_loaded &&
      std::chrono::steady_clock::now() - g_albums_loaded_at <
          std::chrono::seconds(RefreshSeconds())) {
    g_loading_albums.store(false);
    return;
  }
  EnqueueJob(force ? L"albums|force" : L"albums");
}

void RequestOpen(const std::wstring& query) {
  if (query.empty()) return;
  if (query.rfind(L"fm=", 0) != 0) {
    g_fm_start_pending = false;
    StopFmSession(true);
  }
  EnqueueJob(query);
}

void StartFmSession() {
  StopFmSession(true);
  g_fm_start_pending = true;
  ReinstallWinampSubclass();
  Log("[fm] start requested");
  RequestOpen(L"fm=1&count=" + std::to_wstring(kFmInitialTracks) +
              L"&reset=1");
}

bool IsPlaylistItem(UINT_PTR id, long long* playlist_id) {
  auto found = g_playlist_ids.find(id);
  if (found == g_playlist_ids.end()) return false;
  if (playlist_id) *playlist_id = found->second;
  return true;
}

bool IsAlbumItem(UINT_PTR id, long long* album_id) {
  auto found = g_album_ids.find(id);
  if (found == g_album_ids.end()) return false;
  if (album_id) *album_id = found->second;
  return true;
}

void ResetRefreshTimer();

void ApplyAccount(const UiAction& result) {
  if (result.epoch != g_session_epoch) return;
  auto& state = login_ui::status;
  if (result.type == UiAction::Type::CapsReady) {
    g_caps_pending = false;
    if (!state.blocked) state.caps = result.caps;
    ++state.revision;
    return;
  }
  state.pending = false;
  ++state.revision;
  state.verified = result.ok;
  if (result.ok) downloads::Session(result.signed_in);
  if (!result.ok) {
    state.title = L"登录状态暂不可用，稍后重试";
  } else {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t time[32]{};
    swprintf_s(time, L"%04u-%02u-%02u %02u:%02u:%02u", now.wYear, now.wMonth,
               now.wDay, now.wHour, now.wMinute, now.wSecond);
    state.checked = time;
    const bool recovered = state.blocked && result.signed_in;
    const bool notify = result.expired && !state.expired;
    state.blocked = !result.signed_in;
    state.signed_in = result.signed_in;
    if (state.blocked) state.caps = {};
    state.expired = result.expired;
    state.title = result.signed_in ? result.account_title :
        (result.expired ? L"登录已过期，点击重新登录" : L"点击登录第三方账号");
    if (notify) {
      auto view = g_views.find(g_selected_id);
      if (view != g_views.end()) ShowToast(view->second, state.title);
    }
    if (recovered) {
      RequestPlaylists(true);
      RequestAlbums(true);
      RequestLikedIds(true);
      if (IsTrackNode(g_selected_id)) RequestTracks(g_selected_id, true);
    }
    if (result.signed_in && g_caps_requested) login_ui::RequestCaps(g_caps_song);
  }
  SetItemTitle(g_account, state.title);
  g_next_auth_probe = GetTickCount64() + 15000;
  SetTimer(g_ui_window, kAccountTimer, result.ok ? 1800000 : 60000, nullptr);
}

void OpenSettingsFromUi() {
  if (ShowSettingsDialog(g_plugin.hwndLibraryParent)) {
    ResetRefreshTimer();
    Log("[ml] settings saved");
  }
}

LRESULT CALLBACK UiWndProcImpl(HWND hwnd, UINT message, WPARAM wparam,
                               LPARAM lparam) {
  if (message == WM_APP + 0x75) {
    login_ui::Check();
    return 0;
  }
  if (message == OpenSettingsMessage()) {
    Log("[ml] open settings requested");
    OpenSettingsFromUi();
    return 0;
  }
  if (message == WM_NECLOUD_UI) {
    const auto ui_start = std::chrono::steady_clock::now();
    auto* action = reinterpret_cast<UiAction*>(lparam);
    const int action_type = static_cast<int>(action->type);
    if (action->type == UiAction::Type::AccountChecked ||
        action->type == UiAction::Type::CapsReady) {
      ApplyAccount(*action);
    } else {
      if ((action->error == "not logged in" ||
           action->type == UiAction::Type::PlaylistsFailed ||
           action->type == UiAction::Type::AlbumsFailed) &&
          GetTickCount64() >= g_next_auth_probe)
        login_ui::Check();
      ApplyPlaylists(action);
    }
    delete action;
    const double elapsed = MsSince(ui_start);
    if (elapsed >= 8.0) {
      Log("[ml] ui action type=%d slow ms=%.1f", action_type, elapsed);
    }
    return 0;
  }
  if ((message == WM_TIMER && wparam == kAccountTimer) ||
      (message == WM_POWERBROADCAST && wparam == PBT_APMRESUMEAUTOMATIC)) {
    login_ui::Check();
    return TRUE;
  }
  if (message == SessionChangedMessage()) {
    downloads::Session(false);
    ++g_session_epoch;
    g_caps_pending = false;
    const auto revision = login_ui::status.revision;
    login_ui::status = {};
    login_ui::status.revision = revision + 1;
    SetItemTitle(g_account, login_ui::status.title);
    login_ui::Check();
    StopFmSession(true);
    Log("[ml] session changed, refreshing playlists");
    g_clear_search_cache.store(true);
    ClearSnapshots();
    g_playlists_loaded = false;
    g_albums_loaded = false;
    g_liked_ids.clear();
    g_liked_ids_loaded = false;
    g_liked_ids_requested = false;
    for (auto& entry : g_views) {
      ViewState* view = entry.second;
      view->loaded = false;
      if (view->list && !view->tracks.empty()) {
        InvalidateRect(view->list, nullptr, FALSE);
      }
      if (!view->online_search) continue;
      ++view->search_serial;
      view->search_loading = false;
      view->search_error.clear();
      view->online_query.clear();
      view->search_total = 0;
      view->search_has_more = false;
      view->search_next_offset = 0;
      view->search_loading_more = false;
      view->search_tail_repairing = false;
      view->search_tail_repair_done = false;
      view->search_more_error.clear();
      view->tracks.clear();
      view->entities.clear();
      view->cover_indices.clear();
      view->cover_requested.clear();
      if (view->covers) ImageList_RemoveAll(view->covers);
      FillView(view);
      if (view->status) {
        SetWindowTextW(view->status, L"登录已变更，请重新搜索");
      }
    }
    if (g_selected_id && IsTrackNode(g_selected_id)) {
      RequestTracks(g_selected_id, true);
    }
    RequestPlaylists(true);
    g_loading_albums.store(false);
    RequestAlbums(true);
    RequestLikedIds(true);
    return 0;
  }
  if (message == FmStopMessage()) {
    StopFmSession(true);
    return 0;
  }
  if (message == WM_TIMER && wparam == kRefreshTimerId) {
    // 每 60 秒检查一次，真正请求受 kRefreshSeconds 的 TTL 限制。
    RequestPlaylists(false);
    RequestAlbums(false);
    return 0;
  }
  if (message == WM_TIMER && wparam == kNowPlayingTimerId) {
    downloads::Tick();
    PrefetchCurrentCover();
    LogTrackChange();
    MaybePrefetchNextTrack();
    EnsureNowPlayingNode();
    if (g_now_playing_item_id) {
      if (ViewState* np = FindView(g_now_playing_item_id)) {
        RefreshNowPlayingView(np, false);
      }
    }
    if (ViewState* np = FindView(kNowPlayingId)) {
      if (IsWindowVisible(np->hwnd)) {
        RefreshNowPlayingView(np, false);
        if (g_plugin.hwndLibraryParent) {
          HWND current = reinterpret_cast<HWND>(SendMessageW(
              g_plugin.hwndLibraryParent, WM_ML_IPC, 0, ML_IPC_GETCURRENTVIEW));
          if (current && current != np->hwnd && IsWindow(current)) {
            SyncOverlayToView(current);
          }
        }
      }
    }
    return 0;
  }
  if (message == WM_TIMER && wparam == kOverlayTimerId) {
    KillTimer(hwnd, kOverlayTimerId);
    ShowNowPlayingOverlay();
    return 0;
  }
  if (message == WM_TIMER && wparam == kFmTimerId) {
    FmTick();
    return 0;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK UiWndProc(HWND hwnd, UINT message, WPARAM wparam,
                           LPARAM lparam) {
  try {
    return UiWndProcImpl(hwnd, message, wparam, lparam);
  } catch (const std::exception& e) {
    LogError("[fault] ui wndproc msg=0x%04X: %s", message, e.what());
  } catch (...) {
    LogError("[fault] ui wndproc msg=0x%04X: unknown", message);
  }
  if (message == WM_NECLOUD_UI && lparam) {
    delete reinterpret_cast<UiAction*>(lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void ResetRefreshTimer() {
  if (!g_ui_window) return;
  KillTimer(g_ui_window, kRefreshTimerId);
  UINT interval = static_cast<UINT>(RefreshSeconds()) * 1000u;
  if (interval < 1000u) interval = 1000u;
  if (interval > 60000u) interval = 60000u;
  SetTimer(g_ui_window, kRefreshTimerId, interval, nullptr);
}

bool CreateUiWindow() {
  WNDCLASSEXW window_class = {};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = UiWndProc;
  window_class.hInstance = g_instance;
  window_class.lpszClassName = kUiClass;
  RegisterClassExW(&window_class);
  // 顶层隐藏窗口（非 message-only），才能收到 gen 插件的 HWND_BROADCAST 通知。
  g_ui_window = CreateWindowExW(0, kUiClass, L"", WS_POPUP, 0, 0, 0, 0,
                                nullptr, nullptr, g_instance, nullptr);
  if (!g_ui_window) {
    Log("[ml] message window creation failed: %s",
        Win32ErrorText(GetLastError()).c_str());
    return false;
  }
  ResetRefreshTimer();
  SetTimer(g_ui_window, kNowPlayingTimerId, 2000, nullptr);
  SetTimer(g_ui_window, kFmTimerId, 500, nullptr);
  return true;
}

int InitImpl() {
  Log("[ml] init library=%p winamp=%p", g_plugin.hwndLibraryParent,
      g_plugin.hwndWinampParent);
  if (!g_plugin.hwndLibraryParent) return 1;
  if (g_plugin.hwndWinampParent) {
    g_winamp_subclassed = SetWindowSubclass(
        g_plugin.hwndWinampParent, WinampSubclassProc, kWinampSubclassId, 0);
    Log("[fm] winamp subclass installed=%d",
        g_winamp_subclassed ? 1 : 0);
  }
  config::EnsureFile();
  necloud_ml::RegisterAlbumArtProvider(g_plugin.hwndWinampParent);
  Gdiplus::GdiplusStartupInput gdiplus_input;
  if (Gdiplus::GdiplusStartup(&g_gdiplus_token, &gdiplus_input, nullptr) !=
      Gdiplus::Ok) {
    g_gdiplus_token = 0;
  }
  CreateUiWindow();
  necloud_ml::InitLyricWindow(g_plugin.hwndWinampParent, g_instance);
  RegisterPreferencesPage(g_instance, g_plugin.hwndWinampParent);
  if (g_ui_window) {
    auto settings = config::Current();
    g_uia_opt_out = settings->uia_opt_out;
    if (settings->stall_probe) {
      g_ui_thread_id = GetCurrentThreadId();
      g_stall_stop.store(false);
      g_stall_thread = std::thread(StallWatchdog);
      Log("[stall] probe started ui_thread=%lu", g_ui_thread_id);
    }
  }
  WNDCLASSEXW view_class = {};
  view_class.cbSize = sizeof(view_class);
  view_class.lpfnWndProc = ViewWndProc;
  view_class.hInstance = g_instance;
  view_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  view_class.lpszClassName = kViewClass;
  RegisterClassExW(&view_class);
  g_root = AddItem(0, kRootId, L"NECloud", true);
  g_online_search = AddItem(kRootId, kOnlineSearchId, L"在线搜索", false);
  g_liked = AddItem(kRootId, kLikedId, L"我喜欢的音乐", false);
  g_daily = AddItem(kRootId, kDailyId, L"每日推荐", false);
  g_fm = AddItem(kRootId, kFmId, L"私人 FM", false);
  g_recent = AddItem(kRootId, kRecentId, L"最近播放", true);
  AddItem(kRecentId, kRecentWeekId, L"最近一周", false);
  g_created_playlists =
      AddItem(kRootId, kCreatedPlaylistsId, L"我创建的歌单", true);
  g_subscribed_playlists =
      AddItem(kRootId, kSubscribedPlaylistsId, L"我收藏的歌单", true);
  g_albums = AddItem(kRootId, kAlbumsId, L"收藏的专辑", true);
  AddItem(kRootId, kDownloadsId, L"下载管理", true);
  AddItem(kDownloadsId, kRunningId, L"正在下载", false);
  AddItem(kDownloadsId, kFinishedId, L"已下载", false);
  AddItem(kDownloadsId, kFailedId, L"下载失败", false);
  g_account_settings =
      AddItem(kRootId, kAccountSettingsId, L"账号与设置", true);
  g_account = AddItem(kAccountSettingsId, kAccountId, L"正在检查登录状态…",
                      false);
  AddItem(kAccountSettingsId, kSettingsId, L"设置", false);
  if (!g_root) return 1;

  downloads::Start(g_instance, g_plugin.hwndLibraryParent);
  g_stop.store(false);
  g_worker = std::thread(WorkerMain);
  g_pf_stop.store(false);
  g_pf_thread = std::thread(PrefetchMain);
  login_ui::status = {};
  login_ui::Check();
  RequestPlaylists(false);
  RequestAlbums(false);
  return 0;
}

int Init() {
  try {
    return InitImpl();
  } catch (const std::exception& e) {
    LogError("[fault] ml init: %s", e.what());
  } catch (...) {
    LogError("[fault] ml init: unknown");
  }
  return 1;
}

void QuitImpl() {
  Log("[ml] quit");
  UnregisterPreferencesPage(g_plugin.hwndWinampParent);
  g_stall_stop.store(true);
  if (g_stall_thread.joinable()) g_stall_thread.join();
  necloud_ml::UnregisterAlbumArtProvider();
  g_pf_stop.store(true);
  g_pf_cv.notify_all();
  if (g_pf_thread.joinable()) g_pf_thread.join();
  downloads::Stop();
  g_stop.store(true);
  g_jobs_cv.notify_all();
  if (g_worker.joinable()) g_worker.join();
  g_search_cache.clear();

  if (g_ui_window) {
    MSG message = {};
    while (PeekMessageW(&message, g_ui_window, WM_NECLOUD_UI, WM_NECLOUD_UI,
                        PM_REMOVE)) {
      delete reinterpret_cast<UiAction*>(message.lParam);
    }
  }
  if (g_np_overlay_parent && IsWindow(g_np_overlay_parent)) {
    RemoveWindowSubclass(g_np_overlay_parent, NpParentSubclass,
                         kNpParentSubclassId);
  }
  g_np_overlay_parent = nullptr;
  g_np_overlay = nullptr;
  std::vector<UINT_PTR> view_items;
  for (const auto& entry : g_views) view_items.push_back(entry.first);
  for (UINT_PTR item : view_items) DestroyView(item);
  UnregisterClassW(kViewClass, g_instance);
  if (g_gdiplus_token) {
    Gdiplus::GdiplusShutdown(g_gdiplus_token);
    g_gdiplus_token = 0;
  }
  ClearPlaylistChildren();
  ClearAlbumChildren();
  if (g_now_playing_item) DeleteItem(g_now_playing_item);
  if (g_root) DeleteItem(g_root);
  g_root = nullptr;
  g_online_search = nullptr;
  g_liked = nullptr;
  g_daily = nullptr;
  g_fm = nullptr;
  g_recent = nullptr;
  g_created_playlists = nullptr;
  g_subscribed_playlists = nullptr;
  g_now_playing_item = nullptr;
  g_now_playing_item_id = 0;
  g_account = nullptr;
  g_account_settings = nullptr;
  g_albums = nullptr;
  g_selected_id = 0;
  g_playlists_loaded = false;
  g_loading_playlists.store(false);
  g_albums_loaded = false;
  g_albums_materialized = false;
  g_album_entries.clear();
  g_loading_albums.store(false);
  if (g_ui_window) {
    StopFmSession(true);
    necloud_ml::ShutdownLyricWindow();
    if (g_winamp_subclassed && g_plugin.hwndWinampParent) {
      RemoveWindowSubclass(g_plugin.hwndWinampParent, WinampSubclassProc,
                           kWinampSubclassId);
      g_winamp_subclassed = false;
      Log("[fm] winamp subclass removed");
    }
    KillTimer(g_ui_window, kRefreshTimerId);
    KillTimer(g_ui_window, kAccountTimer);
    KillTimer(g_ui_window, kFmTimerId);
    DestroyWindow(g_ui_window);
    g_ui_window = nullptr;
    UnregisterClassW(kUiClass, g_instance);
  }
}

void Quit() {
  try {
    QuitImpl();
  } catch (const std::exception& e) {
    LogError("[fault] ml quit: %s", e.what());
  } catch (...) {
    LogError("[fault] ml quit: unknown");
  }
}

INT_PTR MessageProcImpl(int type, INT_PTR param1, INT_PTR param2,
                        INT_PTR param3) {
  if (type == ML_MSG_TREE_ONCREATEVIEW) {
    const auto view_start = std::chrono::steady_clock::now();
    UINT_PTR id = static_cast<UINT_PTR>(param1);
    if (id >= kDownloadsId && id <= kFailedId)
      return reinterpret_cast<INT_PTR>(downloads::View(reinterpret_cast<HWND>(param2), int(id - kDownloadsId)));
    if (!HasNativeView(id)) return 0;
    ViewState* view = FindView(id);
    const int existed = view ? 1 : 0;
    if (!view) view = CreateView(id, reinterpret_cast<HWND>(param2));
    if (!view) return 0;
    if (IsNowPlayingId(id)) {
      RefreshNowPlayingView(view, true);
    } else if (id == kFmId) {
      view->tracks = g_fm_queue;
      view->loaded = !g_fm_queue.empty();
      view->loading = false;
      FillView(view);
      RequestVisibleCovers(view);
      if (g_fm_queue.empty() && view->status) {
        SetWindowTextW(view->status, L"双击「私人 FM」开始播放");
      }
    } else if (IsSearchNode(id) && view->search) {
      SetFocus(view->search);
    } else {
      RequestTracks(id, false);
    }
    Log("[ml] oncreateview id=%llu existed=%d ms=%.1f",
        static_cast<unsigned long long>(id), existed,
        MsSince(view_start));
    return reinterpret_cast<INT_PTR>(view->hwnd);
  }
  if (type == ML_MSG_TREE_ONCLICK) {
    UINT_PTR id = static_cast<UINT_PTR>(param1);
    int action = static_cast<int>(param2);
    Log("[ml] tree click id=%llu action=%d",
        static_cast<unsigned long long>(id), action);
    // 原生「正在播放」：等 gen_ml 把自己的视图建出来，再用队列镜像盖上去；
    // 点其它节点则把覆盖层收起来。
    if (g_ui_window) {
      const bool builtin_np = IsBuiltinNowPlayingId(id);
      if (builtin_np && action == ML_ACTION_LCLICK) {
        SetTimer(g_ui_window, kOverlayTimerId, 120, nullptr);
      } else if (!builtin_np && id != kNowPlayingId) {
        HideNowPlayingOverlay();
      }
    }
    if (action == ML_ACTION_LCLICK) g_selected_id = id;
    bool activate = action == ML_ACTION_DBLCLICK || action == ML_ACTION_ENTER;
    if (IsTrackNode(id) && (action == ML_ACTION_LCLICK || activate)) {
      RequestTracks(id, activate);
    }
    if (IsSearchNode(id)) {
      ViewState* view = FindView(id);
      if (view && view->search &&
          (action == ML_ACTION_LCLICK || activate)) {
        SetFocus(view->search);
      }
      return activate ? 1 : 0;
    }
    if (id == kAccountId && activate) {
      HWND gen = FindWindowW(kHiddenWindowClass, nullptr);
      if (gen) {
        PostMessageW(gen, kOpenLoginMessage, 0, 0);
      } else {
        MessageBoxW(g_plugin.hwndLibraryParent,
                    L"NECloud 服务插件未加载，无法打开登录窗口。",
                    L"NECloud", MB_ICONWARNING);
      }
      return 1;
    }
    if (id == kSettingsId && activate) {
      if (!OpenPreferencesPage(g_plugin.hwndWinampParent)) {
        OpenSettingsFromUi();
      }
      return 1;
    }
    if (id == kCreatedPlaylistsId || id == kSubscribedPlaylistsId) {
      if (activate) {
        RequestPlaylists(true);
        return 1;
      }
      RequestPlaylists(false);
      return 0;
    }
    if (id == kAlbumsId) {
      MaterializeAlbums();
      if (activate) {
        RequestAlbums(true);
        return 1;
      }
      RequestAlbums(false);
      return 0;
    }
    if (id == kAlbumPlaceholderId) {
      MaterializeAlbums();
      return 0;
    }
    if (id == kLikedId && activate) {
      RequestOpen(L"liked=1");
      return 1;
    }
    if (id == kDailyId && activate) {
      RequestOpen(L"daily=1");
      return 1;
    }
    if (id == kFmId && activate) {
      // 已在 FM 会话中：只把视图对齐到现有队列，不重新取歌。
      // 否则每次进入 FM 都会把原生播放列表换成一整批新歌。
      if (g_fm_state.active && g_fm_state.cached_fm &&
          !g_fm_start_pending && !g_fm_queue.empty()) {
        if (ViewState* view = FindView(kFmId)) {
          view->tracks = g_fm_queue;
          view->loaded = true;
          view->loading = false;
          FillView(view);
          RequestVisibleCovers(view);
          Log("[fm] reenter without refresh queue=%zu pos=%d",
              g_fm_queue.size(), g_fm_state.cached_pos);
          return 1;
        }
        // 视图还没建：返回 0 让 gen_ml 走 ONCREATEVIEW，用 g_fm_queue 填充。
        return 0;
      }
      StartFmSession();
      return 1;
    }
    if (IsNowPlayingId(id)) {
      if (activate) {
        ViewState* view = FindView(id);
        if (view) RefreshNowPlayingView(view, true);
      }
      return activate ? 1 : 0;
    }
    if (id == kRecentId && activate) {
      RequestOpen(L"recent=1");
      return 1;
    }
    if (id == kRecentWeekId && activate) {
      RequestOpen(L"recent=1&week=1");
      return 1;
    }
    long long playlist_id = 0;
    if (activate && IsPlaylistItem(id, &playlist_id)) {
      RequestOpen(L"playlist=" + std::to_wstring(playlist_id));
      return 1;
    }
    long long album_id = 0;
    if (activate && IsAlbumItem(id, &album_id)) {
      RequestOpen(L"album=" + std::to_wstring(album_id));
      return 1;
    }
  }
  return 0;
}

INT_PTR MessageProc(int type, INT_PTR param1, INT_PTR param2, INT_PTR param3) {
  try {
    return MessageProcImpl(type, param1, param2, param3);
  } catch (const std::exception& e) {
    LogError("[fault] ml message type=%d: %s", type, e.what());
  } catch (...) {
    LogError("[fault] ml message type=%d: unknown", type);
  }
  return 0;
}

}  // namespace

extern "C" __declspec(dllexport) winampMediaLibraryPlugin*
winampGetMediaLibraryPlugin() {
  try {
    g_plugin.version = MLHDR_VER;
    g_plugin.description = const_cast<char*>("NECloud Media Library");
    g_plugin.init = Init;
    g_plugin.quit = Quit;
    g_plugin.MessageProc = MessageProc;
  } catch (...) {
    LogError("[fault] winampGetMediaLibraryPlugin");
  }
  return &g_plugin;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_instance = instance;
    g_plugin.hDllInstance = instance;
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

void login_ui::Check() {
  if (!g_ui_window || status.pending || g_stop.load()) return;
  status.pending = true;
  ++status.revision;
  EnqueueJob(L"account|" + std::to_wstring(g_session_epoch));
}

void login_ui::RequestCaps(long long song) {
  g_caps_song = song;
  g_caps_requested = true;
  if (g_caps_pending || status.pending || status.blocked || g_stop.load()) return;
  g_caps_pending = true;
  EnqueueJob(L"caps|" + std::to_wstring(g_session_epoch) + L"|" +
             std::to_wstring(song));
}
