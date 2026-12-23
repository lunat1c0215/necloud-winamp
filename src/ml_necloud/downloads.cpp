#include "downloads.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "../common/config.h"
#include "../necloud/cover_cache.h"
#include "../necloud/http_client.h"
#include "../necloud/id3.h"
#include "../necloud/netease.h"
#include "../necloud/util.h"
#include "../sdk/ml.h"
#include "../third_party/cjson/cJSON.h"

namespace downloads {
using namespace necloud;
namespace fs = std::filesystem;
using W = std::wstring;
using S = std::string;
using Lock = std::lock_guard<std::mutex>;
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
namespace {
enum State { Waiting, Active, Paused, Failed, Done, Cancelled };
struct Job {
  Track song;
  int quality = 0;
  W base, file, error, actual, partial;
  State state = Waiting;
  bool busy = false;
  std::atomic<unsigned long long> size{0}, bytes{0}, speed{0};
  std::atomic<bool> halt{false};
};
using Ptr = std::shared_ptr<Job>;
std::vector<Ptr> jobs;
std::mutex mu;
std::condition_variable cv;
std::vector<std::thread> pool;
std::vector<W> imports;
std::atomic<bool> stopping{false}, online{false};
bool dirty = false;
int parallel = 3;
bool prefer = false;
HINSTANCE instance;
HWND library;
const wchar_t cls[] = L"NECloud.Downloads";
W queue;
W clean(W s) {
  for (auto& c : s)
    if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) c = L'_';
  if (s.size() > 74) s.resize(74);
  while (!s.empty() &&
         (s.back() == L'.' || s.back() == L' ' || IS_HIGH_SURROGATE(s.back())))
    s.pop_back();
  if (s.empty()) s = L"_";
  W stem = s.substr(0, s.find(L'.'));
  CharUpperBuffW(stem.data(), static_cast<DWORD>(stem.size()));
  if (stem == L"NUL" || stem == L"CON" || stem == L"AUX" || stem == L"PRN" ||
      (stem.size() == 4 &&
       (stem.substr(0, 3) == L"COM" || stem.substr(0, 3) == L"LPT")))
    s = L"_" + s;
  return s;
}
int level(const W& q) {
  for (int i = 1; i <= 5; ++i)
    if (q == levels[i]) return i;
  return 0;
}
cJSON* field(cJSON* o, const char* n) {
  return cJSON_GetObjectItemCaseSensitive(o, n);
}
W str(cJSON* o, const char* n) {
  auto p = cJSON_GetStringValue(field(o, n));
  return p ? Utf8ToWide(p) : W();
}
long long num(cJSON* o, const char* n) {
  auto a = field(o, n);
  return cJSON_IsNumber(a) && a->valuedouble >= 0 && a->valuedouble < 9e15
             ? static_cast<long long>(a->valuedouble)
             : 0;
}
bool atomicText(const W& path, const S& body, bool replace) {
  W temp = path + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(GetCurrentThreadId());
  if (WriteFileUtf8(temp, body) &&
      MoveFileExW(
          temp.c_str(), path.c_str(),
          MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
    return true;
  DeleteFileW(temp.c_str());
  return false;
}
void persist() {
  Json list(cJSON_CreateArray(), cJSON_Delete);
  {
    Lock l(mu);
    if (!dirty) return;
    dirty = false;
    for (auto& p : jobs) {
      if (p->state == Cancelled) continue;
      auto o = cJSON_CreateObject();
      cJSON_AddItemToArray(list.get(), o);
      auto put = [&](const char* key, const W& text) {
        cJSON_AddStringToObject(o, key, WideToUtf8(text).c_str());
      };
      cJSON_AddNumberToObject(o, "id", double(p->song.id));
      cJSON_AddNumberToObject(o, "quality", p->quality);
      cJSON_AddNumberToObject(o, "state", p->state);
      cJSON_AddNumberToObject(o, "size", double(p->size.load()));
      put("title", p->song.title);
      put("artist", p->song.artist);
      put("album", p->song.album);
      put("partial", p->partial);
      put("base", p->base);
      put("file", p->file);
      put("actual", p->actual);
      put("error", p->error);
    }
  }
  auto raw = cJSON_PrintUnformatted(list.get());
  if (!raw || !atomicText(queue, raw, true)) {
    Lock l(mu);
    dirty = true;
    LogError("[download] queue save failed");
  }
  if (raw) cJSON_free(raw);
}
void restore() {
  S data;
  if (!ReadFileUtf8(queue, &data)) return;
  Json list(cJSON_Parse(data.c_str()), cJSON_Delete);
  if (!cJSON_IsArray(list.get())) {
    LogError("[download] invalid queue");
    return;
  }
  for (auto o = list->child; o; o = o->next) {
    auto p = std::make_shared<Job>();
    p->song = {
        num(o, "id"), str(o, "title"), str(o, "artist"), str(o, "album"), {}};
    p->quality = int(num(o, "quality"));
    p->base = str(o, "base");
    p->file = str(o, "file");
    if (p->song.id <= 0 || p->quality < 1 || p->quality > 5 ||
        !fs::path(p->base).is_absolute())
      continue;
    p->partial = str(o, "partial");
    p->actual = str(o, "actual");
    p->error = str(o, "error");
    p->size = num(o, "size");
    auto st = num(o, "state");
    if (st == Done) {
      auto ext = fs::path(p->file).extension();
      if ((ext != L".mp3" && ext != L".flac") ||
          GetFileAttributesW(p->file.c_str()) == INVALID_FILE_ATTRIBUTES)
        continue;
      p->state = Done;
      p->bytes = p->size.load();
    } else if (st == Paused || st == Failed)
      p->state = State(st);
    jobs.push_back(p);
  }
}
void changed() {
  dirty = true;
  cv.notify_all();
}
struct Source {
  W url, md5, ext, label;
  long long size;
};
Source resolve(NeteaseClient& client, Job& j) {
  S raw, err;
  auto q = WideToUtf8(levels[j.quality]);
  S body = "{\"id\":\"" + std::to_string(j.song.id) + "\",\"level\":\"" + q +
           "\",\"encodeType\":\"" + (j.quality >= 4 ? "flac" : "mp3") +
           "\",\"csrf_token\":\"\"}";
  if (!client.RawWeApi("/weapi/song/enhance/download/url/v1", body, &raw, &err))
    throw L"下载接口请求失败";
  Json root(cJSON_Parse(raw.c_str()), cJSON_Delete);
  auto d = field(root.get(), "data");
  if (num(root.get(), "code") == 301 || num(d, "code") == 301) throw 301;
  auto trial = field(d, "freeTrialInfo");
  Source s{str(d, "url"), str(d, "md5"), str(d, "type"), str(d, "level"),
           num(d, "size")};
  if (num(root.get(), "code") != 200 || num(d, "code") != 200 ||
      num(d, "id") != j.song.id || s.url.empty() ||
      (trial && !cJSON_IsNull(trial)))
    throw L"此曲暂无下载权限";
  if (s.ext != L"mp3" && s.ext != L"flac") throw L"暂不支持此格式";
  if (s.size <= 0 || s.md5.size() != 32 ||
      s.md5.find_first_not_of(L"0123456789abcdefABCDEF") != W::npos)
    throw L"缺少文件校验信息";
  if (s.url.rfind(L"http://", 0) == 0) s.url.replace(0, 4, L"https");
  if (s.url.rfind(L"https://", 0) != 0) throw L"无效下载地址";
  if (int i = level(s.label)) s.label = labels[i];
  if (s.label.empty()) s.label = s.ext;
  return s;
}
bool valid(const W& path, const W& md5) {
  std::ifstream input(fs::path(path), std::ios::binary);
  HCRYPTPROV prov = 0;
  HCRYPTHASH hash = 0;
  if (!input || !CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES,
                                      CRYPT_VERIFYCONTEXT))
    return false;
  bool ok = CryptCreateHash(prov, CALG_MD5, 0, 0, &hash) != 0;
  char buf[65536];
  while (ok && input) {
    input.read(buf, sizeof(buf));
    if (input.gcount())
      ok = CryptHashData(hash, reinterpret_cast<BYTE*>(buf),
                         DWORD(input.gcount()), 0) != 0;
  }
  BYTE value[16];
  DWORD n = 16;
  ok = ok && input.eof() && CryptGetHashParam(hash, HP_HASHVAL, value, &n, 0);
  if (hash) CryptDestroyHash(hash);
  CryptReleaseContext(prov, 0);
  if (!ok) return false;
  wchar_t text[33]{};
  for (int i = 0; i < 16; i++)
    swprintf_s(text + 2 * i, 33 - 2 * i, L"%02x", value[i]);
  return !_wcsicmp(md5.c_str(), text);
}
bool interrupted(Job& j) { return stopping || j.halt || !online; }
void fetch(Job& j, const Source& s, const W& tmp) {
  auto total = static_cast<unsigned long long>(s.size);
  auto pos = fs::exists(tmp) ? fs::file_size(tmp) : 0;
  if (pos > total) pos = 0;
  j.size = total;
  j.bytes = pos;
  if (pos < total) {
    HttpStream stream;
    S e;
    std::vector<HttpHeader> h = {{L"Referer", L"https://music.163.com/"}};
    if (pos) h.emplace_back(L"Range", L"bytes=" + std::to_wstring(pos) + L"-");
    if (!stream.Open(L"GET", s.url, h, &e)) throw L"连接下载服务器失败";
    if (stream.status() == 200)
      pos = 0;
    else if (stream.status() != 206 || !pos)
      throw L"下载服务器拒绝请求";
    if (stream.content_length() && stream.content_length() != total - pos)
      throw L"文件长度异常";
    std::ofstream out(
        fs::path(tmp),
        std::ios::binary | (pos ? std::ios::app : std::ios::trunc));
    if (!out) throw L"无法创建临时文件";
    auto t = GetTickCount64(), begin = pos;
    while (!interrupted(j)) {
      char buf[65536];
      DWORD n = 0;
      if (!stream.Read(buf, sizeof(buf), &n, &e)) throw L"传输中断，可重试";
      if (!n) break;
      if (pos + n > total) throw L"响应超长";
      if (!out.write(buf, n)) throw L"写入失败，请检查磁盘";
      pos += n;
      j.bytes = pos;
      auto now = GetTickCount64();
      if (now - t > 350) {
        j.speed = (pos - begin) * 1000 / (now - t);
        t = now;
        begin = pos;
      }
    }
    out.close();
    if (interrupted(j)) return;
    if (!out || pos != total) throw L"文件不完整，可续传";
  }
  if (!valid(tmp, s.md5)) {
    DeleteFileW(tmp.c_str());
    throw L"文件校验失败";
  }
}
// Copy the compressed audio without re-encoding. Preserve existing FLAC blocks.
void be(S& b, unsigned n) {
  for (int k = 24; k >= 0; k -= 8) b += char(n >> k);
}
void le(S& b, unsigned n) {
  for (int k = 0; k <= 24; k += 8) b += char(n >> k);
}
bool tagged(const W& tmp, const W& target, const Track& song,
            const CoverBlob& art, bool tags, bool flac) {
  std::ifstream in(fs::path(tmp), std::ios::binary);
  std::ofstream out(fs::path(target), std::ios::binary | std::ios::trunc);
  if (!in || !out) return false;
  char h[10];
  if (!in.read(h, 10)) return false;
  S title = WideToUtf8(song.title), artist = WideToUtf8(song.artist),
    album = WideToUtf8(song.album);
  if (!flac) {
    if (!memcmp(h, "ID3", 3)) {
      unsigned skip = 0;
      for (int i = 6; i < 10; i++) skip = skip * 128 + (h[i] & 127);
      in.seekg(10 + skip + ((h[3] == 4 && (h[5] & 16)) ? 10 : 0));
    } else
      in.seekg(0);
    out << BuildId3Tag(title, artist, album, art.mime, art.data, song.year,
                       song.number);
  } else {
    if (memcmp(h, "fLaC", 4)) return false;
    in.seekg(4);
    out << "fLaC";
    auto block = [&](int type, const S& data, bool last = false) {
      if (data.size() > 0xffffff) throw L"元数据过大";
      out.put(char(type | (last ? 128 : 0)));
      for (int k = 16; k >= 0; k -= 8) out.put(char(data.size() >> k));
      out << data;
    };
    bool last = false, comment = false;
    while (!last) {
      if (!in.read(h, 4)) return false;
      last = (h[0] & 128) != 0;
      int type = h[0] & 127;
      size_t n = 0;
      for (int i = 1; i < 4; i++) n = n * 256 + (h[i] & 255);
      S data(n, '\0');
      if (!in.read(data.data(), n)) return false;
      if (type == 4) {
        comment = true;
        if (tags) continue;
      }
      if (type == 6 && !art.data.empty()) continue;
      block(type, data);
    }
    if (tags || !comment) {
      S data;
      le(data, 7);
      data += "NECloud";
      std::vector<S> fields{"TITLE=" + title, "ARTIST=" + artist,
                            "ALBUM=" + album};
      if (song.year > 0) fields.push_back("DATE=" + std::to_string(song.year));
      if (song.number > 0)
        fields.push_back("TRACKNUMBER=" + std::to_string(song.number));
      le(data, unsigned(fields.size()));
      for (auto& v : fields) {
        le(data, unsigned(v.size()));
        data += v;
      }
      block(4, data);
    }
    if (!art.data.empty()) {
      S data;
      be(data, 3);
      be(data, unsigned(art.mime.size()));
      data += art.mime;
      for (int i = 0; i < 5; i++) be(data, 0);
      be(data, unsigned(art.data.size()));
      data += art.data;
      block(6, data);
    }
    block(1, "", true);
  }
  out << in.rdbuf();
  out.close();
  return bool(out) && !in.bad();
}
void run(Job& j, W& tmp, W& work) {
  NeteaseClient client;
  S err;
  if (!client.LoadCookie(&err)) throw 301;
  auto s = resolve(client, j);
  {
    Lock l(mu);
    j.actual = s.label;
  }
  auto dir = fs::path(j.base).parent_path();
  fs::create_directories(dir);
  tmp = (dir / (L".necloud-" + std::to_wstring(j.song.id) + L"-" +
                std::to_wstring(j.quality) + L"-" + s.md5 + L".part"))
            .wstring();
  if (interrupted(j)) return;
  {
    Lock l(mu);
    j.partial = tmp;
    changed();
  }
  fetch(j, s, tmp);
  if (interrupted(j)) return;
  auto opt = Settings();
  CoverBlob art;
  S lyrics;
  Track meta = j.song;
  S url = WideToUtf8(meta.cover);
  if (opt.tags || (opt.cover && url.empty())) {
    SongInfo song;
    if (client.SongDetail(meta.id, &song, &err)) {
      meta.year = song.year;
      meta.number = song.track_number;
      if (meta.album.empty()) meta.album = Utf8ToWide(song.album);
      if (meta.artist.empty()) meta.artist = Utf8ToWide(song.artist);
      if (url.empty()) url = song.cover_url;
    }
  }
  if (opt.cover) {
    if (!GetOrFetchCover(j.song.id, url,
                         {{L"Referer", L"https://music.163.com/"}}, &art,
                         nullptr, &err))
      LogWarn("[download] cover unavailable id=%lld", j.song.id);
  }
  if (interrupted(j)) return;
  if (opt.lyrics)
    client.Lyric(j.song.id, &lyrics, nullptr, nullptr, nullptr, nullptr, &err);
  if (interrupted(j)) return;
  W ready = tmp;
  if (opt.tags || !art.data.empty()) {
    work = tmp + L".tag";
    if (!tagged(tmp, work, meta, art, opt.tags, s.ext == L"flac"))
      throw L"写入标签失败";
    ready = work;
  }
  W file;
  {
    Lock l(mu);
    if (interrupted(j)) return;
    for (int i = 0; i < 100; i++) {
      file =
          j.base + (i ? L" (" + std::to_wstring(i) + L")" : W()) + L"." + s.ext;
      if (MoveFileExW(ready.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH))
        break;
      auto e = GetLastError();
      if ((e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) || i == 99)
        throw L"保存失败，请检查目录或文件名";
    }
    j.file = file;
    j.state = Done;
    if (opt.library) imports.push_back(file);
    changed();
  }
  if (ready != tmp) DeleteFileW(tmp.c_str());
  auto lrc = fs::path(file).replace_extension(L".lrc").wstring();
  if (!lyrics.empty() && !fs::exists(lrc) && !atomicText(lrc, lyrics, false))
    LogWarn("[download] LRC save failed");
}
void worker(int index) {
  for (;;) {
    Ptr p;
    {
      std::unique_lock<std::mutex> l(mu);
      cv.wait(l, [&] {
        if (stopping) return true;
        if (online && index < parallel)
          for (auto& j : jobs)
            if (j->state == Waiting && !j->busy) {
              p = j;
              return true;
            }
        return false;
      });
      if (stopping) return;
      p->busy = true;
      p->halt = false;
      p->state = Active;
      p->speed = 0;
      p->error.clear();
    }
    W tmp, work, error;
    try {
      run(*p, tmp, work);
    } catch (int) {
      online = false;
      PostMessageW(FindWindowW(L"NECloud.MediaLibrary.MessageWindow", nullptr),
                   WM_APP + 0x75, 0, 0);
    } catch (const wchar_t* e) {
      error = e;
    } catch (...) {
      error = L"下载失败，请检查文件和网络";
    }
    if (!work.empty()) DeleteFileW(work.c_str());
    Lock l(mu);
    p->busy = false;
    p->speed = 0;
    if (p->state == Cancelled && !tmp.empty()) DeleteFileW(tmp.c_str());
    if (p->state == Active) {
      if (interrupted(*p))
        p->state = Waiting;
      else {
        p->state = Failed;
        p->error = error;
      }
    }
    changed();
  }
}
void writer() {
  for (;;) {
    std::unique_lock<std::mutex> l(mu);
    cv.wait(l, [] { return dirty || stopping; });
    if (stopping) return;
    l.unlock();
    persist();
    Sleep(180);
  }
}
}  // namespace
Options Settings() {
  Options o;
  auto read = [](const wchar_t* key) {
    return config::GetValue(L"downloads", key, L"");
  };
  o.directory = read(L"path");
  if (o.directory.empty()) {
    PWSTR music = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Music, 0, nullptr, &music))) {
      o.directory = W(music) + L"\\NECloud";
      CoTaskMemFree(music);
    }
  }
  o.quality = level(read(L"quality"));
  o.parallel = std::clamp(
      _wtoi(config::GetValue(L"downloads", L"parallel", L"3").c_str()), 1, 3);
  o.naming = std::clamp(_wtoi(read(L"naming").c_str()), 0, 2);
  o.artist = read(L"artist") == L"1";
  o.album = read(L"album") == L"1";
  o.lyrics = read(L"lyrics") != L"0";
  o.tags = read(L"tags") != L"0";
  o.cover = read(L"cover") != L"0";
  o.library = read(L"library") == L"1";
  o.prefer = read(L"prefer") == L"1";
  return o;
}
void Folder() {
  auto dir = Settings().directory;
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!ec)
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOW);
}
void Session(bool valid) {
  Lock l(mu);
  online = valid;
  if (!valid)
    for (auto& p : jobs)
      if (p->busy) p->halt = true;
  cv.notify_all();
}
void Reload() {
  auto opt = Settings();
  Lock l(mu);
  parallel = opt.parallel;
  prefer = opt.prefer;
  cv.notify_all();
}
void Tick() {
  std::vector<W> files;
  {
    Lock l(mu);
    files.swap(imports);
  }
  for (auto& file : files) {
    LMDB_FILE_ADD_INFOW info{file.data(), 1, -1};
    SendMessageW(library, WM_ML_IPC, reinterpret_cast<WPARAM>(&info),
                 ML_IPC_DB_ADDORUPDATEFILEW);
  }
}
W Local(long long id) {
  Lock l(mu);
  if (prefer)
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it)
      if ((*it)->song.id == id && (*it)->state == Done &&
          GetFileAttributesW((*it)->file.c_str()) != INVALID_FILE_ATTRIBUTES)
        return (*it)->file;
  return {};
}
int Add(const std::vector<Track>& tracks, int quality) {
  auto o = Settings();
  if (!quality) quality = o.quality;
  if (!quality) quality = level(Utf8ToWide(config::Current()->quality));
  if (quality < 1 || quality > 5 || !fs::path(o.directory).is_absolute())
    return -1;
  Lock l(mu);
  parallel = o.parallel;
  prefer = o.prefer;
  std::set<long long> seen;
  for (auto& p : jobs)
    if (p->quality == quality && p->state != Cancelled &&
        (p->state != Done ||
         GetFileAttributesW(p->file.c_str()) != INVALID_FILE_ATTRIBUTES))
      seen.insert(p->song.id);
  int added = 0;
  for (auto& t : tracks) {
    if (t.id <= 0 || !seen.insert(t.id).second) continue;
    auto p = std::make_shared<Job>();
    p->song = t;
    p->quality = quality;
    fs::path dir = o.directory;
    if (o.artist && !t.artist.empty()) dir /= clean(t.artist);
    if (o.album && !t.album.empty()) dir /= clean(t.album);
    W title = t.title.empty() ? std::to_wstring(t.id) : t.title;
    if (!t.artist.empty() && o.naming != 2)
      title = o.naming ? title + L" - " + t.artist : t.artist + L" - " + title;
    p->base = (dir / clean(title)).wstring();
    jobs.push_back(p);
    ++added;
  }
  changed();
  return added;
}

