// A guest book: a page with what strangers have written, a link for each name, and a form that
// still shows what was searched for. The requests go to the router by a call. Exits 1 when a
// stranger's text came out as HTML.
#include <print>
#include <string_view>
#include <vtr/web/testing/ask.hpp>

// guide: page
#include <string>
#include <vector>
#include <vtr/web/bind.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;

struct entry {
  int id;
  std::string name, words;
  bool today;
};
struct guest_book {
  std::vector<entry> entries;
};

// What every page has around it; `inside` adds the rest.
web::page in_our_layout(http::response& answer, std::string_view title, auto inside) {
  struct head {
    std::string_view title;
  };
  web::page out(answer);
  out.add<"<!DOCTYPE html>\n<html lang=\"en\">\n<title>{title}</title>\n"
          "<style>h1 {{ color: teal }}</style>\n<h1>{title}</h1>\n">(head{title});
  inside(out);
  out.add<"</html>\n">();
  return out;
}

web::page show(guest_book& book, web::query<"from", std::string_view> from,
               web::query<"today", bool> today, http::response& answer) {
  struct search {
    std::string_view from;
    bool today;
  };
  return in_our_layout(answer, "Guests & friends", [&](web::page& out) {
    out.add<"<form><input name=\"from\" value=\"{from}\">\n"
            "<input type=\"checkbox\" name=\"today\" value=\"true\" checked=\"{today}\"></form>\n">(
        search{from.value, today.value});
    for (const entry& each : book.entries)
      if (each.name.contains(from.value) && (each.today || !today.value))
        out.add<"<p id=\"e{id}\"><a href=\"/?from={name}\">{name}</a>: {words}</p>\n">(each);
  });
}

struct guest_book_site : web::routes<web::get<"/", show>> {};
// guide: end

int main() {
  guest_book book{{{1, "Ann", "What a lovely lamp!", false},
                   {2, "Tom & Jerry", "<script>alert(\"boo\")</script>", true},
                   {3, "\" onclick=\"boo()", "1 < 2, isn't it?", false}}};
  web::router<guest_book_site, guest_book> app(book);
  for (const std::string_view target : {"/", "/?from=%26&today=true"}) {
    const auto got = web::testing::ask(app, "GET", target);
    std::print("GET {}: {}\n{}", target, got.status, got.body);
    if (got.status != 200 || got.body.contains("<script>") || got.body.contains("\" onclick"))
      return 1;
  }
  return 0;
}
