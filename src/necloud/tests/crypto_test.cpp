#include <cstdio>
#include <string>

#include "../crypto.h"

int main() {
  std::string error;
  std::string aes;
  if (!necloud::Aes128CbcBase64("{\"csrf_token\":\"\"}", "0123456789abcdef",
                                "0102030405060708", &aes, &error)) {
    std::printf("AES_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("AES %s\n", aes.c_str());

  std::string rsa;
  if (!necloud::RsaEncryptHex("0123456789abcdef", &rsa, &error)) {
    std::printf("RSA_FAIL %s\n", error.c_str());
    return 1;
  }
  std::printf("RSA %s\n", rsa.c_str());
  return 0;
}
