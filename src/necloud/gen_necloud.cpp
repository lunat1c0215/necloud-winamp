#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <new>

#include "../common/config.h"
#include "../sdk/gen.h"
#include "login_dialog.h"
#include "netease.h"
#include "server.h"
#include "session.h"
#include "util.h"

namespace {

using namespace necloud;

NeteaseClient* g_client = nullptr;
HttpServer* g_server = nullptr;
HINSTANCE g_instance = nullptr;
HWND g_hidden_window = nullptr;
extern winampGeneralPurposePlugin g_plugin;

UINT FmStopMessage() {
  static const UINT message = RegisterWindowMessageW(L"NECloud.FmStop");
  return message;
}

void ReloadCookie() {
  if (!g_client) return;
  std::string cookie;
  if (LoadSession(&cookie) && g_client->SetCookie(cookie)) {
    Log("[necloud] session reloaded after login");
  } else {
    Log("[necloud] session reload failed");
  }
}

LRESULT CALLBACK HiddenWndProc(HWND hwnd, UINT message, WPARAM wparam,
                               LPARAM lparam) {
  try {
    if (message == kOpenLoginMessage) {
      OpenLoginWindow(g_plugin.hwndParent ? g_plugin.hwndParent : hwnd);
      return 0;
    }
    if (message == SessionChangedMessage()) {
      ReloadCookie();
      return 0;
    }
    if (message == config::ConfigChangedMessage()) {
      config::Reload();
      SetLogLevel(static_cast<LogLevel>(config::Current()->log_level));
      Log("[config] reloaded from settings dialog");
      return 0;
    }
  } catch (const std::exception& e) {
    LogError("[fault] hidden wndproc msg=0x%04X: %s", message, e.what());
  } catch (...) {
    LogError("[fault] hidden wndproc msg=0x%04X: unknown", message);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void CreateHiddenWindow() {
  WNDCLASSEXW window_class = {};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = HiddenWndProc;
  window_class.hInstance = g_instance;
  window_class.lpszClassName = kHiddenWindowClass;
  RegisterClassExW(&window_class);
  g_hidden_window =
      CreateWindowExW(0, kHiddenWindowClass, L"NECloud", WS_POPUP, 0, 0, 0, 0,
                      nullptr, nullptr, g_instance, nullptr);
}

int InitImpl() {
  Log("[necloud] init");
  config::EnsureFile();
  CreateHiddenWindow();
  g_client = new (std::nothrow) NeteaseClient();
  if (!g_client) {
    Log("[necloud] client allocation failed");
    return 1;
  }
  std::string error;
  if (!g_client->LoadCookie(&error)) {
    Log("[necloud] cookie unavailable: %s", error.c_str());
  }
  g_server = new (std::nothrow) HttpServer(g_client);
  if (!g_server) {
    Log("[necloud] server allocation failed");
    delete g_client;
    g_client = nullptr;
    return 1;
  }
  if (!g_server->Start(0, &error)) {
    Log("[necloud] server start failed: %s", error.c_str());
    delete g_server;
    g_server = nullptr;
    return 1;
  }
  Log("[necloud] native source ready at http://127.0.0.1:%d/",
      g_server->port());
  return 0;
}

int Init() {
  try {
    return InitImpl();
  } catch (const std::exception& e) {
    LogError("[fault] init: %s", e.what());
  } catch (...) {
    LogError("[fault] init: unknown");
  }
  return 1;
}

void Config() {
  try {
    Log("[necloud] config requested");
    OpenLoginWindow(g_plugin.hwndParent);
  } catch (const std::exception& e) {
    LogError("[fault] config: %s", e.what());
  } catch (...) {
    LogError("[fault] config: unknown");
  }
}

void QuitImpl() {
  Log("[necloud] quit");
  // ML 插件负责把私人 FM 的 shuffle/repeat 恢复回去；在 Winamp 保存设置前
  // 同步通知它，避免退出后把 FM 临时状态写进用户配置。
  if (HWND ml = FindWindowW(L"NECloud.MediaLibrary.MessageWindow", nullptr)) {
    DWORD_PTR result = 0;
    SendMessageTimeoutW(ml, FmStopMessage(), 0, 0, SMTO_ABORTIFHUNG, 2000,
                        &result);
  }
  if (g_server) {
    g_server->Stop();
    delete g_server;
    g_server = nullptr;
  }
  delete g_client;
  g_client = nullptr;
  ShutdownLoginWindow();
  if (g_hidden_window) {
    DestroyWindow(g_hidden_window);
    g_hidden_window = nullptr;
  }
  UnregisterClassW(kHiddenWindowClass, g_instance);
}

void Quit() {
  try {
    QuitImpl();
  } catch (const std::exception& e) {
    LogError("[fault] quit: %s", e.what());
  } catch (...) {
    LogError("[fault] quit: unknown");
  }
}

winampGeneralPurposePlugin g_plugin = {
    GPPHDR_VER,
    const_cast<char*>("NECloud native source 0.1"),
    Init,
    Config,
    Quit,
    nullptr,
    nullptr,
};

}  // namespace

extern "C" __declspec(dllexport) winampGeneralPurposePlugin*
winampGetGeneralPurposePlugin() {
  try {
    g_plugin.hwndParent = FindWindowW(L"Winamp v1.x", nullptr);
    g_plugin.hDllInstance = g_instance;
  } catch (...) {
    LogError("[fault] winampGetGeneralPurposePlugin");
  }
  return &g_plugin;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_instance = instance;
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
