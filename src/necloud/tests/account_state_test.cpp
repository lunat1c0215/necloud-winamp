#include "../account_state.h"
#include <cstdio>

int main() {
  using State = necloud::AccountState;
  struct Case { const char* json; State expected; };
  const Case cases[] = {
    {R"({"code":200,"profile":{"userId":42}})", State::SignedIn},
    {R"({"code":301})", State::SignedOut},
    {R"({"code":200,"profile":null,"account":null})", State::SignedOut},
    {R"({"code":200,"profile":null,"account":{"id":42}})", State::Unknown},
    {R"({"code":200})", State::Unknown},
    {R"({"code":500,"profile":null})", State::Unknown},
    {R"({"code":429})", State::Unknown},
    {R"({"code":200,"profile":{"userId":0}})", State::Unknown},
    {R"({"code":200,"profile":{"userId":1.2}})", State::Unknown},
    {R"({"code":200,"profile":{"userId":"bad"}})", State::Unknown},
    {R"({"profile":{"userId":42}})", State::Unknown},
    {"invalid", State::Unknown}
  };
  int count = 0;
  for (const auto& test : cases) {
    auto* root = cJSON_Parse(test.json);
    auto actual = necloud::ClassifyAccount(root);
    cJSON_Delete(root);
    if (actual != test.expected) {
      std::printf("FAILED: %s\n", test.json);
      return 1;
    }
    ++count;
  }
  std::printf("account_state: %d passed\n", count);
}
