// The way to the login page and back: whoever has no login is sent there with the page that
// they wanted in the link, and afterwards back to it, but never to another site.
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

constexpr std::string_view home = "https://shop.example/";

std::string link_to_login(std::string_view page) {
  return uri::with_query("https://shop.example/login", {{"next", page}});
}

struct login {
  std::string user;
  std::string next; // where to go afterwards, a whole address
};

// The login in a request for "/login?user=...&next=...". Empty: answer 400.
std::optional<login> read_login(std::string_view target) {
  const auto parts = uri::parse_target(target, "GET");
  if (!parts)
    return std::nullopt;
  const uri::form sent(parts->ref.query);
  const auto user = sent.text("user");
  if (!user || user->empty())
    return std::nullopt;
  const auto next = uri::resolve_same_origin(home, sent.text("next").value_or(""));
  return login{*user, next.value_or(std::string(home))};
}

void where(std::string_view link) {
  if (const auto parts = uri::parse(link))
    std::println("{} goes to {}", link, parts->host());
  else
    std::println("no address: {}", uri::explain(link));
}

int main() {
  std::println("{}", link_to_login(uri::with_query("/find", {{"q", "fish & chips"}})));
  std::println("{}", uri::with_path("https://shop.example/files", {"J\u00fcrgen", "50% off.pdf"}));

  for (const std::string_view target :
       {"/login?user=J%C3%BCrgen+M&next=%2Ffind%3Fq%3Dfish%2520%2526%2520chips", "/login?user=ann",
        "/login?user=ann&next=%2F%2Fevil.example", "/login?user=ann&next=%2F%5Cevil.example",
        "/login?user=ann&next=https%3Aevil.example",
        "/login?user=ann&next=%2F%2Fann%3Apw%40shop.example%2Fcart", "/login?next=%2Fcart"}) {
    if (const auto wanted = read_login(target))
      std::println("{} goes to {}", wanted->user, wanted->next);
    else
      std::println("400");
  }

  where("https://www.mybank.example@login.example/account");
  where("https://example.com/my report.pdf");
}
