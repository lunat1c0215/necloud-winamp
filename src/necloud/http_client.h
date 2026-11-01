#pragma once

#include <windows.h>
#include <winhttp.h>

#include <string>
#include <utility>
#include <vector>

namespace necloud {

using HttpHeader = std::pair<std::wstring, std::wstring>;

struct HttpResponse {
  DWORD status = 0;
  unsigned long long content_length = 0;
  std::string body;
};

bool HttpRequest(const std::wstring& method, const std::wstring& url,
                 const std::vector<HttpHeader>& headers,
                 const std::string& body, HttpResponse* response,
                 std::string* error);

class HttpStream {
 public:
  HttpStream() = default;
  ~HttpStream();
  HttpStream(const HttpStream&) = delete;
  HttpStream& operator=(const HttpStream&) = delete;

  bool Open(const std::wstring& method, const std::wstring& url,
            const std::vector<HttpHeader>& headers, std::string* error);
  DWORD status() const { return status_; }
  unsigned long long content_length() const { return content_length_; }
  bool Read(void* buffer, DWORD capacity, DWORD* read, std::string* error);

 private:
  void Close();

  HINTERNET session_ = nullptr;
  HINTERNET connection_ = nullptr;
  HINTERNET request_ = nullptr;
  DWORD status_ = 0;
  unsigned long long content_length_ = 0;
};

}  // namespace necloud
