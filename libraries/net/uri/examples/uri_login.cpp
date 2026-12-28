// The way to the login page and back: whoever has no login is sent there with the page that
// they wanted in the link, and afterwards back to it, but never to another site.
#include <cstdio>
#include <exception>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

// guide: build
std::string link_to_login(std::string_view page) {
  return uri::with_query("https://shop.example/login", {{"next", page}});
}
// guide: end

// guide: login
struct login {
  std::string user;
  std::string next; // where to go afterwards, a whole address
};

// The login in a request for "/login?user=...&next=...". Empty: answer 400.
std::optional<login> read_login(const uri::site& home, std::string_view target) {
  const auto parts = uri::parse_target(target, "GET");
  if (!parts)
    return std::nullopt;
  const uri::form sent(parts->ref.query);
  const auto user = sent.text("user");
  if (!user || user->empty())
    return std::nullopt;
  const auto next = home.within(sent.text("next").value_or(""));
  return login{*user, next.value_or(home.address())};
}
// guide: end

int main() try {
  // guide: home
  const uri::site home("https://shop.example/");
  // guide: end
  // guide: links
  std::println("{}", uri::with_query("/find", {{"q", "fish & chips"}, {"page", "2"}}));
  std::println("{}", uri::with_path("https://shop.example/files", {"J\u00fcrgen", "50% off.pdf"}));
  std::println("{}", link_to_login(uri::with_query("/find", {{"q", "fish & chips"}})));
  // guide: end

  for (const std::string_view target :
       {"/login?user=J%C3%BCrgen+M&next=%2Ffind%3Fq%3Dfish%2520%2526%2520chips", "/login?user=ann",
        "/login?user=ann&next=https%3A%2F%2Fevil.example%2F", "/login?user=ann&next=//evil.example",
        "/login?user=ann&next=%2F%5Cevil.example", "/login?user=ann&next=https%3Aevil.example",
        "/login?user=ann&next=%2F.%2F%2Fevil.example",
        "/login?user=ann&next=//ann:pw@shop.example/cart", "/login?next=%2Fcart",
        "/login?user=100%"}) {
    std::println("{}", target);
    if (const auto wanted = read_login(home, target))
      std::println("  {} goes to {}", wanted->user, wanted->next);
    else
      std::println("  400");
  }
} catch (const std::exception& e) { // a misspelled `home`, before anybody is sent anywhere
  std::println(stderr, "{}", e.what());
  return 1;
}
