// Reads what a login form sent, and sends the user on, but never to another site.
#include "site.hpp"
#include <cstddef>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

namespace uri = vtr::uri;

// guide: login
struct login {
  std::string user;
  std::string next; // where to go afterwards, a whole address
};

// The login in a request for "/login?user=...&next=...". `home` is the address of your site,
// as page_of gives it. Empty: answer 400.
std::optional<login> read_login(std::string_view target, const std::string& home) {
  constexpr std::size_t longest = 2000;
  if (target.size() > longest)
    return std::nullopt;
  const auto parts = uri::parse_target(target, "GET");
  if (!parts)
    return std::nullopt;
  std::byte room[longest + 100];
  vtr::alloc::arena arena(room);
  const uri::query_params form(parts->ref.query);

  const auto name = form.find("user");
  if (!name)
    return std::nullopt;
  const auto user = uri::decode(name->value, arena, uri::plus::space);
  if (!user || user->empty())
    return std::nullopt;

  login wanted{std::string(*user), home};
  if (const auto next = form.find("next")) {
    const auto link = uri::decode(next->value, arena, uri::plus::space);
    const auto page = link ? page_of(home, *link) : std::nullopt;
    if (page && same_site(*page, home))
      wanted.next = *page;
  }
  return wanted;
}
// guide: end

int main() {
  const auto home = page_of("https://shop.example/", "");
  if (!home)
    return 1;
  for (const std::string_view target :
       {"/login?user=J%C3%BCrgen+M&next=%2Fcart%3Fpay%3Dnow", "/login?user=ann",
        "/login?user=ann&next=https%3A%2F%2Fevil.example%2F", "/login?user=ann&next=//evil.example",
        "/login?user=ann&next=%2F%5Cevil.example", "/login?user=ann&next=%2F.%2F%2Fevil.example",
        "/login?user=ann&next=//ann:pw@shop.example/cart", "/login?next=%2Fcart",
        "/login?user=100%"}) {
    std::println("{}", target);
    if (const auto wanted = read_login(target, *home))
      std::println("  {} goes to {}", wanted->user, wanted->next);
    else
      std::println("  400");
  }
}
