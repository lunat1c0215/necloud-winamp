#include "crypto.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace necloud {
namespace {

constexpr char kNonce[] = "0CoJUm6Qyw8W8jud";
constexpr char kIv[] = "0102030405060708";
constexpr char kPubKeyHex[] =
    "e0b509f6259df8642dbc35662901477df22677ec152b5ff68ace615bb7b7251"
    "52b3ab17a876aea8a5aa76d2e417629ec4ee341f56135fccf695280104e0312e"
    "cbda92557c93870114af6c9d05c4f7f0c3685b7a46bee255932575cce10b424d"
    "813cfe4875d3e82047b97ddef52741d546b8e289dc6935b3ece0462db0a22b8e7";

bool NtOk(NTSTATUS status) { return status >= 0; }

std::string Base64Encode(const unsigned char* data, size_t len) {
  static const char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  size_t i = 0;
  while (i + 2 < len) {
    uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) |
                 uint32_t(data[i + 2]);
    out.push_back(kTable[(v >> 18) & 0x3f]);
    out.push_back(kTable[(v >> 12) & 0x3f]);
    out.push_back(kTable[(v >> 6) & 0x3f]);
    out.push_back(kTable[v & 0x3f]);
    i += 3;
  }
  if (i < len) {
    uint32_t v = uint32_t(data[i]) << 16;
    if (i + 1 < len) v |= uint32_t(data[i + 1]) << 8;
    out.push_back(kTable[(v >> 18) & 0x3f]);
    out.push_back(kTable[(v >> 12) & 0x3f]);
    out.push_back(i + 1 < len ? kTable[(v >> 6) & 0x3f] : '=');
    out.push_back('=');
  }
  return out;
}

int HexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool HexToBytes(const std::string& hex, std::vector<unsigned char>* out) {
  if (hex.size() % 2 != 0) return false;
  out->clear();
  out->reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = HexNibble(hex[i]);
    int lo = HexNibble(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out->push_back(static_cast<unsigned char>((hi << 4) | lo));
  }
  return true;
}

std::string BytesToHex(const unsigned char* data, size_t len) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.resize(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = kHex[data[i] >> 4];
    out[i * 2 + 1] = kHex[data[i] & 0x0f];
  }
  return out;
}

}  // namespace

bool Aes128CbcBase64(const std::string& plain, const std::string& key16,
                     const std::string& iv16, std::string* out,
                     std::string* error) {
  if (!out || key16.size() != 16 || iv16.size() != 16) {
    if (error) *error = "AES key/iv must be 16 bytes";
    return false;
  }

  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr,
                                            0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptOpenAlgorithmProvider(AES) failed";
    return false;
  }
  st = BCryptSetProperty(
      alg, BCRYPT_CHAINING_MODE,
      reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
      sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptSetProperty(CBC) failed";
    BCryptCloseAlgorithmProvider(alg, 0);
    return false;
  }
  st = BCryptGenerateSymmetricKey(
      alg, &key, nullptr, 0,
      reinterpret_cast<PUCHAR>(const_cast<char*>(key16.data())),
      static_cast<ULONG>(key16.size()), 0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptGenerateSymmetricKey failed";
    BCryptCloseAlgorithmProvider(alg, 0);
    return false;
  }

  std::vector<unsigned char> iv(reinterpret_cast<const unsigned char*>(iv16.data()),
                                reinterpret_cast<const unsigned char*>(iv16.data()) +
                                    iv16.size());
  std::vector<unsigned char> cipher(plain.size() + 16);
  ULONG written = 0;
  st = BCryptEncrypt(
      key, reinterpret_cast<PUCHAR>(const_cast<char*>(plain.data())),
      static_cast<ULONG>(plain.size()), nullptr, iv.data(),
      static_cast<ULONG>(iv.size()), cipher.data(),
      static_cast<ULONG>(cipher.size()), &written, BCRYPT_BLOCK_PADDING);
  BCryptDestroyKey(key);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptEncrypt(AES) failed";
    return false;
  }
  cipher.resize(written);
  *out = Base64Encode(cipher.data(), cipher.size());
  return true;
}

bool RsaEncryptHex(const std::string& secret_utf8, std::string* out,
                   std::string* error) {
  if (!out) return false;
  std::vector<unsigned char> modulus;
  if (!HexToBytes(kPubKeyHex, &modulus) || modulus.size() != 128) {
    if (error) *error = "invalid RSA modulus";
    return false;
  }

  std::string reversed(secret_utf8.rbegin(), secret_utf8.rend());
  if (reversed.size() > 128) {
    if (error) *error = "RSA secret too long";
    return false;
  }
  std::vector<unsigned char> input(128, 0);
  std::copy(reversed.begin(), reversed.end(),
            input.begin() + (128 - reversed.size()));

#pragma pack(push, 1)
  struct RsaPublicBlob {
    BCRYPT_RSAKEY_BLOB header;
    unsigned char exponent[3];
    unsigned char modulus[128];
  } blob = {};
#pragma pack(pop)
  blob.header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
  blob.header.BitLength = 1024;
  blob.header.cbPublicExp = 3;
  blob.header.cbModulus = 128;
  blob.exponent[0] = 0x01;
  blob.exponent[1] = 0x00;
  blob.exponent[2] = 0x01;
  std::copy(modulus.begin(), modulus.end(), blob.modulus);

  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr,
                                            0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptOpenAlgorithmProvider(RSA) failed";
    return false;
  }
  st = BCryptImportKeyPair(alg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key,
                           reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0);
  if (!NtOk(st)) {
    if (error) *error = "BCryptImportKeyPair failed";
    BCryptCloseAlgorithmProvider(alg, 0);
    return false;
  }
  std::vector<unsigned char> encrypted(128);
  ULONG written = 0;
  st = BCryptEncrypt(key, input.data(), static_cast<ULONG>(input.size()),
                     nullptr, nullptr, 0, encrypted.data(),
                     static_cast<ULONG>(encrypted.size()), &written,
                     BCRYPT_PAD_NONE);
  BCryptDestroyKey(key);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!NtOk(st) || written != 128) {
    if (error) *error = "BCryptEncrypt(RSA) failed";
    return false;
  }
  *out = BytesToHex(encrypted.data(), encrypted.size());
  return true;
}

std::string RandomHex16() {
  unsigned char raw[8] = {};
  if (!NtOk(BCryptGenRandom(nullptr, raw, sizeof(raw),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
    return "0123456789abcdef";
  }
  return BytesToHex(raw, sizeof(raw));
}

std::string UrlEncode(const std::string& value) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : value) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0f]);
    }
  }
  return out;
}

bool WeApiBody(const std::string& json, std::string* out,
               std::string* error) {
  if (!out) return false;
  std::string key = RandomHex16();
  std::string inner;
  std::string outer;
  if (!Aes128CbcBase64(json, kNonce, kIv, &inner, error)) return false;
  if (!Aes128CbcBase64(inner, key, kIv, &outer, error)) return false;
  std::string enc_sec_key;
  if (!RsaEncryptHex(key, &enc_sec_key, error)) return false;
  *out = "params=" + UrlEncode(outer) + "&encSecKey=" + enc_sec_key;
  return true;
}

}  // namespace necloud
