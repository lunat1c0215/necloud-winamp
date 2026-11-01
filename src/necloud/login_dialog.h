#pragma once

#include <windows.h>

namespace necloud {

// 在独立的 STA 线程打开登录窗口；窗口已存在时只前置，不重复创建。
void OpenLoginWindow(HWND owner);
bool IsLoginWindowOpen();
void CloseLoginWindow();
// 请求关闭并等待登录线程退出；插件 quit 时调用，避免 DLL 卸载后线程仍在执行。
void ShutdownLoginWindow();

// 登录成功后广播（注册消息），供媒体库插件刷新。
inline UINT SessionChangedMessage() {
  static UINT message = RegisterWindowMessageW(L"NECloud.SessionChanged");
  return message;
}
constexpr wchar_t kHiddenWindowClass[] = L"NECloud.HiddenWindow";
constexpr UINT kOpenLoginMessage = WM_APP + 0x61;

}  // namespace necloud