namespace {
std::set<HWND> views;
LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
}  // namespace
void Start(HINSTANCE h, HWND ml) {
  instance = h;
  library = ml;
  online = false;
  stopping = false;
  auto o = Settings();
  parallel = o.parallel;
  prefer = o.prefer;
  queue =
      (fs::path(config::IniPath()).parent_path() / L"necloud-downloads.json")
          .wstring();
  WNDCLASSW wc{};
  wc.lpfnWndProc = Proc;
  wc.hInstance = h;
  wc.lpszClassName = cls;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  RegisterClassW(&wc);
  restore();
  pool.emplace_back(writer);
  for (int i = 0; i < 3; ++i) pool.emplace_back(worker, i);
}
void Stop() {
  {
    Lock l(mu);
    stopping = true;
    cv.notify_all();
  }
  for (auto& t : pool)
    if (t.joinable()) t.join();
  pool.clear();
  persist();
  auto copy = views;
  for (auto h : copy)
    if (IsWindow(h)) DestroyWindow(h);
  UnregisterClassW(cls, instance);
  jobs.clear();
  imports.clear();
}

namespace {
struct Row {
  Ptr job;
  W cells[6];
  State state;
  W file;
};
struct Panel {
  int filter = 0;
  HWND list = nullptr, status = nullptr;
  LRESULT skin = 0;
  std::vector<Row> rows;
};
void refresh(Panel& p) {
  std::vector<Row> next;
  auto selected = ListView_GetNextItem(p.list, -1, LVNI_SELECTED);
  int restore = -1;
  {
    Lock l(mu);
    for (const auto& j : jobs) {
      State s = j->state;
      if (s == Cancelled || (p.filter == 1 && s > Paused) ||
          (p.filter == 2 && s != Done) || (p.filter == 3 && s != Failed))
        continue;
      if (selected >= 0 && size_t(selected) < p.rows.size() &&
          p.rows[selected].job == j)
        restore = int(next.size());
      Row row{};
      row.job = j;
      row.file = j->file;
      row.state = s;
      auto& a = row.cells;
      a[0] = j->song.title;
      if (!j->song.artist.empty()) a[0] += L" - " + j->song.artist;
      auto total = j->size.load(), bytes = j->bytes.load(),
           speed = j->speed.load();
      if (s == Waiting) a[1] = online ? L"等待中" : L"等待登录";
      if (s == Paused) a[1] = L"已暂停";
      if (s == Done) a[1] = L"已下载";
      if (s == Failed) a[1] = j->error;
      if (s == Active)
        a[1] = total ? (bytes == total
                            ? L"正在校验"
                            : std::to_wstring(bytes * 100 / total) + L"%")
                     : L"正在连接";
      a[2] = j->actual.empty() ? labels[j->quality] : j->actual;
      wchar_t text[64];
      if (total) {
        swprintf_s(text, L"%.1f MB", total / 1048576.);
        a[3] = text;
      }
      if (s == Active && speed && total > bytes) {
        swprintf_s(text, L"%.1f KB/s", speed / 1024.);
        a[4] = text;
        a[5] = std::to_wstring((total - bytes + speed - 1) / speed) + L" 秒";
      }
      next.push_back(std::move(row));
    }
  }
  bool resized = p.rows.size() != next.size();
  p.rows.swap(next);
  if (resized) {
    ListView_SetItemCountEx(p.list, int(p.rows.size()),
                            LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    ListView_SetItemState(p.list, -1, 0, LVIS_SELECTED);
    if (restore >= 0)
      ListView_SetItemState(p.list, restore, LVIS_SELECTED, LVIS_SELECTED);
  }
  InvalidateRect(p.list, nullptr, FALSE);
  W title = std::to_wstring(p.rows.size()) + L" 项  ·  右键管理，双击播放";
  SetWindowTextW(p.status, title.c_str());
}
void command(HWND h, Panel& p, int row, bool play) {
  if (row < 0 || size_t(row) >= p.rows.size()) return;
  auto r = p.rows[row];
  if (play && r.state == Done) {
    if (!fs::is_regular_file(r.file)) {
      MessageBoxW(h, L"文件已移动或删除", L"下载管理", MB_OK);
      return;
    }
    r.file.push_back(0);
    mlSendToWinampStruct send{};
    send.type = ML_TYPE_FILENAMESW;
    send.data = r.file.data();
    send.enqueue = 0;
    SendMessageW(library, WM_ML_IPC, reinterpret_cast<WPARAM>(&send),
                 ML_IPC_SENDTOWINAMP);
    return;
  }
  HMENU menu = CreatePopupMenu();
  if (r.state == Active || r.state == Waiting)
    AppendMenuW(menu, MF_STRING, 1, L"暂停");
  if (r.state == Paused || r.state == Failed)
    AppendMenuW(menu, MF_STRING, 2, r.state == Failed ? L"重试" : L"继续");
  if (r.state != Done)
    AppendMenuW(menu, MF_STRING, 3, L"取消下载");
  else {
    AppendMenuW(menu, MF_STRING, 4, L"播放");
    AppendMenuW(menu, MF_STRING, 5, L"打开所在文件夹");
    AppendMenuW(menu, MF_STRING, 3, L"移除记录（保留文件）");
  }
  POINT pt{};
  GetCursorPos(&pt);
  int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0,
                           h, nullptr);
  DestroyMenu(menu);
  if (!cmd || !IsWindow(h)) return;
  if (cmd == 4) {
    if (size_t(row) < p.rows.size() && p.rows[row].job == r.job)
      command(h, p, row, true);
    return;
  }
  if (cmd == 5) {
    ShellExecuteW(h, L"open", fs::path(r.file).parent_path().c_str(), nullptr,
                  nullptr, SW_SHOW);
    return;
  }
  {
    Lock l(mu);
    auto& j = *r.job;
    if (j.state == Done && r.state != Done) return;
    if (cmd == 1) {
      j.halt = true;
      j.state = Paused;
    }
    if (cmd == 2) {
      j.state = Waiting;
      j.error.clear();
    }
    if (cmd == 3) {
      j.halt = true;
      j.state = Cancelled;
      auto path = fs::path(j.partial);
      W prefix = L".necloud-" + std::to_wstring(j.song.id) + L"-" +
                 std::to_wstring(j.quality) + L"-";
      if (!j.busy && r.state != Done &&
          path.parent_path() == fs::path(j.base).parent_path() &&
          path.filename().wstring().rfind(prefix, 0) == 0 &&
          path.extension() == L".part")
        DeleteFileW(j.partial.c_str());
    }
    changed();
  }
  refresh(p);
}
LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  auto p = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  try {
    if (msg == WM_CREATE) {
      p = new Panel();
      p->filter = int(reinterpret_cast<INT_PTR>(
          reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
      views.insert(hwnd);
      p->list =
          CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                              LVS_SINGLESEL | LVS_OWNERDATA | LVS_SHOWSELALWAYS,
                          0, 0, 1, 1, hwnd, nullptr, instance, nullptr);
      if (!p->list) return -1;
      ListView_SetExtendedListViewStyle(
          p->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
      p->status = CreateWindowW(L"STATIC", L"",
                                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0,
                                1, 1, hwnd, nullptr, instance, nullptr);
      auto button = CreateWindowW(L"BUTTON", L"打开目录",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 82,
                                  24, hwnd, (HMENU)101, instance, nullptr);
      for (auto h : {p->list, p->status, button})
        SendMessageW(h, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
                     TRUE);
      const wchar_t* heads[] = {L"歌曲", L"状态", L"音质",
                                L"大小", L"速度", L"剩余"};
      int widths[] = {190, 115, 68, 81, 95, 75};
      for (int i = 0; i < 6; i++) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = widths[i];
        col.pszText = const_cast<wchar_t*>(heads[i]);
        ListView_InsertColumn(p->list, i, &col);
      }
      p->skin = SendMessageW(library, WM_ML_IPC, (WPARAM)p->list,
                             ML_IPC_SKIN_LISTVIEW);
      refresh(*p);
      SetTimer(hwnd, 1, 500, nullptr);
      return 0;
    }
    if (p) {
      if (msg == WM_SIZE) {
        int w = LOWORD(lp), h = HIWORD(lp);
        MoveWindow(p->list, 0, 0, w, std::max(h - 31, 0), TRUE);
        MoveWindow(p->status, 4, h - 24, std::max(w - 92, 0), 23, TRUE);
        MoveWindow(GetDlgItem(hwnd, 101), w - 84, h - 28, 82, 26, TRUE);
        ListView_SetColumnWidth(p->list, 0, std::max(118, w - 460));
        return 0;
      }
      if (msg == WM_COMMAND && LOWORD(wp) == 101) {
        Folder();
        return 0;
      }
      if (msg == WM_TIMER && wp == 1) {
        if (IsWindowVisible(hwnd)) refresh(*p);
        return 0;
      }
      if (msg == WM_NOTIFY &&
          reinterpret_cast<NMHDR*>(lp)->hwndFrom == p->list) {
        auto code = reinterpret_cast<NMHDR*>(lp)->code;
        if (code == LVN_GETDISPINFOW) {
          auto& a = reinterpret_cast<NMLVDISPINFOW*>(lp)->item;
          if ((a.mask & LVIF_TEXT) && size_t(a.iItem) < p->rows.size() &&
              unsigned(a.iSubItem) < 6)
            a.pszText = p->rows[a.iItem].cells[a.iSubItem].data();
          return 0;
        }
        if (code == NM_DBLCLK || code == NM_RCLICK) {
          command(hwnd, *p, reinterpret_cast<NMITEMACTIVATE*>(lp)->iItem,
                  code == NM_DBLCLK);
          return 0;
        }
      }
      if (msg == WM_DESTROY) {
        KillTimer(hwnd, 1);
        if (p->skin)
          SendMessageW(library, WM_ML_IPC, p->skin, ML_IPC_UNSKIN_LISTVIEW);
        views.erase(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete p;
      }
    }
  } catch (...) {
    LogError("[download] view error");
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}
}  // namespace
HWND View(HWND parent, int filter) {
  return CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                         0, 0, 1, 1, parent, nullptr, instance,
                         reinterpret_cast<void*>(static_cast<INT_PTR>(filter)));
}
}  // namespace downloads
