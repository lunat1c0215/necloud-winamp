#pragma once
#include "../third_party/cjson/cJSON.h"
#include <cmath>

namespace necloud {
enum class AccountState { Unknown, SignedOut, SignedIn };

inline AccountState ClassifyAccount(const cJSON* root) {
  const auto* code = cJSON_GetObjectItemCaseSensitive(root, "code");
  if (!cJSON_IsNumber(code)) return AccountState::Unknown;
  if (code->valuedouble == 301) return AccountState::SignedOut;
  if (code->valuedouble != 200) return AccountState::Unknown;
  const auto* profile = cJSON_GetObjectItemCaseSensitive(root, "profile");
  const auto* account = cJSON_GetObjectItemCaseSensitive(root, "account");
  if (cJSON_IsNull(profile) && (!account || cJSON_IsNull(account)))
    return AccountState::SignedOut;
  const auto* id = cJSON_GetObjectItemCaseSensitive(profile, "userId");
  if (!cJSON_IsObject(profile) || !cJSON_IsNumber(id) ||
      !(id->valuedouble > 0 && id->valuedouble <= 9007199254740991.0) ||
      std::floor(id->valuedouble) != id->valuedouble)
    return AccountState::Unknown;
  return AccountState::SignedIn;
}
}  // namespace necloud
