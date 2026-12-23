#include "login_dialog.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <unknwn.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include <wrl.h>

#include "WebView2.h"
#include "session.h"
#include "util.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace necloud {
namespace {

constexpr wchar_t kLoginClass[] = L"NECloud.LoginWindow";
constexpr UINT_PTR kPollTimer = 1;
constexpr int kPollMilliseconds = 1200;
constexpr int kMaxPolls = 300;  // 约 6 分钟
constexpr int kEditId = 1001;
constexpr int kOkId = 1002;

struct LoginWindow {
  HWND hwnd = nullptr;
  HWND owner = nullptr;
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> webview;
  ComPtr<ICoreWebView2CookieManager> cookie_manager;
  std::string baseline_music_u;  // 打开窗口时已保存会话的 MUSIC_U
  bool completed = false;
  bool fallback = false;
  bool logged_cookies = false;
  bool noted_same_session = false;
  int polls = 0;
};

std::mutex g_mutex;
HWND g_window = nullptr;
std::thread g_thread;
std::atomic<bool> g_running{false};
bool g_close_requested = false;

std::wstring UserDataFolder() {
  std::wstring appdata = AppDataWinampDirectory();
  if (appdata.empty()) return {};
  std::wstring dir = appdata + L"\\webview2";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

void BroadcastSessionChanged() {
  PostMessageW(HWND_BROADCAST, SessionChangedMessage(), 0, 0);
}

bool ParseCookieText(const std::wstring& text, std::string* cookie) {
  std::wstring trimmed = text;
  while (!trimmed.empty() &&
         (trimmed.back() == L'\r' || trimmed.back() == L'\n' ||
          trimmed.back() == L' ')) {
    trimmed.pop_back();
  }
  if (trimmed.find(L"MUSIC_U=") == std::wstring::npos) return false;
  *cookie = WideToUtf8(trimmed);
  return true;
}

std::string CookieField(const std::string& cookie, const char* name) {
  std::string key = std::string(name) + "=";
  size_t pos = cookie.find(key);
  if (pos == std::string::npos) return {};
  size_t start = pos + key.size();
  size_t end = cookie.find(';', start);
  if (end == std::string::npos) end = cookie.size();
  return cookie.substr(start, end - start);
}

void CompleteLogin(LoginWindow* state, const std::string& cookie) {
  if (state->completed) return;
  if (!SaveSession(cookie)) {
    MessageBoxW(state->hwnd, L"登录成功，但会话保存失败。", L"NECloud",
                MB_ICONERROR);
    return;
  }
  state->completed = true;
  BroadcastSessionChanged();
  PostMessageW(state->hwnd, WM_CLOSE, 0, 0);
}

void ShowPasteFallback(LoginWindow* state) {
  state->fallback = true;
  RECT rect = {};
  GetClientRect(state->hwnd, &rect);
  CreateWindowExW(0, L"STATIC",
                  L"未检测到 WebView2 运行时。\r\n"
                  L"已打开系统浏览器，请登录 music.163.com，按 F12 → Network，"
                  L"复制任意请求的 Cookie 请求头，粘贴到下面：",
                  WS_CHILD | WS_VISIBLE | SS_LEFT, 12, 12, rect.right - 24, 64,
                  state->hwnd, nullptr, nullptr, nullptr);
  CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                  WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                      ES_AUTOVSCROLL,
                  12, 80, rect.right - 24, rect.bottom - 140, state->hwnd,
                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditId)),
                  nullptr, nullptr);
  CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                  rect.right - 110, rect.bottom - 46, 90, 30, state->hwnd,
                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(kOkId)), nullptr,
                  nullptr);
  ShellExecuteW(nullptr, L"open", L"https://music.163.com/", nullptr, nullptr,
                SW_SHOWNORMAL);
}

