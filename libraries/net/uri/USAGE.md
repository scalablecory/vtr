# uri: web addresses, without being fooled by them

`https://www.mybank.example@login.example/account` looks like your bank and goes to
`login.example`. `/\evil.example` looks like a page of your site, and a browser leaves it
there. `/img%2F..%2F..%2Fetc%2Fpasswd` looks like a picture and may be your password file.
Taking an address apart by hand, with a `find('/')` here and a `substr` there, gets such
cases wrong, and so does putting one together with a `+`.

Here an address is checked from its first character to its last, and then given to you in
its parts. A name becomes a safe part of an address in one call, and one more says whether
a link stays on your site, as a browser would read it.

**To fetch what is behind an address, you need none of this:**
[`web-client`](../web-client/USAGE.md) takes a whole address, with its `https://`, and
follows its redirects. This library is for a program that looks at addresses itself, or
makes them.

**When you must read an address exactly as a browser does, take
[ada](https://github.com/ada-url/ada)**. Browsers follow another standard, which repairs
where this one, RFC 3986, refuses.
[Boost.URL](https://www.boost.org/doc/libs/release/libs/url/) follows the same standard as
this library, and also changes any one part of an address. What is left for this library:
the redirect that stays, a server that answers a request from memory set aside for it, a
device without an operating system, or a program that wants six small source files and not
Boost.

## A first program

<!-- example: examples/uri_first.cpp -->
```cpp
// Says which server each link names, before anybody follows it. Takes one link on a line.
#include <cstdio>
#include <exception>
#include <iostream>
#include <print>
#include <string>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/uri/text.hpp>

namespace uri = vtr::uri;

bool show(std::string_view link) {
  const auto parts = uri::parse(link);
  if (!parts)
    std::println("no address: {}", uri::explain(link));
  else if (parts->host().empty())
    std::println("{} names no server", link);
  else
    std::println("{} goes to {}", link, parts->host());
  return parts.has_value();
}

int main(int argc, char**) try {
  if (argc > 1)
    return std::puts("usage: uri_first < LINKS, one on each line"), 1;
  bool good = true;
  for (std::string link; std::getline(std::cin, link);) {
    if (link.ends_with('\r')) // a file from Windows
      link.pop_back();
    if (link.size() >= 4095) { // a terminal cuts a line there, and the server may come later
      std::println("too long to tell where it goes");
      good = false;
    } else if (!link.empty()) {
      good = show(link) && good;
    }
  }
  if (std::ferror(stdin))
    return std::perror("the links cannot be read"), 1;
  return vtr::end_of_output(good ? 0 : 1);
} catch (const std::exception& e) { // what `println` throws when a disk is full
  std::fprintf(stderr, "the answers cannot be written: %s\n", e.what());
  return 1;
}
```

<!-- output: examples/uri_first.out -->
```text
$ ./uri_first < links.txt
https://www.mybank.example@login.example/account goes to login.example
http://[2001:db8::7]:8080/status goes to [2001:db8::7]
/news/today.html names no server
mailto:ann@example.com names no server
https:/login.example/account names no server
localhost:8080/status names no server
no address: a space after https://example.com/my
no address: a % without two hex digits behind it after https://***@example.com/100
```

Start it without the `<`, paste a link and press Enter; Ctrl-D ends it. A link from a
stranger does not belong on the command line, where a `&` or `$(...)` in it would run as a
command. A terminal has a trap too: Linux cuts a line at 4095 characters, and with a long
enough name and password in front of it, the server is what is cut off. So the program
names no server for a link of that length.

In the source of a web page a link is written differently: `&#64;` is an `@`. Take the
links out with something that reads HTML, not with `grep`, or the program names the wrong
server.

`parse` splits a link into `scheme`, `authority`, `path`, `query` and `fragment`, views
into your text. `host()`, `port()` and `userinfo()` take the second of these apart;
`port()` is a `std::optional`, with the usual one, such as 443, when none is written. For
the others there is a `has_...` beside each, such as `parts->has_query`, because `/find?`
with an empty query is not `/find`. The parts are as they were written: to compare or
count servers, [`normalize`](#follow-the-links-of-a-page) the address first, or
`Example.com` and `example.com` are two.

`explain` says what is wrong with an address that `parse` refused, for a person or a log.
It shows 40 characters of it at most, and none that a terminal obeys. A name and password
become `***`, but only when an `@` ends them: of `https://ann:12secret/`, where it was
forgotten, `explain` shows `https://ann:12`.

Two things need care:

- **`https:/login.example/account` names no server, says the standard; a browser goes to
  `login.example`,** when somebody types it, or clicks it on a page that is not itself
  `https`. So it does for `https:///login.example/` and `https:login.example`. This
  program only reports that they name none. For a link that you send on, see
  [below](#send-the-user-to-the-login-and-back).
- **What a person types is mostly not an address.** `localhost:8080` has the scheme
  `localhost`, and `www.example.com` is a path. If you ask a person for a web address,
  put `https://` in front of what does not begin with a scheme and `://`.

`<vtr/uri/text.hpp>` has all that this page uses. Link `vtr::uri`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send the user to the login, and back

Somebody opens a page, has to log in, and is to come back to it. So the page goes into the
link to the login:

<!-- example: examples/uri_login.cpp#build -->
```cpp
std::string link_to_login(std::string_view page) {
  return uri::with_query("https://shop.example/login", {{"next", page}});
}
```

`with_query` sets parameters: those that have the same name go, the others stay. Names and
values are encoded, so `&`, `%` or a space in them does no harm. For ticked boxes, of
which only the running program knows how many there are, it takes a
`std::vector<uri::parameter>`, too, in which a name may stand twice. `with_path` puts
names behind a path, and a `/` in one is `%2F`, not a new step:

<!-- example: examples/uri_login.cpp#links -->
```cpp
std::println("{}", uri::with_query("/find", {{"q", "fish & chips"}, {"page", "2"}}));
std::println("{}", uri::with_path("https://shop.example/files", {"J\u00fcrgen", "50% off.pdf"}));
std::println("{}", link_to_login(uri::with_query("/find", {{"q", "fish & chips"}})));
```

Both throw `vtr::malformed_data` when the address that you give them is none, and
`with_path` throws `vtr::invalid_argument` for a name that is empty, `.` or `..`. For one
part alone there is `uri::encode(text)`.

On the way back a stranger may have written the link, with an address of their own in
`next`:

<!-- example: examples/uri_login.cpp#login -->
```cpp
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
```

Here are the three links from above, and then what is sent, and where it leads:

<!-- output: examples/uri_login.out -->
```text
/find?q=fish%20%26%20chips&page=2
https://shop.example/files/J%C3%BCrgen/50%25%20off.pdf
https://shop.example/login?next=%2Ffind%3Fq%3Dfish%2520%2526%2520chips
/login?user=J%C3%BCrgen+M&next=%2Ffind%3Fq%3Dfish%2520%2526%2520chips
  Jürgen M goes to https://shop.example/find?q=fish%20%26%20chips
/login?user=ann
  ann goes to https://shop.example/
/login?user=ann&next=https%3A%2F%2Fevil.example%2F
  ann goes to https://shop.example/
/login?user=ann&next=//evil.example
  ann goes to https://shop.example/
/login?user=ann&next=%2F%5Cevil.example
  ann goes to https://shop.example/
/login?user=ann&next=https%3Aevil.example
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

`home` is your own site, made once, when the server starts:

<!-- example: examples/uri_login.cpp#home -->
```cpp
const uri::site home("https://shop.example/");
```

A misspelled one, `https:/shop.example/` or `shop.example`, throws there, and the message
says what is missing. Make it in `main`, inside its `try`: what a global variable throws,
nobody catches.

**`home.within(link)` is the one call to make for a redirect.** It puts the link together
with your address, and gives a whole address on your site, or nothing. Send what it gives,
and never `link` itself, which may mean something else to a browser. It says no to:

- another scheme, host or port, `//evil.example` among them, and `http:evil.example`,
  which has no host here, and to a browser on your `https` page is another site;
- what is no address, such as `/\evil.example`, which a browser reads as
  `//evil.example`, or one with a tab or a line break in it;
- a name and password before the host: `//ann:pw@shop.example` is your server, and would
  log your user in as somebody else where the browser sends such a name along.

A list of such links was tried in a browser: none that this call lets through leaves the
site there ([how](README.md#verification)). What it cannot know is what your own pages do:
if `/out?to=...` sends people on, it has to ask as well.

`parse_target` takes what stands after `GET` in a request, and the method, as `*` is for
`OPTIONS` only, and `example.com:443` is a server with `CONNECT` and otherwise the scheme
`example.com`. Its `ref` has the same parts as the result of `parse`. A single wrong
escape anywhere makes the whole target a 400, and so does a `|`, `[`, `]`, `{` or `}` in a
query, which browsers send as they are: `/find?tag[]=red`, typed or in a link of yours,
gets no further. A form is no trouble, as a browser escapes all of these in it, nor is a
link from `with_query`.

`form` reads a query, or the body that a form sent. `text` gives the first value with that
name, decoded, a `+` as a space. It is nothing when there is no such field: an unticked
box is not sent at all, and a field that was left empty comes as `page=`, which is an
empty text. `for (const uri::query_param& p : sent)` goes through all of them, `p.name`
and `p.value` as they were sent, for `uri::decode(p.value, uri::plus::space)`. A `form` is
a view, too: the text that it reads has to stay in a variable of yours.

What is decoded may hold anything: quotes, line breaks, `<script>`, bytes that are no
UTF-8. Escape `user` before you write it into a page or a log. And limit how long a target
may be, as each text takes as much memory as was sent.

## Follow the links of a page

A page links to `../guide/install.html`, to `./install.html#linux` and to
`HTTPS://Docs.Example:443/guide/%69nstall.html`. Those are one page. This collects the
pages of one site, each once:

<!-- example: examples/uri_links.cpp#collect -->
```cpp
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
```

<!-- output: examples/uri_links.out -->
```text
skipped my notes.html: a space after my
https://docs.example/
https://docs.example/guide/install.html
https://docs.example/guide/start.html
https://docs.example/guide/start.html?lang=fr
https://docs.example/news
```

A `site` may be made of one of its pages: a link without a server is then read as on that
page. `without_fragment` leaves out the place in the page, `#linux`, and gives a view of
your text. To send a link to another server, `uri::with_host(link, "cdn.example")`
exchanges the host of a whole address. The old port, name and password go with the old
host, and `"cdn.example:8080"` gives it another port.

What `within` gives is tidied up, so that one page has one address. For links
to any site there are its two halves: `uri::resolve(base, link)` puts a link together with
the address of the page that it stands on, and `uri::normalize(whole)` tidies it up. Both
give a `std::optional<std::string>`. `uri::same_origin(a, b)` compares two whole addresses
as RFC 6454 does; it does not look at a name and password, so it is not the check for a
redirect.

Tidied up, the scheme and the host are in small letters. The escapes of letters, digits,
`-`, `.`, `_` and `~` are gone, and the others in capitals, `%2f` as `%2F`. Unless the
path is a relative one, `.` and `..` go, too. For `http` and `https`, the usual port goes,
and an empty path becomes `/`. Everything else stays different: `/` and `/index.html`,
`/a%40b` and `/a@b`, `?a=1&b=2` and `?b=2&a=1`, `http` and `https`, `example.com` and
`example.com.`, two ways to write one IPv6 address. So you may see a page twice under two
names.

If the links come out of HTML, first turn `&amp;` and its like into characters. If the
page has a `<base>`, resolve its address against the page's own, and make the `site` of
the result. The same server is not always the same site: with `example.com/~ann/` and
`example.com/~bob/`, compare the beginning of the path, too.

## Find the file for a request

The names in a path come from a stranger, too. Here the path is split at its real slashes,
each name is decoded, and only a harmless one gets through. It decodes into a room of its
own, which a program without a heap does everywhere:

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

**Without a heap,** there is no `site`: `resolve_same_origin(home, link)`, which it calls,
`encode`, `decode`, `normalize` and `resolve` take an [arena](../../core/arena/USAGE.md)
as their last argument, and give a `std::string_view` into it. **When `encode` or `decode`
has nothing to change, it is a view of the text that you gave,** so both have to stay.
Else you get a `uri::outcome`: `no_room`, `malformed`, or from `decode` `invalid_escape`.
They are in `<vtr/uri/percent.hpp>`, `encode.hpp`, `normalize.hpp` and `origin.hpp`, whose
comments say how much each takes. Then link `vtr::arena`, too.

## When it goes wrong

| You get | It means |
|---|---|
| nothing from `parse` | the text breaks the standard; `explain` says where |
| nothing from `parse_target` | the same, or it is no target for this method: `/index.html#top`, or `http:` without a host |
| nothing from `resolve` or `normalize` | the text breaks the standard; for `resolve` also a base without a scheme |
| nothing from `within` | the link leads elsewhere, or is no address |
| `vtr::invalid_argument` from `site` | your own address is misspelled; `what()` says how |
| nothing from `resolve_same_origin` | as from `within`, or your `home` is no address |
| nothing from `form::text` | no such field, or a `%` in it without two hexadecimal digits behind it, which a query from `parse` or `parse_target` never has |
| nothing from `decode` | such a `%` |
| `vtr::malformed_data` from `with_query` or `with_path` | the address that your program gave is none |
| `vtr::invalid_argument` from `with_path` | a name that is empty, `.` or `..`, which cannot stand in a path |
| `vtr::malformed_data` from `with_host` | the address is none, or names no server: `resolve` a link such as `/logo.png` first |
| `vtr::invalid_argument` from `with_host` | the new host is none; an IPv6 address needs its brackets |
| `outcome::no_room`, with an arena | it is too small; give back what `resolve_same_origin` took of it before, with a [mark](../../core/arena/USAGE.md) |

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
- **`host()` is as it was written,** `Example.COM` or `ex%61mple.com`. To compare it with
  a name, `normalize` the whole address first, keep the result in a variable, and take the
  `host()` of its parts, which are views into it. A host alone does not work:
  `normalize("Example.COM")` takes it for a path, and gives it back unchanged.
- **An IPv6 host comes in its brackets,** and `getaddrinfo` wants it without.
  `uri::parse_authority(parts->authority)` gives its `kind`, `uri::host_kind::ipv6`; the
  others are `ipv4`, `reg_name` for a name, and `ipv_future`, which nobody uses.
- **A password can stand in `userinfo()`.** Do not write a whole address into a log.

## Testing your program

These are plain functions from a text to a value, so a test is a list of texts. Take the
outputs above as a start, and add what your program is afraid of: an empty text, which is
an address, `%`, `http:evil.example`, `/%2e%2e`, a name of a thousand letters, a parameter
that comes twice.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for links, forms and redirects of programs that write their addresses by the
standard. What it refuses although a browser takes it, such as an `é` or a `|`, it will go
on refusing: a program that has to read whatever people paste is better served by `ada`.
There is no call that exchanges the scheme or the port alone.
