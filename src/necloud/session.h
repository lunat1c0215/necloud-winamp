#pragma once

#include <string>

namespace necloud {

// %APPDATA%\Winamp\necloud.session
std::wstring SessionPath();

// 用 DPAPI（当前用户）加密保存 cookie 串，文件内容不含明文 MUSIC_U。
bool SaveSession(const std::string& cookie);
bool LoadSession(std::string* cookie);
bool DeleteSession();

}  // namespace necloud