void OnCookies(LoginWindow* state, ICoreWebView2CookieList* list) {
  if (!list || state->completed) return;
  UINT count = 0;
  list->get_Count(&count);
  if (!state->logged_cookies) {
    state->logged_cookies = true;
    Log("[login] cookie poll ok, visible count=%u", count);
  }
  std::wstring joined;
  std::wstring music_u;
  bool has_music_u = false;
  for (UINT i = 0; i < count; ++i) {
    ComPtr<ICoreWebView2Cookie> cookie;
    if (FAILED(list->GetValueAtIndex(i, &cookie)) || !cookie) continue;
    LPWSTR name = nullptr;
    LPWSTR value = nullptr;
    if (FAILED(cookie->get_Name(&name)) || FAILED(cookie->get_Value(&value))) {
      CoTaskMemFree(name);
      CoTaskMemFree(value);
      continue;
    }
    if (name && value) {
      if (_wcsicmp(name, L"MUSIC_U") == 0 && *value) {
        has_music_u = true;
        music_u = value;
      }
      joined += name;
      joined += L'=';
      joined += value;
      joined += L"; ";
    }
    CoTaskMemFree(name);
    CoTaskMemFree(value);
  }
  if (!has_music_u) return;
  // 打开窗口时已经登录同一账号：保留旧会话，等用户真正换号（MUSIC_U 变化）再接收。
  if (!state->baseline_music_u.empty() &&
      WideToUtf8(music_u) == state->baseline_music_u) {
    if (!state->noted_same_session) {
      state->noted_same_session = true;
      Log("[login] same session detected, waiting for account switch");
    }
    return;
  }
  if (joined.size() >= 2) joined.resize(joined.size() - 2);
  std::string cookie;
  if (!ParseCookieText(joined, &cookie)) return;
  Log("[login] captured session cookies count=%u", count);
  CompleteLogin(state, cookie);
}

void BeginCookiePoll(LoginWindow* state) {
  if (!state->webview || state->completed) return;
  if (!state->cookie_manager) {
    ComPtr<ICoreWebView2_2> webview2;
    if (FAILED(state->webview.As(&webview2)) || !webview2) {
      Log("[login] CookieManager unavailable");
      return;
    }
    if (FAILED(webview2->get_CookieManager(&state->cookie_manager)) ||
        !state->cookie_manager) {
      Log("[login] get_CookieManager failed");
      return;
    }
  }
  state->cookie_manager->GetCookies(
      L"https://music.163.com",
      Callback<ICoreWebView2GetCookiesCompletedHandler>(
          [state](HRESULT result, ICoreWebView2CookieList* list) -> HRESULT {
            if (SUCCEEDED(result)) OnCookies(state, list);
            return S_OK;
          })
          .Get());
}

void SetupWebView(LoginWindow* state) {
  std::wstring folder = UserDataFolder();
  HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, folder.empty() ? nullptr : folder.c_str(), nullptr,
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [state](HRESULT result,
                  ICoreWebView2Environment* environment) -> HRESULT {
            if (FAILED(result) || !environment) {
              Log("[login] environment failed hr=0x%08lx",
                  static_cast<unsigned long>(result));
              ShowPasteFallback(state);
              return S_OK;
            }
            environment->CreateCoreWebView2Controller(
                state->hwnd,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [state](HRESULT result2,
                            ICoreWebView2Controller* controller) -> HRESULT {
                      if (FAILED(result2) || !controller) {
                        Log("[login] controller failed hr=0x%08lx",
                            static_cast<unsigned long>(result2));
                        ShowPasteFallback(state);
                        return S_OK;
                      }
                      state->controller = controller;
                      state->controller->get_CoreWebView2(&state->webview);
                      RECT bounds = {};
                      GetClientRect(state->hwnd, &bounds);
                      state->controller->put_Bounds(bounds);
                      state->controller->put_IsVisible(TRUE);
                      if (state->webview) {
                        state->webview->Navigate(L"https://music.163.com/#/login");
                      }
                      SetTimer(state->hwnd, kPollTimer, kPollMilliseconds,
                               nullptr);
                      return S_OK;
                    })
                    .Get());
            return S_OK;
          })
          .Get());
  if (FAILED(hr)) {
    Log("[login] CreateCoreWebView2Environment failed hr=0x%08lx",
        static_cast<unsigned long>(hr));
    ShowPasteFallback(state);
  }
}

void LayoutWebView(LoginWindow* state) {
  if (!state->controller) return;
  RECT bounds = {};
  GetClientRect(state->hwnd, &bounds);
  state->controller->put_Bounds(bounds);
}

