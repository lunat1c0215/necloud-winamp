#include <windows.h>

#include <cstdlib>

#include "../src/necloud/util.h"

int wmain(int argc, wchar_t** argv) {
  int count = argc > 1 ? _wtoi(argv[1]) : 10;
  bool auto_level = argc > 2 && _wcsicmp(argv[2], L"auto") == 0;
  if (!auto_level) necloud::SetLogLevel(necloud::LogLevel::Debug);
  for (int i = 0; i < count; ++i) {
    necloud::LogDebug("log-selftest debug %d", i);
    necloud::Log("log-selftest info %d", i);
    necloud::LogWarn("log-selftest warn %d", i);
    necloud::LogError("log-selftest error %d", i);
  }
  return 0;
}
