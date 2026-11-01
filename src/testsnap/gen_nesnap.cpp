// gen_nesnap.dll —— 吸附链表插入验证插件（仅用于验证，不上线）
// 目标：证明第三方 HWND 插入 0x4BE524 链表后，Winamp 主窗口拖动时会吸附到它
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#pragma comment(lib, "user32.lib")

// SDK GEN.H: GPPHDR_VER 0x10；实测 0x20 会被 Winamp 0x42E167 拒绝。
#define GPPHDR_VER 0x10

typedef struct {
  int version;
  char *description;
  int (*init)(void);
  void (*config)(void);
  void (*quit)(void);
  HWND hwndParent;
  HINSTANCE hDllInstance;
} GPP;

// ---- 版本锁定常量（Winamp 5.6.6.3516 / 0x400000） ----
static const DWORD SNAP_HEAD = 0x4BE524;
static const DWORD SNAP_COUNT = 0x4BE520;
static const DWORD SNAP_LOCK = 0x4BE528;
static const DWORD SNAP_ALL = 0x40DA14;

struct SnapNode {
  HWND hwnd;        // +0x00
  DWORD flags;      // +0x04
  RECT rect;        // +0x08
  DWORD pad0;       // +0x18
  SnapNode *next;   // +0x1C
  DWORD pad1[3];    // +0x20
  RECT rect2;       // +0x2C
  DWORD tail[16];   // 补足，避免越界
};

static HINSTANCE g_inst;
static HWND g_hwnd;
static HWND g_winamp;
static SnapNode *g_node;

static void Log(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  OutputDebugStringA(buf);
  FILE *f = NULL;
  if (fopen_s(&f, "E:\\Documents\\ChatGPT\\winamp\\re\\nesnap.log", "a") == 0 && f) {
    fprintf(f, "%s\n", buf);
    fclose(f);
  }
}

static bool VersionOk() {
  if ((DWORD)GetModuleHandleW(NULL) != 0x400000) return false;
  if (*(WORD *)0x400000 != 0x5A4D) return false;          // "MZ"
  const wchar_t *cls = (const wchar_t *)0x4A4A68;          // L"Winamp v1.x"
  if (wcsncmp(cls, L"Winamp v1.x", 11) != 0) return false;
  return true;
}

static void ListInsert(SnapNode *n) {
  CRITICAL_SECTION *cs = (CRITICAL_SECTION *)SNAP_LOCK;
  EnterCriticalSection(cs);
  n->next = *(SnapNode **)SNAP_HEAD;
  *(SnapNode **)SNAP_HEAD = n;
  (*(int *)SNAP_COUNT)++;
  LeaveCriticalSection(cs);
}

