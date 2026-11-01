#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../netease.h"
#include "../server.h"

int main(int argc, char** argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 8799;
  int seconds = argc > 2 ? std::atoi(argv[2]) : 30;
  necloud::NeteaseClient client;
  std::string error;
  if (!client.LoadCookie(&error)) {
    std::printf("COOKIE_FAIL %s\n", error.c_str());
    return 1;
  }
  necloud::HttpServer server(&client);
  if (!server.Start(port, &error)) {
    std::printf("SERVER_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("PORT %d\n", server.port());
  std::fflush(stdout);
  Sleep(static_cast<DWORD>(seconds) * 1000);
  server.Stop();
  return 0;
}
