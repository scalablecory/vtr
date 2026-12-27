// web::serve with a password (decision 0266), for a device that others on the network reach:
//
//   web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"},
//                        web::https{.credentials = web::kept_in("lamp.key")},
//                        web::password{.kept = web::kept_in("lamp.password")});
//
// The server makes the password at the first start, and prints it: "the password is
// k7qm-x3fd-9tzp. It stays in lamp.password". Later starts print where it is. With
// web::kept_in(place) (vtr/web/kept_in.hpp) the place keeps one web::kept_password, and each start
// prints it, for nobody can look into the place; without `kept` each start makes a new one. To
// change it, remove what is kept, and start again: every browser is asked anew then.
//
// Everybody needs it, on this machine too, for every address of the server. A browser gets a
// small page that asks for it, at whatever address it opened, and goes on to that address. It
// has a cookie then, which lasts for 400 days, also when the server starts anew. A program sends
// the password with each request, with any name: curl -u :k7qm-x3fd-9tzp. Its owner may type it in
// capitals, and leave out the hyphens. Who sends none, or a wrong one, gets a 403, and their
// request's body is read and thrown away. Wrong ones are told to the program's user, once a minute
// at most. There is no limit on how many somebody tries, for 60 random bits are not guessed.
//
// The program's handlers, and its page of a failure, see only requests of those who have it. It is
// one password for all.
//
// Over plain http others on the network can read it on its way. So with web::from_everywhere, and
// on a board, it needs web::https beside it, or web::password_over_http in its place: a program
// that says neither does not compile. For this machine alone it needs neither.
//
// In a test, web::testing::caller sends the password by itself, and `caller.stranger()` none.
#pragma once

#include <vtr/web/detail/guarded.hpp> // IWYU pragma: export
#include <vtr/web/kept_in.hpp>        // IWYU pragma: export
#include <vtr/web/kept_password.hpp>
#include <vtr/web/password_error.hpp>
#include <vtr/web/serve.hpp>

namespace vtr::web {

// The option.
template <class Kept = kept_nowhere>
struct password {
  static_assert(detail::can_keep<Kept, kept_password>,
                "web::password: kept is web::kept_in(\"lamp.password\"), or web::kept_in(place) "
                "with a place of kept::value<web::kept_password>");
  using serve_option = void;
  using guarded_by = detail::password_guard<Kept>;
  static constexpr bool in_the_open = false;
  Kept kept = {};
};
password() -> password<kept_nowhere>;
template <class Kept>
password(Kept) -> password<Kept>;

// The same where the password may go over plain http, and others on the network can read it.
template <class Kept = kept_nowhere>
struct password_over_http {
  static_assert(detail::can_keep<Kept, kept_password>,
                "web::password_over_http: kept is web::kept_in(\"lamp.password\"), or "
                "web::kept_in(place) with a place of kept::value<web::kept_password>");
  using serve_option = void;
  using guarded_by = detail::password_guard<Kept>;
  static constexpr bool in_the_open = true;
  Kept kept = {};
};
password_over_http() -> password_over_http<kept_nowhere>;
template <class Kept>
password_over_http(Kept) -> password_over_http<Kept>;

} // namespace vtr::web
