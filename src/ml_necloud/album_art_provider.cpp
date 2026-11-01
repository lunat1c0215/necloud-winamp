#include "album_art_provider.h"

#ifndef _STDINT
#define _STDINT
#endif

#include <cstring>
#include <cwchar>
#include <string>

#include "../../re/winamp_sdk_baytuch/Agave/AlbumArt/svc_albumArtProvider.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/memmgr/api_memmgr.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/service/api_service.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/service/waservicefactory.h"
#include "../../re/winamp_sdk_baytuch/Wasabi/api/syscb/api_syscb.h"

#include "../necloud/cover_cache.h"
#include "../necloud/util.h"
#include "../sdk/wa_ipc.h"

namespace necloud_ml {
namespace {

api_service* g_service = nullptr;
api_memmgr* g_memmgr = nullptr;
waServiceFactory* g_memmgr_factory = nullptr;
bool g_registered = false;

// MK4CC('m','e','t','a') / MetadataCallback::ART_UPDATED
constexpr int kSysCallbackMeta = 0x6D657461;
constexpr int kMetadataArtUpdated = 20;

bool ParseStreamSongId(const wchar_t* filename, long long* song_id) {
  if (!filename || !song_id) return false;
  const wchar_t* path = wcsstr(filename, L"/s/");
  if (!path) path = wcsstr(filename, L"/play/");
  if (!path) return false;
  const wchar_t* number = path + (path[1] == L's' ? 3 : 6);
  wchar_t* end = nullptr;
  long long id = wcstoll(number, &end, 10);
  if (end == number || id <= 0) return false;
  if (*end != L'\0' && *end != L'.' && *end != L'?' && *end != L'&') {
    return false;
  }
  *song_id = id;
  return true;
}

const wchar_t* ExtensionForMime(const std::string& mime) {
  if (mime == "image/png") return L"png";
  if (mime == "image/gif") return L"gif";
  return L"jpg";
}

class NeCloudAlbumArtProvider : public svc_albumArtProvider {
 public:
  bool IsMine(const wchar_t* filename) {
    long long id = 0;
    bool mine = ParseStreamSongId(filename, &id);
    if (mine) necloud::LogDebug("[art] IsMine id=%lld", id);
    return mine;
  }

  int ProviderType() {
    // Agave's AlbumArt::GetAlbumArt() only walks EMBEDDED providers before it
    // bails out on PathIsURLW(); a DATABASE provider is therefore never
    // reached for http:// streams. Our cache is keyed by song id, so it is
    // safe to present it as the stream's embedded art.
    return ALBUMARTPROVIDER_TYPE_EMBEDDED;
  }

  int GetAlbumArtData(const wchar_t* filename, const wchar_t* type,
                      void** bits, size_t* len, wchar_t** mime_type) {
    (void)type;
    if (!bits || !len || !mime_type) return ALBUMARTPROVIDER_FAILURE;
    *bits = nullptr;
    *len = 0;
    *mime_type = nullptr;

    long long song_id = 0;
    if (!ParseStreamSongId(filename, &song_id) || !g_memmgr) {
      return ALBUMARTPROVIDER_FAILURE;
    }
    necloud::CoverBlob cover;
    if (!necloud::LoadCachedCover(song_id, &cover)) {
      necloud::LogDebug("[art] cache miss id=%lld", song_id);
      return ALBUMARTPROVIDER_FAILURE;
    }

    void* image = g_memmgr->sysMalloc(cover.data.size());
    if (!image) return ALBUMARTPROVIDER_FAILURE;
    std::memcpy(image, cover.data.data(), cover.data.size());

    const wchar_t* extension = ExtensionForMime(cover.mime);
    size_t chars = std::wcslen(extension) + 1;
    wchar_t* mime = static_cast<wchar_t*>(
        g_memmgr->sysMalloc(chars * sizeof(wchar_t)));
    if (!mime) {
      g_memmgr->sysFree(image);
      return ALBUMARTPROVIDER_FAILURE;
    }
    std::wmemcpy(mime, extension, chars);

    *bits = image;
    *len = cover.data.size();
    *mime_type = mime;
    necloud::LogDebug("[art] hit id=%lld bytes=%zu type=%s", song_id,
                      cover.data.size(),
                      necloud::WideToUtf8(extension).c_str());
    return ALBUMARTPROVIDER_SUCCESS;
  }

  int SetAlbumArtData(const wchar_t*, const wchar_t*, void*, size_t,
                      const wchar_t*) {
    return ALBUMARTPROVIDER_FAILURE;
  }

  int DeleteAlbumArt(const wchar_t*, const wchar_t*) {
    return ALBUMARTPROVIDER_FAILURE;
  }

 protected:
  RECVS_DISPATCH;
};

class NeCloudAlbumArtFactory : public waServiceFactory {
 public:
  FOURCC GetServiceType() {
    return svc_albumArtProvider::SERVICETYPE;
  }

  const char* GetServiceName() {
    return "NECloud Album Art";
  }

