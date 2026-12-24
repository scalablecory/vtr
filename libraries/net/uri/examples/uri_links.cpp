// Collects the pages of its own site that a page links to, each of them once.
#include "site.hpp"
#include <print>
#include <set>
#include <string>
#include <string_view>

// guide: collect
int main() {
  constexpr std::string_view base = "https://Docs.example/guide/start.html";
  const auto here = page_of(base, ""); // an empty link leads to the page itself
  if (!here)
    return 1;
  std::set<std::string> pages{*here};
  for (const std::string_view link :
       {"install.html", "./install.html#linux", "../guide/install.html",
        "HTTPS://Docs.Example:443/guide/%69nstall.html", "/", "?lang=fr", "#top",
        "//cdn.example/logo.svg", "mailto:help@docs.example", "../../../news", "my notes.html"}) {
    const auto page = page_of(base, link);
    if (!page)
      std::println("skipped: {}", link);
    else if (same_site(*page, *here))
      pages.insert(*page);
  }
  for (const std::string& page : pages)
    std::println("{}", page);
}
// guide: end
