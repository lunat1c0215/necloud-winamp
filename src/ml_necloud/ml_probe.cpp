#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../sdk/ml.h"
#include "../necloud/util.h"

namespace {

using namespace necloud;

winampMediaLibraryPlugin g_plugin = {};
INT_PTR g_root_id = 0;
INT_PTR g_favorite_id = 0;
INT_PTR g_recent_id = 0;
INT_PTR g_playlists_id = 0;

char* RootTitle() {
  static char title[] = "NECloud";
  return title;
}

INT_PTR AddItem(INT_PTR parent, const char* title, int has_children) {
  mlAddTreeItemStruct item = {};
  item.parent_id = parent;
  item.title = const_cast<char*>(title);
  item.has_children = has_children;
  SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
               reinterpret_cast<WPARAM>(&item), ML_IPC_ADDTREEITEM);
  Log("[mlprobe] add title=%s parent=%lld id=%lld",
      title, static_cast<long long>(parent),
      static_cast<long long>(item.this_id));
  return item.this_id;
}

int Init() {
  Log("[mlprobe] init library=%p winamp=%p", g_plugin.hwndLibraryParent,
      g_plugin.hwndWinampParent);
  if (!g_plugin.hwndLibraryParent) return 1;
  g_root_id = AddItem(0, RootTitle(), 1);
  g_favorite_id = AddItem(g_root_id, "我喜欢的音乐", 0);
  g_recent_id = AddItem(g_root_id, "最近播放", 0);
  g_playlists_id = AddItem(g_root_id, "我的歌单", 1);
  return g_root_id ? 0 : 1;
}

void Quit() {
  Log("[mlprobe] quit");
  if (g_plugin.hwndLibraryParent && g_root_id) {
    SendMessageW(g_plugin.hwndLibraryParent, WM_ML_IPC,
                 static_cast<WPARAM>(g_root_id), ML_IPC_DELTREEITEM);
  }
  g_root_id = 0;
}

INT_PTR MessageProc(int type, INT_PTR param1, INT_PTR param2, INT_PTR param3) {
  Log("[mlprobe] msg=0x%X p1=%lld p2=%lld p3=%lld", type,
      static_cast<long long>(param1), static_cast<long long>(param2),
      static_cast<long long>(param3));
  return 0;
}

}  // namespace

extern "C" __declspec(dllexport) winampMediaLibraryPlugin*
winampGetMediaLibraryPlugin() {
  g_plugin.version = MLHDR_VER;
  g_plugin.description = const_cast<char*>("NECloud ML probe");
  g_plugin.init = Init;
  g_plugin.quit = Quit;
  g_plugin.MessageProc = MessageProc;
  return &g_plugin;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_plugin.hDllInstance = instance;
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
