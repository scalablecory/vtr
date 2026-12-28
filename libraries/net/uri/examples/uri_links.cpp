// Collects the pages of its own site that a page links to, each of them once.
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

// guide: collect
int main() {
  const uri::site here("https://Docs.example/guide/start.html"); // the site, and where on it
  std::set<std::string> pages;
  for (const std::string_view link :
       {"install.html", "./install.html#linux", "../guide/install.html",
        "HTTPS://Docs.Example:443/guide/%69nstall.html", "/", "?lang=fr", "#top",
        "//cdn.example/logo.svg", "mailto:help@docs.example", "../../../news", "my notes.html"}) {
    if (const auto page = here.within(uri::without_fragment(link)))
      pages.insert(*page);
    else if (!uri::parse(link))
      std::println("skipped {}: {}", link, uri::explain(link));
  }
  for (const std::string& page : pages)
    std::println("{}", page);
}
// guide: end