  GUID GetGUID() {
    // {6C4F7E9A-4C1D-4C7B-9F0B-4E4F9A6D9C31}
    static const GUID guid = {
        0x6c4f7e9a, 0x4c1d, 0x4c7b,
        {0x9f, 0x0b, 0x4e, 0x4f, 0x9a, 0x6d, 0x9c, 0x31}};
    return guid;
  }

  void* GetInterface(int global_lock) {
    (void)global_lock;
    return &provider_;
  }

  int SupportNonLockingInterface() {
    return 1;
  }

  int ReleaseInterface(void* ifc) {
    (void)ifc;
    return 1;
  }

  const wchar_t* GetTestString() {
    return nullptr;
  }

  int ServiceNotify(int msg, intptr_t param1, intptr_t param2) {
    (void)msg;
    (void)param1;
    (void)param2;
    return 1;
  }

 protected:
  RECVS_DISPATCH;

 private:
  NeCloudAlbumArtProvider provider_;
};

NeCloudAlbumArtFactory g_factory;

#define CBCLASS NeCloudAlbumArtProvider
START_DISPATCH;
CB(SVC_ALBUMARTPROVIDER_PROVIDERTYPE, ProviderType)
CB(SVC_ALBUMARTPROVIDER_GETALBUMARTDATA, GetAlbumArtData)
CB(SVC_ALBUMARTPROVIDER_ISMINE, IsMine)
CB(SVC_ALBUMARTPROVIDER_SETALBUMARTDATA, SetAlbumArtData)
CB(SVC_ALBUMARTPROVIDER_DELETEALBUMART, DeleteAlbumArt)
END_DISPATCH;
#undef CBCLASS

#define CBCLASS NeCloudAlbumArtFactory
START_DISPATCH;
CB(WASERVICEFACTORY_GETSERVICETYPE, GetServiceType)
CB(WASERVICEFACTORY_GETSERVICENAME, GetServiceName)
CB(WASERVICEFACTORY_GETGUID, GetGUID)
CB(WASERVICEFACTORY_GETINTERFACE, GetInterface)
CB(WASERVICEFACTORY_SUPPORTNONLOCKINGGETINTERFACE,
   SupportNonLockingInterface)
CB(WASERVICEFACTORY_RELEASEINTERFACE, ReleaseInterface)
CB(WASERVICEFACTORY_GETTESTSTRING, GetTestString)
CB(WASERVICEFACTORY_SERVICENOTIFY, ServiceNotify)
END_DISPATCH;
#undef CBCLASS

}  // namespace

bool RegisterAlbumArtProvider(HWND winamp_parent) {
  if (g_registered) return true;
  if (!winamp_parent) return false;
  g_service = reinterpret_cast<api_service*>(
      SendMessageW(winamp_parent, WM_WA_IPC, 0, IPC_GET_API_SERVICE));
  if (!g_service || g_service == reinterpret_cast<api_service*>(1)) {
    necloud::Log("[art] service manager unavailable");
    g_service = nullptr;
    return false;
  }
  g_memmgr_factory =
      g_service->service_getServiceByGuid(memMgrApiServiceGuid);
  if (!g_memmgr_factory) {
    necloud::Log("[art] memory manager factory missing");
    g_service = nullptr;
    return false;
  }
  g_memmgr = reinterpret_cast<api_memmgr*>(
      g_memmgr_factory->getInterface());
  if (!g_memmgr) {
    necloud::Log("[art] memory manager unavailable");
    g_memmgr_factory = nullptr;
    g_service = nullptr;
    return false;
  }
  if (!g_service->service_register(&g_factory)) {
    necloud::Log("[art] register failed");
    g_memmgr_factory->releaseInterface(g_memmgr);
    g_memmgr = nullptr;
    g_memmgr_factory = nullptr;
    g_service = nullptr;
    return false;
  }
  g_registered = true;
  necloud::Log("[art] provider registered");
  return true;
}

void UnregisterAlbumArtProvider() {
  if (!g_registered) return;
  if (g_service) g_service->service_deregister(&g_factory);
  if (g_memmgr_factory && g_memmgr) {
    g_memmgr_factory->releaseInterface(g_memmgr);
  }
  g_registered = false;
  g_memmgr = nullptr;
  g_memmgr_factory = nullptr;
  g_service = nullptr;
  necloud::Log("[art] provider unregistered");
}

void NotifyAlbumArtUpdated(const wchar_t* filename) {
  if (!g_service || !filename) return;
  waServiceFactory* factory =
      g_service->service_getServiceByGuid(syscbApiServiceGuid);
  if (!factory) return;
  api_syscb* syscb = static_cast<api_syscb*>(factory->getInterface());
  if (syscb) {
    syscb->syscb_issueCallback(kSysCallbackMeta, kMetadataArtUpdated,
                               reinterpret_cast<intptr_t>(filename));
    factory->releaseInterface(syscb);
  }
}

}  // namespace necloud_ml
