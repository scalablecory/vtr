# tls-stream: TLS 1.3 over a stream you already have

A TCP connection carries bytes anyone on the path can read and change. TLS 1.3 puts a
handshake in front of them that checks who the server is, then seals every byte. This
library is TLS as a stream: give it a connected transport (io_uring TCP on Linux, the
in-tree stack's TCP on a board, a simulated stream in a test) and `tls`'s client or
server, and it gives back an `io::byte_stream`. Code written against the stream concept,
`http` among it, then runs over TLS unchanged.

Today a program on Linux takes OpenSSL, or runs `openssl s_client`, which at least shows
the handshake. It does not refuse it, though: asked for `www.shop.test` at a server whose
certificate says `shop.test`, `s_client -verify_hostname www.shop.test` printed "verify
error:num=62:hostname mismatch", then sent the line anyway, printed the answer and ended
with success. A program must ask OpenSSL for each check. Here, with the authenticator as
given, a wrong name, a stranger's authority and an expired certificate end the handshake:
there is nothing to forget. Take this library for a program on `vtr`, on a board without
an operating system, or one whose every byte of memory is known before the first
connection; it has not been independently reviewed (decision 0045), and OpenSSL has.

## A first program

`tls_first` connects to a server, checks its certificate against the authority in a PEM
file and the name on the command line, sends a line and reads the answer to the end.
`main` builds the client's configuration: whom it trusts, where its random numbers and its
time come from, and the name it expects.

<!-- example: examples/tls_first.cpp -->
```cpp
// Talks to a server over TLS 1.3: connects over TCP, checks the server's certificate against the
// authorities in a PEM file and the name on the command line, sends a line, reads the answer to
// the server's close_notify and sends its own.
//
//   tls_first ADDRESS PORT NAME AUTHORITIES.pem
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/x509/pem.hpp>

namespace io = vtr::io;
namespace tls = vtr::tls;
using provider = tls::default_provider;
using authenticator = tls::x509_authenticator<provider::schemes>;

// The time a certificate is checked against.
struct wall_clock {
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
  }
};

// One connection's memory: records in, records out, plaintext waiting to be sealed, and the
// handshake's messages. Each connection has its own.
struct connection_buffers {
  std::byte in[tls::max_record], out[2 * tls::max_record], plain[4096], handshake[16384];
};

// How long the server may take for all of it: the handshake, the answer, its close_notify.
constexpr vtr::time::duration time_limit = vtr::time::milliseconds(5000);

vtr::task<void> talk(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint server,
                     const tls::client_config<provider, authenticator>& config,
                     connection_buffers& buffers, int& status) {
  tls::client<provider> client(config, buffers.handshake);
  try {
    auto tcp = co_await vtr::uring::connect(ring, server);
    if (!tcp) {
      std::puts("no connection: the ring is full");
      co_return;
    }
    // It cannot move: it stays here until quiesce() has returned.
    tls::stream_state tls_stream(client, std::move(*tcp),
                                 {.in = buffers.in, .out = buffers.out, .plain = buffers.plain});
    io::cancel_source give_up;
    vtr::exec::executor::deadline limit(loop, give_up, loop.now() + time_limit);
    bool connected = false;
    try {
      connected = co_await tls_stream.handshake(give_up.token());
      if (!connected)
        std::puts("no answer: the handshake took longer than 5 s");
      else {
        std::printf("connected: TLS 1.3, cipher suite 0x%04x\n", client.cipher_suite());
        // The io::byte_stream, for code written against it. While it lives the connection
        // does; destroying it closes the connection.
        auto stream = tls_stream.handle();
        char line[] = "hello from vtr\n";
        auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(line, sizeof line - 1)));
        out.set_region(0, sizeof line - 1);
        (void)co_await io::write_all(stream, std::move(out), give_up.token(), io::flush);
        std::byte answer[1024];
        bool whole = false;
        for (;;) {
          const auto got = co_await stream.read(vtr::lease::borrow(answer), give_up.token());
          if (!got.status || *got.status == 0) {
            whole = got.status.has_value(); // 0 is the server's close_notify; else the limit
            break;
          }
          std::printf("the server says: %.*s", static_cast<int>(got.buffer.size()),
                      reinterpret_cast<const char*>(got.buffer.bytes().data()));
        }
        if (!whole)
          std::puts("no answer: the server took longer than 5 s, the answer may be short");
        else {
          // Our close_notify: the server's side ends as cleanly as ours.
          (void)co_await stream.write(vtr::lease::borrow(std::span(answer, 0)), give_up.token(),
                                      io::flush | io::end);
          std::puts("the server closed the connection with close_notify, and so did we");
          status = 0;
        }
      }
    } catch (const vtr::failure& failed) {
      if (const auto alert = tls_stream.failure())
        std::printf("refused: %s, by %s\n", tls::alert_name(*alert),
                    tls_stream.peer_failed() ? "the server" : "us");
      else if (connected && failed.is(vtr::errc::connection_reset))
        std::puts("cut off: the connection ended without close_notify, the answer may be short");
      else
        std::printf("failed: %s\n", failed.what());
    }
    tls_stream.close();
    co_await tls_stream.quiesce(); // before the state and its buffers go
  } catch (const vtr::failure& failed) {
    std::printf("no connection: %s\n", failed.what());
  }
}

int main(int argc, char** argv) {
  const auto address = argc > 4 ? io::parse_ipv4(argv[1]) : std::nullopt;
  std::uint16_t port = 0;
  const char* const port_end = argc > 4 ? argv[2] + std::strlen(argv[2]) : nullptr;
  if (!address || std::from_chars(argv[2], port_end, port).ptr != port_end || port == 0) {
    std::puts("usage: tls_first ADDRESS PORT NAME AUTHORITIES.pem");
    return 2;
  }

  // Every certificate in the file is an authority this client trusts.
  std::ifstream file(argv[4]);
  const std::string text{std::istreambuf_iterator<char>(file), {}};
  const auto authorities = vtr::x509::read_pem(text);
  if (!authorities) {
    std::printf("%s: %.*s\n", argv[4], static_cast<int>(describe(authorities.error()).size()),
                describe(authorities.error()).data());
    return 1;
  }
  authenticator trust(authorities->certificates());

  vtr::random::getrandom_source entropy;
  auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  wall_clock clock;
  vtr::uring::ring ring;
  if (!random || !ring.init()) {
    std::puts("no random numbers, or no io_uring");
    return 1;
  }
  const tls::client_config<provider, authenticator> config{.random = *random,
                                                           .clock = tls::clock_ref(clock),
                                                           .authenticator = trust,
                                                           .server_name = argv[3]};

  vtr::uring::monotonic_clock monotonic;
  vtr::exec::executor loop{vtr::time::clock_ref(monotonic)};
  static connection_buffers buffers; // 70 KB, outside the coroutine's frame
  int status = 1;
  vtr::exec::run(loop, talk(ring, loop, {*address, port}, config, buffers, status), ring);
  return status;
}
```

The test runs it against servers on this machine, which are Python's `ssl` module and so
OpenSSL, with certificates `openssl` makes for each run (`examples/tls_peers.py`):

<!-- output: examples/tls_first.out -->
```text
$ tls_first 127.0.0.1 4433 shop.test authority.pem
connected: TLS 1.3, cipher suite 0x1302
the server says: hello, vtr
the server closed the connection with close_notify, and so did we
$ tls_first 127.0.0.2 4433 www.shop.test authority.pem
refused: bad_certificate, by us
$ tls_first 127.0.0.3 4433 shop.test authority.pem
refused: unknown_ca, by us
$ tls_first 127.0.0.4 4433 shop.test authority.pem
refused: unexpected_message, by us
$ tls_first 127.0.0.5 4433 shop.test authority.pem
connected: TLS 1.3, cipher suite 0x1302
cut off: the connection ended without close_notify, the answer may be short
$ tls_first 127.0.0.6 4433 shop.test authority.pem
no connection: connection refused
$ tls_first 127.0.0.7 4433 shop.test authority.pem
no answer: the handshake took longer than 5 s
$ tls_first
usage: tls_first ADDRESS PORT NAME AUTHORITIES.pem
```

What to notice:

- **Two objects: the state and its stream.** `stream_state` owns the TCP connection and
  runs the handshake; it cannot move, so it is built where it lives. `handle()` is the
  `io::byte_stream` you read and write, and hand to code that takes a stream by
  reference: a handle that is destroyed or assigned over closes the connection. The state
  goes last, in three steps: end the write side with an awaited write with `io::end` (that
  is our close_notify; when it returns, TCP has everything), `close()`, then `co_await
  quiesce()`; then the client and the buffers may go. `shutdown_write()` ends the write
  side without waiting: use it when you still read the peer's answer, since a `close()`
  drops what TCP hasn't taken yet. `close()` alone ends like an abort: the peer sees a cut
  connection.
- **Every check is in the handshake**, with `x509_authenticator` as given here (a name
  required): the name (`server_name`, sent as SNI when it is a DNS name; an address is
  checked against the certificate's address entries), the chain up to an authority you
  gave, each signature, and the validity at `clock`'s time. A failure is the alert the
  client sends (`bad_certificate`, `unknown_ca`, `certificate_expired`), thrown from
  `handshake()`; the server gets that alert too. The expired case is `tls`'s
  `leaf_expired` test, not a server here.
- **Every wait has a limit.** The handshake, the write and each read take the token of
  one `deadline`: the server has 5 s for all of it (the last server says nothing). A read
  canceled so returns no count, and only 0, the server's close_notify, means the answer is
  whole. A connection that ends without one (the fifth server) throws
  `connection_failure`: whoever cuts TCP short cannot make a short answer look whole.
- **The random numbers are a generator you give.** `hmac_drbg` seeded from `getrandom`:
  the keys of every connection come from it. Two clients may share one generator, on one
  core.
- **Each write is a record of its own,** also one that says `io::more` ([more, write or
  flush](../../io/async-io/USAGE.md#say-whether-more-is-coming)): it is encrypted at once,
  unless one before it is still being sent, and each costs 22 bytes more on the wire. So
  gather small pieces in one buffer first.

What it costs: the buffers are the caller's, 70,415 bytes for each connection (a record
in, two out, 4 KiB of plaintext, 16 KiB for the handshake's messages), the most a
connection holds whatever the peer sends; two connections at once need two. For each
connection nothing else is allocated but coroutine frames, from the default pool: with
GCC 14's debug build (`tools/frames/frames.py list`), `talk` is 6544 bytes with the client
in it, the pump 368, a read 240, the handshake 176. The program is about 300 KB of code.
The authorities are read once, onto the heap.

Link `vtr::tls-stream`; the program also links `vtr::uring`, `vtr::executor`,
`vtr::random-linux` and `vtr::x509`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Serve over TLS

A server is the same stream over `tls::server`: its configuration holds the certificate
chain, as DER with the leaf first, and the key that signs for it, besides its generator
and clock. The example's credentials are fixed test ones; a server reads its own:

<!-- example: examples/stream_example.cpp#credentials -->
```cpp
const bytes leaf = example::unhex(example::leaf_hex), root = example::unhex(example::root_hex);
const std::span<const std::byte> chain[] = {leaf};    // DER, the leaf first
auto key = signer::from_private(example::leaf_key()); // the P-256 key's 32 bytes
auto anchor = x509::parse_trust_anchor(root);
if (!key || !anchor)
  return 1;
const x509::certificate anchors[] = {*anchor};
auth_t auth(anchors);
const tls::client_config<provider, auth_t> ccfg{.random = *cd,
                                                .clock = tls::clock_ref(clock),
                                                .authenticator = auth,
                                                .server_name = "server.test"};
const tls::server_config<provider, signer> scfg{
    .random = *sd, .clock = tls::clock_ref(clock), .certificates = chain, .key = *key};
```

Once the handshake is done, it reads and writes as the client does. Here it reads to the
client's close_notify, then answers and sends its own in the same transport write as the
answer (`io::flush | io::end`), so the client knows the answer is whole. The test's
client sends close_notify; a server facing strangers bounds what it keeps of a request and
how long it waits (a size limit, and a deadline's token to the handshake and each read):

<!-- example: examples/stream_example.cpp#serve -->
```cpp
template <class S>
task<void> server_side(S& s, bool* ok, std::string* got, bool* eof) {
  try {
    if (!co_await s.handshake())
      co_return; // canceled
    std::printf("server: connected\n");
    co_await hear(s, got, eof); // to the client's close_notify
    co_await say(s, "hello back\n", io::flush | io::end, ok);
  } catch (const vtr::failure& f) {
    std::printf("server: failed: %s\n", f.what());
  }
}
```

Each connection takes its own `tls::server` and buffers, with `out` large enough for the
server's first flight: its chain and about 400 bytes (`2 * tls::max_record` holds a chain
of 16 KiB, though a client with 16 KiB of handshake storage, as here, takes a little
less). `examples/https` serves HTTP/1.1 and HTTP/2 this way, on io_uring and on the
in-tree stack, against curl and `openssl s_client`.

## When it goes wrong

The values are data: a read's count (0 at close_notify), and `canceled` for an operation
whose own token was canceled (the handshake's `false`). Everything else is thrown from the
operation that meets it (`vtr/core/failure.hpp`'s kinds), after the buffer it was given
went back to its owner; the alert is the detail, so `e.is(tls::alert::unknown_ca)`
asks for one:

| You see | Because | Do |
|---|---|---|
| `authentication_failure`, the alert `bad_certificate` | the certificate is not for `server_name` | check the name you asked for; no data was sent |
| `authentication_failure`, `certificate_expired` | out of date, or not yet valid, at `clock`'s time | check the clock |
| `authentication_failure`, `unknown_ca` | the chain ends at no authority you gave | give the authority, never a way around it |
| `authentication_failure`, `certificate_unknown` | no `server_name` given, or a chain over 8 certificates | give the name |
| `authentication_failure`, `unsupported_certificate`, `decrypt_error` | a key or algorithm the provider lacks; a signature that does not verify | nothing: the server is not who it says |
| `protocol_failure`, `unexpected_message` and others | the peer speaks no TLS 1.3, or broke it | another port; TLS 1.2 is not supported |
| `connection_failure` (`connection_aborted`), `internal_error` | a name that is neither a DNS name nor an address, or no random numbers: nothing reached the server | a defect in the program |
| `connection_failure` (`connection_reset`) | the transport ended without close_notify | treat what was read as cut off |
| `connection_failure` (`connection_refused`), from `connect` | nothing listens there | another address |
| `state_conflict`, `invalid_argument`, `io_failure` | misuse: after `close()`, before the handshake, a second handshake, a lease with no room | a defect in the program; the README's Errors has each |

`failure()` names the alert, and `peer_failed()` says whether the server sent it. After an
alert the stream is broken: every later read and write throws the same. Every handshake
and read waits as long as the peer makes it, unless its token says otherwise: the first
program gives all of them one deadline, and `examples/https` gives the handshake 10 s.

## Testing your program

The transport is any converted `io::byte_stream`, so a test puts the client and a server
on the two ends of a simulated pair and runs both in one simulated world, with no sockets
and no clock (`examples/stream_example.cpp`):

<!-- example: examples/stream_example.cpp#pair -->
```cpp
sim::world w(1);
sim::io_backend b(w);
auto [x, y] = sim::make_stream_pair(b);
buffers cb, sb;
tls::client<provider> client(ccfg, cb.storage);
tls::server<provider, signer> server(scfg, sb.storage);
tls::stream_state cs(client, std::move(x), cb.spans());
tls::stream_state ss(server, std::move(y), sb.spans());

bool oks[2] = {}, eofs[2] = {};
std::string got[2];
if (!w.run(both(cs, ss, oks, got, eofs)))
  return 1;
```

<!-- output: examples/stream_example.out -->
```text
client: connected
server: connected
server read: hello over tls
client read: hello back
close_notify both ways: yes
```

`sim::make_stream_pair` can also accept writes in part (`partial_write`) or split them
(`max_chunk`), which is how
`tests/stream_test.cpp` runs the byte stream contract suite over TLS. The example's
credentials are fixed (`libraries/security/tls/examples/credentials.hpp`), with a clock
inside their validity.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A client checks what it must, refuses what it must, and tells a clean end from a cut one,
against OpenSSL, with every byte of its memory the caller's. What gets in the way is
everything around it: the generator, the clock, the buffers and the authority file are the
program's to build, in thirty lines before the first byte.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `struct wall_clock {` breaks 1: every program writes the same eight lines for the time a
  certificate is checked at. Wanted: `tls::system_clock` where there is one.
- `auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});`
  breaks 1: the generator is two objects from two libraries and an `std::optional`.
  Wanted: `tls::client_config::from_system(trust, name)`, with the generator and clock of
  the platform.
- `std::ifstream file(argv[4]);` breaks 1: a file of authorities is read by hand into a
  string before `read_pem` sees it. The system's list is one call,
  `x509::system_anchors()` (`vtr::x509-system`), which the first program does not use
  because its test brings its own authority. Wanted: `x509::read_pem_file(path)`.
- `struct connection_buffers {` breaks 1: four buffers sized by rules in a header comment
  (a record, two, any, 16 KiB). Wanted: `tls::stream_buffers::storage<>` with those sizes.
- `auto stream = tls_stream.handle();` breaks 1: the state and the stream are two objects,
  a handle that goes closes the connection, and the state's end is three steps (our
  close_notify, `close()`, `quiesce()`), of which leaving out the first looks like an
  attack to the peer. Wanted: one object, whose graceful end is one `co_await`.
- `vtr::exec::executor::deadline limit(loop, give_up, loop.now() + time_limit);` breaks 2:
  without a token, a handshake or a read waits for ever on a peer that says nothing, and
  a deadline is three objects. Wanted: a time limit in the stream's configuration.
- `std::printf("connected: TLS 1.3, cipher suite 0x%04x\n", client.cipher_suite());`
  breaks 2: the suite is a number (0x1302 is TLS_AES_256_GCM_SHA384). Wanted:
  `tls::suite_name(client.cipher_suite())`.
- `out.set_region(0, sizeof line - 1);` breaks 1: writing a string is a lease, a region
  and a cast. Wanted: `co_await io::write_all(stream, "hello from vtr\n")`.
- "TLS 1.2 and earlier, and client certificates" breaks 4: `tls` does not support them,
  so a server that speaks only TLS 1.2 (many devices still do) or that asks for a client's
  certificate cannot be reached. Wanted: client certificates; TLS 1.2 only
  where a decision record says so.
- `auto key = signer::from_private(example::leaf_key()); // the P-256 key's 32 bytes`
  breaks 1: a server's key is 32 raw bytes, not read from the PEM file `openssl` writes
  (its chain is: `read_pem(text)->encoded()`, DER with the leaf first). Wanted: a PEM key
  reader.
- "Not independently reviewed" breaks 4: as for `crypto`, no outside review has read the
  record layer, the handshake or this adapter. Wanted: one, before anything that matters
  depends on it.
- Held by the release check: `tests/stream_test.cpp`.