LRESULT CALLBACK LoginWndProc(HWND hwnd, UINT message, WPARAM wparam,
                              LPARAM lparam) {
  auto* state =
      reinterpret_cast<LoginWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_CREATE: {
      auto* created = reinterpret_cast<LoginWindow*>(
          reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
      created->hwnd = hwnd;
      SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(created));
      std::string saved;
      if (LoadSession(&saved)) {
        created->baseline_music_u = CookieField(saved, "MUSIC_U");
      }
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_window = hwnd;
      }
      SetupWebView(created);
      return 0;
    }
    case WM_SIZE:
      if (state) LayoutWebView(state);
      return 0;
    case WM_TIMER:
      if (state && wparam == kPollTimer) {
        if (++state->polls > kMaxPolls) {
          Log("[login] timeout");
          DestroyWindow(hwnd);
          return 0;
        }
        BeginCookiePoll(state);
      }
      return 0;
    case WM_COMMAND:
      if (state && LOWORD(wparam) == kOkId) {
        wchar_t buffer[8192] = {};
        GetDlgItemTextW(hwnd, kEditId, buffer, _countof(buffer));
        std::string cookie;
        if (!ParseCookieText(buffer, &cookie)) {
          MessageBoxW(hwnd, L"Cookie 中缺少 MUSIC_U，请重新复制完整请求头。",
                      L"NECloud", MB_ICONWARNING);
          return 0;
        }
        CompleteLogin(state, cookie);
      }
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kPollTimer);
      if (state) {
        if (state->controller) {
          state->controller->Close();
          state->controller.Reset();
        }
        state->webview.Reset();
        state->cookie_manager.Reset();
        delete state;
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      PostQuitMessage(0);
      return 0;
    case WM_APP + 1:
      SetForegroundWindow(hwnd);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

void LoginThread(HWND owner) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  WNDCLASSEXW window_class = {};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = LoginWndProc;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  window_class.lpszClassName = kLoginClass;
  RegisterClassExW(&window_class);

  auto* state = new LoginWindow();
  state->owner = owner;
  // 在 Winamp 所在的显示器上居中，避免多屏时弹到另一块屏幕。
  RECT work = {};
  HMONITOR monitor =
      MonitorFromWindow(owner ? owner : nullptr, MONITOR_DEFAULTTONEAREST);
  MONITORINFO monitor_info = {};
  monitor_info.cbSize = sizeof(monitor_info);
  if (GetMonitorInfoW(monitor, &monitor_info)) {
    work = monitor_info.rcWork;
  } else {
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  }
  int width = 960;
  int height = 720;
  if (work.right - work.left < width) width = work.right - work.left;
  if (work.bottom - work.top < height) height = work.bottom - work.top;
  HWND hwnd = CreateWindowExW(
      WS_EX_APPWINDOW, kLoginClass, L"第三方账号登录 - NECloud",
      WS_OVERLAPPEDWINDOW, work.left + (work.right - work.left - width) / 2,
      work.top + (work.bottom - work.top - height) / 2, width, height, owner,
      nullptr, GetModuleHandleW(nullptr), state);
  if (!hwnd) {
    delete state;
    CoUninitialize();
    g_running.store(false);
    return;
  }

  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_close_requested) PostMessageW(hwnd, WM_CLOSE, 0, 0);
  }

  MSG message = {};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_window = nullptr;
    g_running.store(false);
  }
  CoUninitialize();
}

}  // namespace

bool IsLoginWindowOpen() { return g_running.load(); }

void CloseLoginWindow() {
  HWND window = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_close_requested = true;
    window = g_window;
  }
  if (window) PostMessageW(window, WM_CLOSE, 0, 0);
}

void ShutdownLoginWindow() {
  CloseLoginWindow();
  std::thread thread;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_thread.joinable()) thread = std::move(g_thread);
  }
  if (thread.joinable()) thread.join();
}

void OpenLoginWindow(HWND owner) {
  std::thread previous;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_running.load() && g_window) {
      PostMessageW(g_window, WM_APP + 1, 0, 0);
      return;
    }
    if (g_thread.joinable()) previous = std::move(g_thread);
  }
  if (previous.joinable()) previous.join();

  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_running.load() && g_window) {
    PostMessageW(g_window, WM_APP + 1, 0, 0);
    return;
  }
  g_close_requested = false;
  g_running.store(true);
  g_thread = std::thread(LoginThread, owner);
}

}  // namespace necloud
