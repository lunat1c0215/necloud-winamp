#pragma once

#include <string>

namespace necloud {

bool Aes128CbcBase64(const std::string& plain, const std::string& key16,
                     const std::string& iv16, std::string* out,
                     std::string* error);
bool RsaEncryptHex(const std::string& secret_utf8, std::string* out,
                   std::string* error);
bool WeApiBody(const std::string& json, std::string* out, std::string* error);
std::string RandomHex16();
std::string UrlEncode(const std::string& value);

}  // namespace necloud
