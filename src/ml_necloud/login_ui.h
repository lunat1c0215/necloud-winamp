#pragma once
#include <string>

namespace login_ui {
struct QualityCaps {
  bool ok = false;
  bool logged_in = false;
  bool vip = false;
  bool music_package = false;
  bool hires = false;
  std::wstring vip_expire;
  std::wstring hires_played;
};


// Shared by the tree and settings on the Winamp UI thread only.
struct Status {
  bool pending = false;
  bool blocked = false;
  bool expired = false;
  bool verified = false;
  bool signed_in = false;
  std::wstring title = L"正在检查登录状态…";
  std::wstring checked = L"尚未成功检查";
  QualityCaps caps;
  unsigned revision = 0;
};
inline Status status;
void Check();
void RequestCaps(long long song);
QualityCaps FetchCaps(long long song);
}  // namespace login_ui
