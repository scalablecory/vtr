# uri: take a web address apart, without being fooled by it

`https://www.mybank.example@login.example/account` looks like your bank and goes to
`login.example`. `/img%2F..%2F..%2Fetc%2Fpasswd` looks like a picture and may be your
password file. Splitting an address by hand, with a `find('/')` here and a `substr` there,
gets such cases wrong. Here an address is checked from its first character to its last,
and then given to you in its parts.

The parts are views into your text. Nothing is allocated from the heap, nothing is thrown,
and it runs on a board without an operating system as well.

**On an ordinary computer, look at
[Boost.URL](https://www.boost.org/doc/libs/release/libs/url/) first.** It follows the same
standard, RFC 3986, as strictly, and it also does the other half: it puts an address
together, changes one part of it and writes `fish & chips` as `fish%20%26%20chips`. This
library has nothing that encodes. And **when you must read an address exactly as a browser
does, take [ada](https://github.com/ada-url/ada)**. Browsers follow another standard,
which repairs where this one refuses, and the two can disagree about where a link leads
([below](#when-it-goes-wrong)).

What is left for this library: a server that answers a request from memory set aside for
it, a device, or a program that wants three small source files and not Boost.

## A first program

<!-- example: examples/uri_first.cpp -->
```cpp
// Says where a link really goes, before anybody follows it.
#include <print>
#include <string_view>
#include <vtr/uri/uri.hpp>

namespace uri = vtr::uri;

void show(std::string_view link) {
  std::println("{}", link);
  const auto parts = uri::parse(link);
  if (!parts) {
    std::println("  not an address");
    return;
  }
  const auto server = uri::parse_authority(parts->authority);
  if (!server || server->host.empty()) {
    if (parts->has_scheme)
      std::println("  {}, and no server", parts->scheme);
    else if (parts->has_authority)
      std::println("  broken: no server after the //");
    else
      std::println("  a place on the site where it stands");
    return;
  }
  std::println("  goes to {}", server->host);
  if (server->has_port)
    std::println("  at port {}", server->port);
  if (server->has_userinfo) // "name:password"
    std::println("  as {}", server->userinfo.substr(0, server->userinfo.find(':')));
}

int main() {
  show("https://www.mybank.example@login.example/account?from=mail");
  show("http://[2001:db8::7]:8080/status");
  show("/news/today.html");
  show("mailto:ann@example.com");
  show("https:/login.example/account");
  show("///login.example/account");
  show("localhost:8080/status");
  show("https://example.com/my report.pdf");
}
```

<!-- output: examples/uri_first.out -->
```text
https://www.mybank.example@login.example/account?from=mail
  goes to login.example
  as www.mybank.example
http://[2001:db8::7]:8080/status
  goes to [2001:db8::7]
  at port 8080
/news/today.html
  a place on the site where it stands
mailto:ann@example.com
  mailto, and no server
https:/login.example/account
  https, and no server
///login.example/account
  broken: no server after the //
localhost:8080/status
  localhost, and no server
https://example.com/my report.pdf
  not an address
```

`parse` splits a link into `scheme`, `authority`, `path`, `query` and `fragment`, and
`parse_authority` splits the second of these into `userinfo`, `host` and `port`. For each
part but `path` and `host` there is a `has_...` beside it, such as `parts->has_query`,
because `/find?` with an empty query is not `/find`. `port_number()` gives the port as a
number, or nothing when there is none or it is over 65535.

Two of these need care:

- **`https:/login.example/account` and `///login.example/account` have no server, says the
  standard; a browser can go to `login.example` with both.** This program only reports
  that. Treat as broken what has the scheme `http` or `https`, in small or capital letters,
  or begins with `//`, and has no host.
- **What a person types is mostly not an address.** `localhost:8080` has the scheme
  `localhost`, and `www.example.com` is a path. If you ask a person for a web address,
  put `https://` in front of what does not begin with a scheme and `://`.

Link `vtr::uri`, and `vtr::arena` for the programs below.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Follow the links of a page

A page links to `../guide/install.html`, to `./install.html#linux` and to
`HTTPS://Docs.Example:443/guide/%69nstall.html`. Those are one page. `resolve` puts a link
together with the address of the page that it stands on, and `normalize` tidies the result
up. Two small functions around them are all that this program and the next one need:

<!-- example: examples/site.hpp#page_of -->
```cpp
// The page that `link` leads to when it stands on the page `base`, tidied up by normalize.
// Empty: it is no address, or a very long one.
inline std::optional<std::string> page_of(std::string_view base, std::string_view link) {
  std::byte room[8192];
  vtr::alloc::arena arena(room);
  link = link.substr(0, link.find('#')); // the place within the page
  const auto whole = vtr::uri::resolve(base, link, arena);
  if (!whole)
    return std::nullopt;
  const auto tidy = vtr::uri::normalize(*whole, arena);
  if (!tidy)
    return std::nullopt;
  return std::string(*tidy);
}

// Whether `page` is on the server of `home`: same scheme, host and port, and no name and
// password in front of them. Both are results of page_of.
inline bool same_site(std::string_view page, std::string_view home) {
  const auto left = vtr::uri::parse(page), right = vtr::uri::parse(home);
  if (!left || !right || left->scheme != right->scheme)
    return false;
  const auto one = vtr::uri::parse_authority(left->authority);
  const auto other = vtr::uri::parse_authority(right->authority);
  return one && other && !one->host.empty() && !one->has_userinfo && one->host == other->host &&
         one->port == other->port;
}
```

The two write into `room`, which goes when the function ends, so the page is returned as a
`std::string`. `resolve` takes the length of both its texts and 3 bytes of it, `normalize`
the length of its text and 3 bytes, and the arena itself fewer than 100. When that is too
much, you get an error and no half address. `<vtr/arena/arena.hpp>` has the arena, and
`<vtr/uri/normalize.hpp>` both functions.

<!-- example: examples/uri_links.cpp#collect -->
```cpp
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
```

<!-- output: examples/uri_links.out -->
```text
skipped: my notes.html
https://docs.example/
https://docs.example/guide/install.html
https://docs.example/guide/start.html
https://docs.example/guide/start.html?lang=fr
https://docs.example/news
```

`normalize` writes the scheme and the host in small letters. It takes out the escapes of
letters, digits, `-`, `.`, `_` and `~`, and writes the others in capitals, `%2f` as `%2F`.
Unless the path is a relative one, `.` and `..` go, too. For `http` and `https` it also
drops the usual port and puts in a missing first `/`. Everything else stays different: `/`
and `/index.html`, `/a%40b` and `/a@b`, `?a=1&b=2` and `?b=2&a=1`, `http` and `https`,
`example.com` and `example.com.`, two ways to write one IPv6 address. So you may see a
page twice under two names.

If the links come out of HTML, first turn `&amp;` and its like into characters. If the
page has a `<base>`, resolve its address against the page's own, `page_of(page, href)`,
and take the result as `base` for the links; `here` stays the page's own address. The same
server is not always the same site: with `example.com/~ann/` and `example.com/~bob/`,
compare the beginning of the path, too.

## Read a form, and send the user on

Somebody opens the cart, has to log in, and is to come back to the cart: the login page
gets `?user=J%C3%BCrgen+M&next=%2Fcart`. A stranger can write such a link as well, with
an address of their own in `next`.

<!-- example: examples/uri_login.cpp#login -->
```cpp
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
```

<!-- output: examples/uri_login.out -->
```text
/login?user=J%C3%BCrgen+M&next=%2Fcart%3Fpay%3Dnow
  Jürgen M goes to https://shop.example/cart?pay=now
/login?user=ann
  ann goes to https://shop.example/
/login?user=ann&next=https%3A%2F%2Fevil.example%2F
  ann goes to https://shop.example/
/login?user=ann&next=//evil.example
  ann goes to https://shop.example/
/login?user=ann&next=%2F%5Cevil.example
  ann goes to https://shop.example/
/login?user=ann&next=%2F.%2F%2Fevil.example
  ann goes to https://shop.example//evil.example
/login?user=ann&next=//ann:pw@shop.example/cart
  ann goes to https://shop.example/
/login?next=%2Fcart
  400
/login?user=100%
  400
```

`home` is made once, when the server starts, with `page_of("https://shop.example/", "")`.
Write the address of your site there, with `https://`. Stop when you get nothing, or when
`same_site(*home, *home)` is `false`: that finds `https:/shop.example/` and other mistakes
that would send everybody to a page that is not there.

`parse_target` takes what stands after `GET` in a request, and the method, as `*` is for
`OPTIONS` only, and `example.com:443` names a server only with `CONNECT`. Its `ref` has
the same five parts as the result of `parse`. A single wrong escape anywhere makes the
whole target a 400.

`query_params`, from `<vtr/uri/percent.hpp>`, splits the query. `find` gives the first
parameter with that name; `for (const uri::query_param& p : form)` goes through all of
them, `p.name` and `p.value`. An unticked box of a form is not sent at all, and a field
that was left empty comes as `page=`.

**Split first, decode afterwards.** `value` is as it was sent, so an `&` that somebody
typed is still `%26` and does not end it. `decode` then makes the text of it. With
`uri::plus::space` a `+` becomes a space, which is right for a form and wrong for a path.
Most texts have nothing to decode; then you get your own text back, and nothing is copied.
So keep both, the address and the arena, as long as you use the result. A room 100 bytes
larger than the longest target is enough to decode each of its parameters once.

**`next` is decoded, resolved, compared, and what was compared is sent.** Each step
counts:

- Not decoded, `%2F%2Fevil.example` is a harmless name on your own site, until somebody
  decodes it later.
- Send the address that you compared, not only its path: that of `/.//evil.example` is
  `//evil.example`, which is another site again.
- Comparing the first characters by hand, "it begins with `/`", lets `//evil.example` and
  `/\evil.example` through.
- `//ann:pw@shop.example` is your server, and would log your user in as somebody else
  where the browser sends such a name along. `same_site` refuses it.

A `next` that is no correct address, such as `/café` or `/my cart`, leads home as well, if
it was escaped once; not escaped at all, the whole request is a 400. So your own page has
to escape the address, `/caf%C3%A9`, and then escape it once more to put it into the
parameter: `next=%2Fcaf%25C3%25A9`. A `#place` at the end is lost here.

What is decoded may hold anything: quotes, line breaks, `<script>`, bytes that are no
UTF-8. Escape `user` before you write it into a page or a log.

## Find the file for a request

The names in a path come from a stranger, too. Here the path is split at its real slashes,
each name is decoded, and only a harmless one gets through:

<!-- example: examples/uri_files.cpp#files -->
```cpp
// Whether a file may be asked for by this name: a to z in both cases, digits, '-', '_',
// and '.' between them. So never "", "..", ".env", "a/b" or "c:\boot.ini".
bool plain_name(std::string_view name) {
  const auto plain = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == '.';
  };
  return !name.empty() && name.front() != '.' && name.back() != '.' &&
         std::ranges::all_of(name, plain);
}

// The file for a request's target, below `folder`. Empty: answer 404. An empty folder would
// be the whole disk, as the file's name then begins with '/': write "." for the current one.
std::optional<std::string> file_for(std::string_view folder, std::string_view target) {
  const auto parts = uri::parse_target(target, "GET");
  if (!parts || folder.empty())
    return std::nullopt;
  std::string path(parts->ref.path); // the names below are views into it
  if (path.empty() || path.back() == '/')
    path += path.empty() ? "/index.html" : "index.html";
  std::string file(folder);
  for (const std::string_view raw : uri::path_segments(path)) {
    std::byte room[256]; // enough for an escaped name of 150 letters
    vtr::alloc::arena arena(room);
    const auto name = uri::decode(raw, arena);
    if (!name || !plain_name(*name))
      return std::nullopt;
    file += '/';
    file += *name;
  }
  return file;
}
```

<!-- output: examples/uri_files.out -->
```text
/ -> /srv/www/index.html
/news/ -> /srv/www/news/index.html
/img/logo%2Dsmall.png?v=3 -> /srv/www/img/logo-small.png
/../etc/passwd -> 404
/%2e%2e/%2e%2e/etc/passwd -> 404
/img%2F..%2F..%2Fetc%2Fpasswd -> 404
/index.html%00.png -> 404
/.git/config -> 404
// -> 404
http://www.example -> /srv/www/index.html
```

**The library decodes `%2F` to `/`, `%00` to a zero byte and `%2e%2e` to `..`, without a
word.** That is correct, and it is why `plain_name` looks at the name after decoding. It
says what is allowed and not what is forbidden, so there is no list to keep complete. What
it cannot see: that the name is one of a folder, that a file in there was never meant for
others, such as `backup.zip`, a link inside the folder that leads out of it, and on
Windows the names of devices, such as `NUL`. A client may also send a whole address, as
the last line shows; its scheme and its server are not looked at here.

If you `normalize` a target, check the result and not what came in: `/a/%2e%2e/b` becomes
`/b`. And refuse one that begins with `//` before that: `normalize` takes what follows for
a server.

## When it goes wrong

| You get | It means |
|---|---|
| nothing from `parse` or `parse_authority` | the text breaks the standard somewhere; it is not said where |
| nothing from `parse_target` | the same, or it is no target for this method: `/index.html#top`, or `http:` without a host |
| `outcome::malformed` from `resolve` or `normalize` | the text breaks the standard; for `resolve` also a base without a scheme |
| `outcome::invalid_escape` from `decode` | a `%` without two hexadecimal digits behind it; what `parse` or `parse_target` gave you has none |
| `outcome::no_room` | the arena is too small; nothing was written |

Refused are, among others, a space, a `\`, an `é` that is not written as `%C3%A9`, and
`[`, `]`, `|` or `{` in a path or a query. Browsers take most of these, so a link that
works for your user may be refused here. So is `[fe80::1%25eth0]`, an address with the
name of a network card.

Accepted, and perhaps a surprise:

- **The host is only checked for its characters.** `http://127.1/` and
  `http://2130706433/` have a host that is a name, here; for a browser, and for
  `getaddrinfo` on many systems, both are this very machine, 127.0.0.1. So a list of
  forbidden hosts does not keep a server from being sent to its own inside. Look at the
  address that you are about to connect to, after the name was looked up. And connect to
  the host that you checked; do not give the whole text to a second library, which may
  read it differently.
- **`host` is as it was written,** `Example.COM` or `ex%61mple.com`. To compare it with a
  name, `normalize` the whole address first and take the `host` of the result. A host
  alone does not work: `normalize("Example.COM", arena)` takes it for a path, and gives it
  back unchanged.
- **An IPv6 host comes in its brackets,** and `getaddrinfo` wants it without. `kind` is
  then `uri::host_kind::ipv6`; the others are `ipv4`, `reg_name` for a name, and
  `ipv_future`, which nobody uses.
- **A password can stand in `userinfo`.** Do not write a whole address into a log.

## Testing your program

These are plain functions from a text to a value, so a test is a list of texts. Take the
outputs above as a start, and add what your program is afraid of: an empty text, `%`,
`https:evil.example`, `/%2e%2e`, a name of a thousand letters, a parameter that comes
twice.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for the receiving side, and `web`'s router stands on it. It is experimental,
and not a general address library as long as it cannot encode. A laptop of 2014 took 112
ns to split an address of 69 characters into its parts ([measured](README.md#benchmarks)).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Encoding (the reverse of decoding)" breaks 4: whoever builds a link from what a person
  typed has to write it by hand, which is where mistakes are made. Wanted:
  `uri::encode(words, arena)`, and a way to set the parameters of a query.
- `const auto server = uri::parse_authority(parts->authority);` breaks 1: `parse` has
  looked at the host already, and it takes a second call and a second check to get it.
  Wanted: `parts->host()`.
- `std::println(" not an address");` breaks 2: nothing better can be said, as `parse` does
  not tell what is wrong or where. Wanted: `std::expected`, with the place and a text such
  as "a space at 22".
- `std::byte room[8192];` breaks 1: a program with a heap would rather have a
  `std::string` back. Wanted: `uri::normalize(link)`.
- `inline bool same_site(std::string_view page, std::string_view home) {` breaks 4:
  everybody who follows a link or a redirect needs it, and it is easy to get wrong.
  Wanted: `uri::same_origin(a, b)`.
- `const auto user = uri::decode(name->value, arena, uri::plus::space);` breaks 1: from
  the target to the text of a parameter it takes four steps, and `plus::space` is easy to
  forget. Wanted: `form.text("user", arena)`.
