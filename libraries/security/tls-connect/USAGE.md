# tls-connect: a secure connection to a server by its name

You speak a protocol for which there is no library here, a mail server's or one of your
own, and it has to go over TLS. `co_await tls::connect(net, "imap.example", 993)` looks
the name up, connects, shakes hands and makes sure that it is `imap.example` who answers.
What you get reads and writes like any stream. For web pages and services take
[web-client](../../net/web-client/USAGE.md), which stands on this. With OpenSSL you write
these steps yourself, and forgetting the one that checks the name goes unnoticed.

It runs on Linux with io_uring and [on Windows](#on-windows).

## A first program

A mail server says what it is in its first line.

<!-- example: examples/mail_hello.cpp -->
```cpp
// Which software answers at a mail server? It says so itself, in the first line (IMAP over TLS).
#include <cstdio>
#include <print>
#include <string>
#include <vtr/buffer/line_reader.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/tls/connect.hpp>

using namespace vtr;
using namespace vtr::literals;

task<void> say_hello(auto& net, std::string_view server) {
  auto mail = co_await tls::connect(net, server, 993, {.within = 10_s});

  std::string bye = "a1 LOGOUT\r\n";
  std::byte room[2048], cut[2048];
  line_reader lines(lease::borrow(cut));
  while (true) {
    const auto got = co_await mail.read(lease::borrow(room));
    if (*got.status == 0)
      break; // it said goodbye
    auto rest = got.buffer.bytes();
    while (const auto line = lines.next(rest)) {
      std::println("{}", *line);
      if (line->starts_with("* OK")) {
        auto out = lease::borrow(std::as_writable_bytes(std::span(bye)));
        out.set_region(0, static_cast<std::uint32_t>(bye.size()));
        co_await io::write_all(mail, std::move(out), {}, io::write_option::flush);
      }
    }
    if (lines.too_long())
      break;
  }
  co_await mail.finish();
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: mail_hello SERVER"), 1;
  net::run([&](auto& net) { return say_hello(net, argv[1]); });
} catch (const failure& e) { // no such name, nobody answers, or it is somebody else
  std::println("{}: {}", argv[1], e.what());
  return 1;
}
```

<!-- output: examples/mail_hello.out -->
```text
$ mail_hello imap.example
* OK [CAPABILITY IMAP4rev1] Lettuce ready.
* BYE Until tomorrow.
a1 OK Logout completed.
$ mail_hello false.example
false.example: its certificate is from nobody that is trusted here
$ mail_hello www.example
www.example: nobody answers there
$ mail_hello nowhere.example
nowhere.example: there is no such name
```

The second server has a certificate from an authority that this system does not know, and
the program has sent it nothing of its own. Link `vtr::tls-connect` and `vtr::net-system`,
the network of the system you build for.

`co_await mail.finish()` says goodbye and waits up to five seconds for the server's. A
stream that just goes hangs up; what it was sending has a second to end, and `net::run`
waits for that. If the server hangs up without a goodbye, a read throws, because what you
have may be only a part of what it sent.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Choose whom to trust, and what to speak

A lamp in your house has a certificate that your own authority signed, and speaks one of
two versions of its protocol. The options are the last argument:

<!-- example: examples/lamp_app_test.cpp#app -->
```cpp
// The program's own: the first word that a lamp says, "on" or "off".
task<std::string> lamp_state(auto& net, auto& names, std::string_view host, std::uint16_t port,
                             tls::trust authorities, tls::time_source clock) {
  static constexpr std::string_view spoken[] = {"lamp/2", "lamp/1"};
  auto lamp = co_await tls::connect(
      net, names, host, port,
      {.within = 2_s, .authorities = authorities, .clock = clock, .alpn = spoken});
  std::array<char, 16> word;
  const auto got = co_await lamp.read(lease::borrow(std::as_writable_bytes(std::span(word))));
  std::string said(lamp.alpn());
  said.append(": ").append(word.data(), *got.status);
  co_await lamp.finish();
  co_return said;
}
```

Each has a default:

- `.within`: the time for all of it, 30 seconds. After it, reads and writes have no limit
  but a token's.
- `.authorities`: a list from `x509::read_pem`, or a span of certificates. Then nobody
  else is trusted. Left out, it is whom the system trusts, read anew for each connection.
- `.clock`: what tells the time by which certificates are checked, for a machine whose
  system does not.
- `.alpn`: the protocols that you can speak, the favorite first. `alpn()` of the stream
  says which one the server chose, and is empty when it chose none.
- `.cpu`: what your processor has for ciphers, for a program that moves much data. On
  x86-64 it is `x86_64::crypto_features()`. Left out, AES runs in portable code, which is
  much slower.

`names` is a resolver of your own; without it the system's is asked. A connection that is
open already, after STARTTLS or through a proxy, becomes secure with
`tls::over(net, std::move(stream), "imap.example")`.

### On Windows

Without `.authorities` both calls trust whom Windows trusts, and refuse as `distrusted`
what Windows distrusts: a server's own certificate or one that vouches for it. The same
holds with a list from `x509::system_anchors()` in `.authorities`; a span of its
certificates has lost it.

- **Windows may add an authority to its list.** It brings only some of those that it
  trusts. When a server's is missing or no longer good, Windows is asked for it, and keeps
  it for all programs, as after any program that asks.
- **That holds up everything else on the loop,** by up to about 65 ms for a program's
  first such server and 1 to 4 ms for later ones. A program that serves people while it
  connects to strangers should know it.
- **Nobody asks Microsoft.** A server whose authority Windows would have to fetch stays an
  `unknown_authority`, though a browser opens it.

## When it goes wrong

Until there is a connection you see a `net::connect_error`, then a `tls::connect_error`,
each with a text for people. By kind:

- `vtr::authentication_failure`: the certificate is `expired`, `not_yet_valid`, for an
  `other_name`, from an `unknown_authority`, `distrusted` by the system, a
  `bad_certificate`, or not the one that `.exactly` names (`other_certificate`). There is
  no option that accepts any certificate.
- `vtr::connection_failure`: no such name, nobody there, `cut_off`, `refused`,
  `timed_out`.
- `vtr::protocol_failure`: `not_tls`, or `no_common_version`: only TLS 1.3 is spoken here,
  which some old servers do not know.
- `vtr::state_conflict`: this machine lacks something: `no_authorities`, `no_clock`, or a
  clock that was never set, `clock_not_set`.
- `vtr::out_of_space`: no memory or socket is left.

A device that made its own certificate, without an authority, is refused also when that
certificate is in `.authorities`. Give the certificate to `.exactly` instead, or its
SHA-256 fingerprint, a text such as `AB:CD:...` with all 32 pairs: then the server has to
have this one, in its dates, and its key. The name does not matter, for whoever has the
key is the one that you mean. Get either from the device itself: over a network that
others can change, the first one to answer may be somebody else. A text that is no
fingerprint is a `vtr::invalid_argument` (`bad_fingerprint`).

Each connection is one block of 64 KiB of pages, with every buffer in it, also while it is
idle. Beside it only waiting calls take memory, for their frames.

## Testing your program

The lamp's end is `secure_peer`, and `test_credentials` has a certificate for
`server.test`, the authority that signed it, and a clock that you can move:

<!-- example: examples/lamp_app_test.cpp#lamp -->
```cpp
task<void> be_a_lamp(auto& net, auto& door, const tls::testing::test_credentials& ours) {
  static constexpr std::string_view old[] = {"lamp/1"};
  auto caller = co_await door.accept();
  tls::testing::secure_peer lamp(net, std::move(*caller), ours.who(old));
  if (const bool trusted = co_await lamp.greet(); trusted) {
    co_await lamp.say("on");
    co_await lamp.finish();
  }
  co_await lamp.quiet();
}

task<std::string> state_on(auto& net, std::string_view host, std::uint64_t later_ms) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  tls::testing::test_credentials ours;
  ours.clock.ms += later_ms;
  auto door = net.listen({here, 0});
  task<void> lamp = be_a_lamp(net, door, ours);
  net::testing::made_up_names names(net.loop(), {{"server.test", here}, {"other.test", here}});
  net.loop().spawn(std::move(lamp));
  std::string said;
  try {
    said = co_await lamp_state(net, names, host, door.local_endpoint().port(), ours.authorities(),
                               ours.clock);
  } catch (const failure& e) {
    said = e.what();
  }
  co_await net.loop().sleep_for(50_ms); // the lamp still uses all of this
  co_return said;
}
```

<!-- example: examples/lamp_app_test.cpp#cases -->
```cpp
const auto state = [](std::string_view host, std::uint64_t later_ms) {
  return net::run([&](auto& net) { return state_on(net, host, later_ms); });
};
std::println("today:       {}", state("server.test", 0));
std::println("in a year:   {}", state("server.test", 365 * 86'400'000ULL));
std::println("another one: {}", state("other.test", 0));
```

<!-- output: examples/lamp_app_test.out -->
```text
today:       lamp/1: on
in a year:   its certificate has expired
another one: its certificate is for another name
```

They are in `vtr/tls/testing/`. The key of `test_credentials` is known to everybody.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Connecting is ready for use, with its refusals. Reading and writing text over the stream
is still work by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `out.set_region(0, static_cast<std::uint32_t>(bye.size()));` breaks 1: a text that is
  sent has to be made a lease of bytes first. Wanted:
  `co_await io::write_text(mail, "a1 LOGOUT\r\n");`.
- `while (const auto line = lines.next(rest)) {` breaks 1: reading lines takes two buffers
  and two loops. Wanted: `while (const auto line = co_await io::read_line(mail))`.
- "Nobody asks Microsoft." breaks 4: on Windows a few good servers are refused. Wanted: it
  is asked, beside the loop.