static void ListRemove(SnapNode *n) {
  CRITICAL_SECTION *cs = (CRITICAL_SECTION *)SNAP_LOCK;
  EnterCriticalSection(cs);
  SnapNode **pp = (SnapNode **)SNAP_HEAD;
  while (*pp) {
    if (*pp == n) {
      *pp = n->next;
      (*(int *)SNAP_COUNT)--;
      break;
    }
    pp = &(*pp)->next;
  }
  LeaveCriticalSection(cs);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_MOVE:
    case WM_SIZE:
      if (g_node) GetWindowRect(h, &g_node->rect);
      return 0;
    case WM_DESTROY:
      if (g_node) {
        ListRemove(g_node);
        free(g_node);
        g_node = NULL;
      }
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

// 放在副屏（DISPLAY2: -2560..-2048 x 0..1152）
static const int TEST_X = -2180;
static const int TEST_Y = 200;
static const int TEST_W = 400;
static const int TEST_H = 220;

static HWND CreateTestWindow() {
  WNDCLASSW wc = {0};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = g_inst;
  wc.lpszClassName = L"NESnapTest";
  wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  wc.hbrBackground = (HBRUSH)GetStockObject(DKGRAY_BRUSH);
  RegisterClassW(&wc);

  HWND h = CreateWindowExW(WS_EX_TOOLWINDOW,
                           L"NESnapTest", L"NE Snap Test",
                           WS_POPUP | WS_CAPTION | WS_SYSMENU,
                           TEST_X, TEST_Y, TEST_W, TEST_H,
                           NULL, NULL, g_inst, NULL);
  if (!h) {
    Log("[nesnap] CreateWindow failed err=%lu", GetLastError());
    return NULL;
  }
  ShowWindow(h, SW_SHOW);
  UpdateWindow(h);
  return h;
}

static int Init() {
  if (!VersionOk()) {
    Log("[nesnap] version check FAILED, abort");
    return 1;
  }
  g_winamp = FindWindowW(L"Winamp v1.x", NULL);
  Log("[nesnap] init: winamp=0x%p head=0x%08X count=%d",
      g_winamp, *(DWORD *)SNAP_HEAD, *(int *)SNAP_COUNT);

  g_hwnd = CreateTestWindow();
  if (!g_hwnd) return 1;

  g_node = (SnapNode *)calloc(1, sizeof(SnapNode));
  if (!g_node) return 1;
  g_node->hwnd = g_hwnd;
  g_node->flags = 0;
  GetWindowRect(g_hwnd, &g_node->rect);

  ListInsert(g_node);
  Log("[nesnap] node inserted: hwnd=0x%p node=0x%p rect=[%ld,%ld,%ld,%ld] count=%d",
      g_hwnd, g_node, g_node->rect.left, g_node->rect.top,
      g_node->rect.right, g_node->rect.bottom, *(int *)SNAP_COUNT);

  // 端到端探针：在 winamp.exe 进程内直接调用 SnapAll。
  // 探针左边距测试窗右边缘 5px，且与测试窗在 Y 轴重叠。
  // 预期 left 从 -1775 被吸到 -1780（测试窗右边缘）。
  RECT probe = {
      TEST_X + TEST_W + 5,
      TEST_Y + 110,
      TEST_X + TEST_W + 5 + 360,
      TEST_Y + 110 + 186,
  };
  LONG beforeLeft = probe.left;
  LONG beforeTop = probe.top;
  typedef void (__cdecl *SnapAllFn)(RECT *, HWND);
  ((SnapAllFn)SNAP_ALL)(&probe, g_winamp);
  Log("[nesnap] snap probe visible=%d self=0x%p before=[%ld,%ld] after=[%ld,%ld] moved=%d",
      IsWindowVisible(g_hwnd), g_winamp, beforeLeft, beforeTop,
      probe.left, probe.top,
      (probe.left != beforeLeft || probe.top != beforeTop));

  // 摘链自检：移除并释放节点后，同样位置的探针不应再被吸附。
  SnapNode *removed = g_node;
  ListRemove(removed);
  g_node = NULL;
  free(removed);

  RECT probeAfterRemove = {
      TEST_X + TEST_W + 5,
      TEST_Y + 110,
      TEST_X + TEST_W + 5 + 360,
      TEST_Y + 110 + 186,
  };
  beforeLeft = probeAfterRemove.left;
  beforeTop = probeAfterRemove.top;
  ((SnapAllFn)SNAP_ALL)(&probeAfterRemove, g_winamp);
  Log("[nesnap] remove probe before=[%ld,%ld] after=[%ld,%ld] moved=%d count=%d",
      beforeLeft, beforeTop, probeAfterRemove.left, probeAfterRemove.top,
      (probeAfterRemove.left != beforeLeft || probeAfterRemove.top != beforeTop),
      *(int *)SNAP_COUNT);

  // 重新挂回，保留窗口供真实拖动验证与退出摘链测试。
  g_node = (SnapNode *)calloc(1, sizeof(SnapNode));
  if (!g_node) return 1;
  g_node->hwnd = g_hwnd;
  g_node->flags = 0;
  GetWindowRect(g_hwnd, &g_node->rect);
  ListInsert(g_node);
  Log("[nesnap] node reinserted: hwnd=0x%p node=0x%p rect=[%ld,%ld,%ld,%ld] count=%d",
      g_hwnd, g_node, g_node->rect.left, g_node->rect.top,
      g_node->rect.right, g_node->rect.bottom, *(int *)SNAP_COUNT);
  return 0;
}

static void Quit() {
  Log("[nesnap] quit");
  if (g_node) {
    ListRemove(g_node);
    free(g_node);
    g_node = NULL;
  }
  if (g_hwnd) {
    DestroyWindow(g_hwnd);
    g_hwnd = NULL;
  }
}

static void Config() {
  Log("[nesnap] config");
}

static GPP g_gpp = {
    GPPHDR_VER, "NE Snap Test", Init, Config, Quit, NULL, NULL,
};

extern "C" __declspec(dllexport) GPP *winampGetGeneralPurposePlugin(void) {
  Log("[nesnap] export queried, ver=0x%X", g_gpp.version);
  g_gpp.hDllInstance = g_inst;
  return &g_gpp;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_inst = inst;
    Log("[nesnap] DllMain attach inst=0x%p", inst);
  }
  return TRUE;
}
