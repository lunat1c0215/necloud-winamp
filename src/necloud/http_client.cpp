#include "http_client.h"

#include <winhttp.h>

#include <algorithm>

#include "util.h"

#pragma comment(lib, "winhttp.lib")

namespace necloud {
namespace {

void CloseHandleIf(HINTERNET* handle) {
  if (*handle) {
    WinHttpCloseHandle(*handle);
    *handle = nullptr;
  }
}

HINTERNET OpenSession(std::string* error) {
  HINTERNET session =
      WinHttpOpen(L"NECloud/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    session = WinHttpOpen(L"NECloud/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  }
  if (!session) {
    if (error) *error = Win32ErrorText(GetLastError());
    return nullptr;
  }
  // resolve / connect / send / receive。
  // receive 是「两次收到数据之间的最长间隔」：音频流一旦连续 6 秒没有字节，
  // 基本就是 CDN 卡死，宁可断开重连（ServeSong 会用 Range 续传），
  // 也不要把 30 秒的静音交给用户。
  WinHttpSetTimeouts(session, 10000, 10000, 20000, 6000);
  DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect,
                   sizeof(redirect));
  return session;
}

bool PrepareRequest(const std::wstring& method, const std::wstring& url,
                    const std::vector<HttpHeader>& headers, HINTERNET* session,
                    HINTERNET* connection, HINTERNET* request,
                    std::wstring* path, std::string* error) {
  URL_COMPONENTS parts = {};
  parts.dwStructSize = sizeof(parts);
  parts.dwHostNameLength = static_cast<DWORD>(-1);
  parts.dwUrlPathLength = static_cast<DWORD>(-1);
  parts.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0,
                       &parts)) {
    if (error) *error = "WinHttpCrackUrl: " + Win32ErrorText(GetLastError());
    return false;
  }
  std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
  std::wstring target(parts.lpszUrlPath, parts.dwUrlPathLength);
  if (parts.dwExtraInfoLength) {
    target.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
  }
  if (target.empty()) target = L"/";
  if (path) *path = target;

  *session = OpenSession(error);
  if (!*session) return false;
  *connection =
      WinHttpConnect(*session, host.c_str(), parts.nPort, 0);
  if (!*connection) {
    if (error) *error = "WinHttpConnect: " + Win32ErrorText(GetLastError());
    return false;
  }
  DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
  *request = WinHttpOpenRequest(*connection, method.c_str(), target.c_str(),
                                nullptr, WINHTTP_NO_REFERER,
                                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!*request) {
    if (error) *error = "WinHttpOpenRequest: " + Win32ErrorText(GetLastError());
    return false;
  }
  for (const auto& header : headers) {
    std::wstring line = header.first + L": " + header.second;
    if (!WinHttpAddRequestHeaders(
            *request, line.c_str(), static_cast<DWORD>(line.size()),
            WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
      if (error) {
        *error = "WinHttpAddRequestHeaders: " + Win32ErrorText(GetLastError());
      }
      return false;
    }
  }
  return true;
}

bool SendAndReceive(HINTERNET request, const std::string& body,
                    std::string* error) {
  BOOL ok = WinHttpSendRequest(
      request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
      body.empty() ? WINHTTP_NO_REQUEST_DATA
                   : const_cast<char*>(body.data()),
      static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
  if (!ok) {
    if (error) *error = "WinHttpSendRequest: " + Win32ErrorText(GetLastError());
    return false;
  }
  if (!WinHttpReceiveResponse(request, nullptr)) {
    if (error) {
      *error = "WinHttpReceiveResponse: " + Win32ErrorText(GetLastError());
    }
    return false;
  }
  return true;
}

DWORD QueryStatus(HINTERNET request) {
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpQueryHeaders(request,
                           WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return 0;
  }
  return status;
}

unsigned long long QueryContentLength(HINTERNET request) {
  DWORD length = 0;
  DWORD size = sizeof(length);
  if (!WinHttpQueryHeaders(
          request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
          WINHTTP_HEADER_NAME_BY_INDEX, &length, &size,
          WINHTTP_NO_HEADER_INDEX)) {
    return 0;
  }
  return static_cast<unsigned long long>(length);
}

}  // namespace

bool HttpRequest(const std::wstring& method, const std::wstring& url,
                 const std::vector<HttpHeader>& headers,
                 const std::string& body, HttpResponse* response,
                 std::string* error) {
  if (!response) return false;
  *response = HttpResponse();
  HINTERNET session = nullptr;
  HINTERNET connection = nullptr;
  HINTERNET request = nullptr;
  if (!PrepareRequest(method, url, headers, &session, &connection, &request,
                      nullptr, error)) {
    CloseHandleIf(&request);
    CloseHandleIf(&connection);
    CloseHandleIf(&session);
    return false;
  }
  if (!SendAndReceive(request, body, error)) {
    CloseHandleIf(&request);
    CloseHandleIf(&connection);
    CloseHandleIf(&session);
    return false;
  }
  response->status = QueryStatus(request);
  response->content_length = QueryContentLength(request);
  char buffer[64 * 1024];
  for (;;) {
    DWORD read = 0;
    if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) {
      if (error) *error = "WinHttpReadData: " + Win32ErrorText(GetLastError());
      CloseHandleIf(&request);
      CloseHandleIf(&connection);
      CloseHandleIf(&session);
      return false;
    }
    if (read == 0) break;
    if (response->body.size() + read > 32 * 1024 * 1024) {
      if (error) *error = "HTTP response larger than 32 MiB";
      CloseHandleIf(&request);
      CloseHandleIf(&connection);
      CloseHandleIf(&session);
      return false;
    }
    response->body.append(buffer, read);
  }
  CloseHandleIf(&request);
  CloseHandleIf(&connection);
  CloseHandleIf(&session);
  return true;
}

HttpStream::~HttpStream() { Close(); }

void HttpStream::Close() {
  CloseHandleIf(&request_);
  CloseHandleIf(&connection_);
  CloseHandleIf(&session_);
  status_ = 0;
  content_length_ = 0;
}

bool HttpStream::Open(const std::wstring& method, const std::wstring& url,
                      const std::vector<HttpHeader>& headers,
                      std::string* error) {
  Close();
  if (!PrepareRequest(method, url, headers, &session_, &connection_, &request_,
                      nullptr, error)) {
    Close();
    return false;
  }
  if (!SendAndReceive(request_, std::string(), error)) {
    Close();
    return false;
  }
  status_ = QueryStatus(request_);
  content_length_ = QueryContentLength(request_);
  return true;
}

bool HttpStream::Read(void* buffer, DWORD capacity, DWORD* read,
                      std::string* error) {
  if (!request_ || !read) return false;
  if (!WinHttpReadData(request_, buffer, capacity, read)) {
    if (error) *error = "WinHttpReadData: " + Win32ErrorText(GetLastError());
    return false;
  }
  return true;
}

}  // namespace necloud
