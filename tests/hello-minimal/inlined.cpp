// hello_inlined: short handlers that throw, written with no thought of the stack trace: none
// is marked noinline, and the error page (web::error_page) must still name each with its
// place and its source line. inlined_test.py reads both pages from the Linux process and
// from the image. It serves:
//
//   /order      a handler that refuses; whether it is inlined is the compiler's choice
//   /refund     another that throws the same type
//   /hours      a member function that throws
//   /inlined    one that throws another type through a helper, both inlined into what calls it
//               on every compiler
#include <exception>
#include <string_view>
#include <vtr/web/app.hpp>

namespace web = vtr::web;

struct closed : std::exception {
  const char* what() const noexcept override { return "the shop is closed"; }
};

struct shop {
  bool open = false;

  std::string_view hours() {
    if (!open)
      throw closed{};
    return "always\n";
  }
};

struct sold_out : std::exception {
  const char* what() const noexcept override { return "nothing is left"; }
};

std::string_view order(shop& s) {
  if (!s.open)
    throw sold_out{};
  return "ordered\n";
}

// Where the router holds several handlers in one function, a compiler makes one of the throws
// of this one and order(), and even of throws of two types: the page must know them apart.
std::string_view refund(shop& s) {
  if (!s.open)
    throw sold_out{};
  return "refunded\n";
}

// always_inline: what a compiler may do with any short function, on every compiler.
[[gnu::always_inline]] inline void enter(const shop& s) {
  if (!s.open)
    throw closed{};
}

[[gnu::always_inline]] inline std::string_view visit(shop& s) {
  enter(s);
  return "welcome\n";
}

using api = web::routes<web::get<"/order", order>, web::get<"/refund", refund>,
                        web::get<"/hours", &shop::hours>, web::get<"/inlined", visit>>;

int vtr::platform::app_main() noexcept { return web::run<api>(shop{}, web::error_page{}); }
