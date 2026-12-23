#include <cassert>
#include <cstdio>

#include "downloads.cpp"
using namespace downloads;
int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  fs::path root = fs::absolute(argv[1]);
  fs::create_directories(root);
  queue = (root / L"test.json").wstring();
  auto ini = (root / L"test.ini").wstring();
  SetEnvironmentVariableW(L"NECLOUD_INI_PATH", ini.c_str());
  assert(atomicText(
      ini,
      "[downloads]\r\npath=" + WideToUtf8(root.wstring()) + "\r\nprefer=1\r\n",
      true));
  assert(clean(L"CON") == L"_CON" && clean(L"../x?. ") == L".._x_");
  Track song{2665971, L"Pop 5", L"Gas", L"Pop", {}};
  int quality = argc > 3 ? 4 : 1;
  assert(Add({song, song}, quality) == 1);
  assert(Add({song}, quality) == 0);
  jobs.front()->state = Paused;
  persist();
  jobs.clear();
  restore();
  assert(jobs.size() == 1 && jobs[0]->state == Paused &&
         jobs[0]->quality == quality);
  puts("PASS: sanitize, duplicate, paused queue restore");
  if (argc < 3) return 0;
  auto p = jobs.front();
  online = true;
  p->state = Active;
  pool.emplace_back([] { worker(0); });
  {
    Lock l(mu);
    p->state = Waiting;
    changed();
  }
  for (int i = 0; i < 2000; ++i) {
    Sleep(10);
    Lock l(mu);
    if (p->state == Failed || p->state == Done) break;
    if (p->bytes > 0 && p->bytes < p->size) {
      p->halt = true;
      p->state = Paused;
      break;
    }
  }
  {
    Lock l(mu);
    stopping = true;
    changed();
  }
  pool.front().join();
  pool.clear();
  printf("pause: state=%d offset=%llu total=%llu\n", p->state, p->bytes.load(),
         p->size.load());
  if (p->state != Paused) return 3;
  persist();
  jobs.clear();
  restore();
  stopping = false;
  online = true;
  p = jobs.at(0);
  if (p->state != Paused) return 4;
  p->state = Active;
  W tmp, work;
  try {
    run(*p, tmp, work);
  } catch (const wchar_t* e) {
    printf("error: %s\n", WideToUtf8(e).c_str());
    return 5;
  }
  if (p->state != Done || !fs::is_regular_file(p->file) ||
      Local(song.id) != p->file)
    return 6;
  persist();
  jobs.clear();
  restore();
  assert(jobs.at(0)->state == Done && jobs.at(0)->file == p->file);
  printf(
      "PASS: resume, checksum, completion, local playback path, %llu bytes\n",
      p->bytes.load());
}
