#include "session.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dpapi.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "util.h"

namespace necloud {
namespace {

constexpr char kMagic[4] = {'N', 'E', 'C', 'S'};
constexpr char kVersion = 1;
const char kEntropy[] = "NECloud.session.v1";

DATA_BLOB EntropyBlob() {
  DATA_BLOB blob = {};
  blob.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);
  blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
  return blob;
}

bool ReadAll(const std::wstring& path, std::string* out) {
  if (!out) return false;
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                             nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size = {};
  if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
      size.QuadPart > 1024 * 1024) {
    CloseHandle(file);
    return false;
  }
  out->resize(static_cast<size_t>(size.QuadPart));
  DWORD read = 0;
  BOOL ok = ReadFile(file, out->data(), static_cast<DWORD>(out->size()), &read,
                     nullptr);
  CloseHandle(file);
  if (!ok || read != out->size()) {
    out->clear();
    return false;
  }
  return true;
}

bool WriteAllAtomic(const std::wstring& path, const std::string& data) {
  std::wstring temp = path + L".tmp";
  HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  BOOL ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()),
                      &written, nullptr);
  FlushFileBuffers(file);
  CloseHandle(file);
  if (!ok || written != static_cast<DWORD>(data.size())) {
    DeleteFileW(temp.c_str());
    return false;
  }
  if (!MoveFileExW(temp.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(temp.c_str());
    return false;
  }
  return true;
}

}  // namespace

std::wstring SessionPath() {
  std::wstring appdata = AppDataWinampDirectory();
  if (appdata.empty()) return {};
  return appdata + L"\\necloud.session";
}

bool SaveSession(const std::string& cookie) {
  if (cookie.empty()) return false;
  std::wstring path = SessionPath();
  if (path.empty()) return false;

  DATA_BLOB input = {};
  input.cbData = static_cast<DWORD>(cookie.size());
  input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(cookie.data()));
  DATA_BLOB entropy = EntropyBlob();
  DATA_BLOB output = {};
  if (!CryptProtectData(&input, L"NECloud session", &entropy, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &output)) {
    Log("[session] CryptProtectData failed: %s",
        Win32ErrorText(GetLastError()).c_str());
    return false;
  }
  std::string file;
  file.append(kMagic, sizeof(kMagic));
  file.push_back(kVersion);
  file.append(reinterpret_cast<const char*>(output.pbData), output.cbData);
  LocalFree(output.pbData);

  if (!WriteAllAtomic(path, file)) {
    Log("[session] write failed: %s", Win32ErrorText(GetLastError()).c_str());
    return false;
  }
  Log("[session] saved %zu bytes (encrypted)", cookie.size());
  return true;
}

bool LoadSession(std::string* cookie) {
  if (!cookie) return false;
  cookie->clear();
  std::wstring path = SessionPath();
  if (path.empty()) return false;
  std::string file;
  if (!ReadAll(path, &file)) return false;
  if (file.size() < sizeof(kMagic) + 1) return false;
  if (memcmp(file.data(), kMagic, sizeof(kMagic)) != 0) return false;
  if (file[sizeof(kMagic)] != kVersion) return false;

  DATA_BLOB input = {};
  input.cbData = static_cast<DWORD>(file.size() - sizeof(kMagic) - 1);
  input.pbData =
      reinterpret_cast<BYTE*>(file.data() + sizeof(kMagic) + 1);
  DATA_BLOB entropy = EntropyBlob();
  DATA_BLOB output = {};
  if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
    Log("[session] CryptUnprotectData failed: %s",
        Win32ErrorText(GetLastError()).c_str());
    return false;
  }
  cookie->assign(reinterpret_cast<const char*>(output.pbData), output.cbData);
  LocalFree(output.pbData);
  Log("[session] loaded %zu bytes", cookie->size());
  return true;
}

bool DeleteSession() {
  std::wstring path = SessionPath();
  if (path.empty()) return false;
  return DeleteFileW(path.c_str()) != FALSE;
}

}  // namespace necloud
