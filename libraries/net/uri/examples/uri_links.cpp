// Collects the pages of its own site that a page links to, each of them once.
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

// guide: collect
int main() {
  constexpr std::string_view base = "https://Docs.example/guide/start.html";
  std::set<std::string> pages;
  for (const std::string_view link :
       {"install.html", "./install.html#linux", "../guide/install.html",
        "HTTPS://Docs.Example:443/guide/%69nstall.html", "/", "?lang=fr", "#top",
        "//cdn.example/logo.svg", "mailto:help@docs.example", "../../../news", "my notes.html"}) {
    const std::string_view page = link.substr(0, link.find('#')); // without the place in the page
    if (const auto whole = uri::resolve_same_origin(base, page))
      pages.insert(*whole);
    else if (!uri::parse(link))
      std::println("skipped {}: {}", link, uri::explain(link));
  }
  for (const std::string& page : pages)
    std::println("{}", page);
}
// guide: end
