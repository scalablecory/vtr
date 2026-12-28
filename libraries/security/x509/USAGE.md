# x509: read a certificate, check a server's, make one for a device

A website answers "certificate expired" on a Sunday morning. A program calls a server and
has to know that nobody else has answered. A heating in the cellar wants to speak HTTPS,
and no authority gives a certificate to `heating.local`. All three are about the same few
hundred bytes.

**To protect something that matters, take [OpenSSL](https://docs.openssl.org/) today.**
Its command line shows a certificate and its dates (`openssl x509 -in site.pem -noout
-dates -ext subjectAltName`) and checks a chain (`openssl verify`). Its library checks
chains for most of the servers in the world, if you ask it for each thing: the server's
name, the certificates that your system trusts, a list of withdrawn ones. On a small board
there is [Mbed TLS](https://github.com/Mbed-TLS/mbedtls).

**No outsider has examined this library.** It is experimental, and this is what stands
behind it:

- **Who wrote it and who read it.** Claude, an AI model, wrote it from the standards. On
  2026-12-11 another session of the same model [reviewed
  it](../../../plan/reviews/2026-12-11-p10-crypto-x509.md). It showed two errors: the name
  of a firm that an authority must not certify got through when it was written in
  capitals, and a malformed list of permitted uses was accepted. It also found work
  without a bound, and a name that could disappear while it was in use. All are fixed. The
  repairs, much of the checking since then, and all of the parts that read PEM files and
  write certificates have had no reviewer.
- **What it decides.** It is run against 535 cases of
  [x509-limbo](https://x509-limbo.com/), a collection of good and bad chains that other
  libraries are compared with. 475 come out as the collection says. Most of the other 60
  are about things that this library does not do, the withdrawn certificates among them:
  it would take those. In 21 it decides otherwise on purpose and takes a certificate that
  the collection refuses, `*.co.uk` for one; [the
  list](tests/README.md#x509_limbo_test) says which.
- **What it leaves out.** Among other things it does not ask whether a certificate was
  withdrawn. [The others](README.md#not-supported).

What it is for: programs with no OpenSSL below them, such as this repository's TLS on a
machine that boots without an operating system. Only reading PEM files allocates. It does
no cryptography itself: [`x509-crypto`](../x509-crypto/USAGE.md) checks the signatures.

## A first program

For which names are the certificates in this file, and are they still good on the day that
matters?

<!-- example: examples/x509_first.cpp -->
```cpp
// For which names are the certificates in this file, and are they still good on the day that
// matters? The file is as it lies on the disk: PEM, one certificate or a whole chain.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/x509/pem.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) {
  sys_seconds when = floor<seconds>(system_clock::now());
  std::istringstream day(argc == 3 ? argv[2] : "");
  if (argc == 3)
    day >> parse("%F", when);
  if (argc < 2 || argc > 3 || !day || day.peek() != EOF) {
    std::println(stderr, "usage: {} CERTIFICATE.pem [YEAR-MONTH-DAY]", argv[0]);
    return 2;
  }
  std::ostringstream text;
  if (!(text << std::ifstream(argv[1], std::ios::binary).rdbuf())) {
    std::println(stderr, "cannot read {}, or it is empty", argv[1]);
    return 2;
  }
  const auto found = x509::read_pem(text.str()); // has its own copy
  if (!found) {                                  // no certificate in it, or a damaged one
    std::println(stderr, "{}:{}: {}", argv[1], found.error().line, x509::describe(found.error()));
    return 2;
  }

  bool all_good = true;
  for (const x509::certificate& cert : found->certificates()) {
    for (const std::string_view name : cert.dns_names())
      std::println("for {}", name);
    const sys_seconds from{seconds(cert.not_before)}, until{seconds(cert.not_after)};
    const bool good = from <= when && when <= until;
    std::println("from {:%F} until {:%F %T} UTC: {}", from, until,
                 good ? "still good" : "NOT GOOD");
    all_good = all_good && good;
  }
  return vtr::end_of_output(all_good ? 0 : 1, 2);
}
```

<!-- output: examples/x509_first.out -->
```text
$ x509_first site.pem 2026-12-24
for example.com
for www.example.com
for *.wild.example.com
from 2025-06-01 until 2029-06-01 00:00:00 UTC: still good
from 2025-01-01 until 2030-01-01 00:00:00 UTC: still good
$ x509_first site.pem 2029-06-02
for example.com
for www.example.com
for *.wild.example.com
from 2025-06-01 until 2029-06-01 00:00:00 UTC: NOT GOOD
from 2025-01-01 until 2030-01-01 00:00:00 UTC: still good
$ x509_first site.key
site.key:1: this is a private key, and a certificate was wanted: keep the key to yourself
```

Run it from a timer with the date in three weeks, and let the timer tell you when the exit
code is not 0: then Sunday stays quiet. It looks at a file. The server may still send the
old one.

The file is PEM, as you were given it: one certificate or a whole chain, with the line
ends of any system and with text in between. Private keys in it are passed over. If one
certificate in it is damaged, you get none, and the line. Files that end in `.der` hold
the other form: `x509::parse(std::as_bytes(std::span(text)))` reads one, and looks into
your bytes, so keep them.

A date means midnight at its beginning, UTC. Only DNS names are printed; there may be IP
addresses, too.

It says what the certificate claims, and not whether that is true: anybody can write one
for `example.com`. Whether somebody whom you trust has signed it is the next question.

Link `vtr::x509`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Is this the server I asked for?

A server sends its own certificate and those of the authorities between it and one that
you know. `verify_chain_for` looks for the way there, and checks each step of it:

<!-- example: examples/x509_server.cpp#cases -->
```cpp
int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const std::span trusted(&*root, 1);
  const x509::bytes sent[] = {x509::example::leaf(), x509::example::intermediate()};
  const sys_days now = 2026y / December / 24; // a program asks its clock

  const auto check = [](std::string_view what, std::string_view host,
                        std::span<const x509::bytes> chain,
                        std::span<const x509::certificate> anchors, sys_seconds time) {
    const auto answer = vtr::x509_crypto::verify_chain_for(host, chain, anchors, time);
    if (answer)
      std::println("{}: good", what);
    else // counted as the server sent them; one more than it sent is yours
      std::println("{}: certificate {}: {}", what, answer.error().at + 1,
                   x509::to_string(answer.error().why));
  };
  check("www.example.com", "www.example.com", sent, trusted, now);
  check("example.org", "example.org", sent, trusted, now);
  check("ten years later", "www.example.com", sent, trusted, now + years(10));
  check("the second one not sent", "www.example.com", std::span(sent).first(1), trusted, now);
  check("nobody trusted", "www.example.com", sent, {}, now);

  std::vector<std::byte> forged(sent[0].begin(), sent[0].end());
  forged[15] ^= std::byte{1}; // one bit of its serial number
  const x509::bytes with_forged[] = {forged, sent[1]};
  check("one bit changed", "www.example.com", with_forged, trusted, now);
}
```

<!-- output: examples/x509_server.out -->
```text
www.example.com: good
example.org: certificate 1: host_mismatch
ten years later: certificate 1: expired
the second one not sent: certificate 1: unknown_issuer
nobody trusted: certificate 2: unknown_issuer
one bit changed: certificate 1: bad_signature
```

`sys_days` and the dates are `std::chrono`'s. The header is `<vtr/x509-crypto/chain.hpp>`;
link `vtr::x509-crypto`, too. `chain.hpp` holds three certificates that were made for this
example; [`x509-crypto`'s guide](../x509-crypto/USAGE.md) does the same with a server's
file and your system's list. What the answer is worth depends on what you put in:

- **Good is not proven.** Anybody can send a copy of a server's certificate. The server
  must also show that it has the key, by signing something new. TLS does that; if you
  check a chain without TLS, it is your task.
- **The name that was asked for,** from the user or your settings. Never one that the
  server sent.
- **The clock.** At a wrong time an expired certificate is good. A device that does not
  know the time must not guess it. [`ntp`](../../net/ntp/README.md) can ask, but nobody
  signs the answer, so whoever is in between can choose it. Keep the latest time that you
  have seen, and refuse an earlier one.
- **The trusted ones.** They come from you: one for your own servers, which `read_pem`
  reads from its file, or the list of your system: `x509::system_anchors()`, for
  [Linux](../../../hal/linux/x509-linux/USAGE.md) and
  [Windows](../../../hal/windows/x509-windows/USAGE.md). Each can vouch for every name in
  the world, unless its certificate says otherwise. So take them from their owner and
  never from the connection that you are checking.
- **Withdrawn certificates.** `verify_chain_for` does not know about them. OpenSSL can
  look into a list of them that you fetch and give to it; it does not by itself.
- **The answer.** Look at it before anything is sent. The compiler warns if you take no
  answer at all. It does not notice one that you take and never read.

A wildcard, `*.wild.example.com`, stands for one word, and never for all of `*.com`. But
the library does not know that `co.uk` is as wide as `com`, and takes `*.co.uk`.

## A certificate of its own for a device

No authority signs for `heating.local`. So the heating signs its own certificate, and the
laptop asks its user once: is this the number on the display? From then on it knows the
heating again.

The certificate is made when the device starts for the first time:

<!-- example: examples/x509_device.cpp#keep -->
```cpp
struct identity {
  own_certificate::key key; // TLS signs with it; nobody else may have it
  std::vector<std::byte> certificate;
};

// Made once, and read back in every run after that. Both are in one file, the 32 bytes of the key
// in front: so there is never a key without its certificate, nor one that belongs to another.
identity who_am_i(const std::string& file, system_source& chance) {
  constexpr std::size_t key_size = 32;
  const auto both = secrets::read_or_make(file, [&] {
    const auto key = own_certificate::key::generate(chance);
    const own_certificate mine("heating.local", key, chance);
    secrets::bytes all(key_size + mine.der().size());
    std::ranges::copy(mine.der(), std::ranges::copy(key.view(), all.begin()).out);
    return all;
  });
  const auto key = both.view().first(std::min(key_size, both.size()));
  const auto certificate = both.view().subspan(key.size());
  return {own_certificate::key::from_bytes(key), {certificate.begin(), certificate.end()}};
}
```

`read_or_make` is from [`secrets`](../secrets/USAGE.md). Nobody else can read the file,
from its first moment, and after a power cut it is whole or not there. Then the device
shows its number, and the laptop compares:

<!-- example: examples/x509_device.cpp#use -->
```cpp
int main() {
  std::string file = "heating.key";
  try {
    file = secrets::path_for("heating", "heating.key"); // the same place from every folder
    system_source chance;
    const identity me = who_am_i(file, chance);
    // What the device shows on its display, and a browser among the certificate's details.
    std::println("SHA-256 {}", fingerprint(me.certificate).view());

    // The laptop kept this at the first visit, after somebody had compared it.
    const fingerprint known(me.certificate);
    const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
      const bool same = fingerprint(shown) == known;
      std::println("{}: {}", who, same ? "the known certificate" : "STRANGER");
    };
    say("the device", me.certificate);
    const own_certificate other("heating.local", own_certificate::key::generate(chance), chance);
    say("another of that name", other.der());
  } catch (const std::exception& e) { // others can read it, a key that is none, no random bytes
    std::println(stderr, "{}: {}", file, e.what());
    return 1;
  }
}
```

<!-- output: examples/x509_device.out -->
```text
$ x509_device
SHA-256 ...
the device: the known certificate
another of that name: STRANGER
# the next day
$ x509_device
SHA-256 ...
the device: the known certificate
another of that name: STRANGER
# the same number
# heating.key is empty
$ x509_device
~/.local/share/heating/heating.key: the file with the secret is empty: take the copy, or remove the file if nothing was ever made with it
```

The headers are `<vtr/x509-crypto/own_certificate.hpp>`, `<vtr/random/system.hpp>` and
`<vtr/secrets/system.hpp>`; link `vtr::x509-crypto`, `vtr::random-system` and
`vtr::secrets-system`. The dots stand for 32 numbers that are new for each device.

- **Compare the number once, by another way.** On the display, on a sticker, over the
  phone: all 32, not only the first. Somebody in between who comes first is believed for
  good otherwise.
- **Compare it inside TLS each time after that.** Alone it proves nothing: the certificate
  is public, and a copy of it has the same number. TLS makes the device show that it has
  the key as well. Do not make such a certificate a trusted one for `verify_chain_for`: it
  is no authority, and the answer is `not_a_ca`.
- **Keep the key and the certificate, both,** as the file above does. A new certificate
  for the old key has another number, and the device would be a stranger. [Where to put
  32 bytes that nobody may see](../crypto/USAGE.md#keep-the-key).
- **Without good random bytes there is no certificate:** the call throws, and a source
  that repeats itself does not compile.
- **It never expires,** which suits a device without a clock. It begins on 2026-01-01. If
  the key is stolen, nothing withdraws it: the user has to forget the old number.
- **An address is no name.** For `192.168.1.5` there is `x509::issue`, the part below this
  call: leave the DNS name empty, and put the four bytes into `ip_addresses`.

Browsers show a warning for such a page, and are right: they cannot see the display. The
number is among the certificate's details, a click or two behind the warning.

## When it goes wrong

`x509::describe` has a sentence for a file that holds no certificate, with the line, and
for damage. `x509::to_string` gives the words below. A connection that ends with one of
them must end; "continue anyway" is safe only for somebody who has just compared the
number on the display. The words that are missing here are explained in
`<vtr/x509/error.hpp>`.

| What you see | Why | What to do |
|---|---|---|
| `unexpected_tag`, `bad_tag` from `parse` | this is no DER; most often it is PEM | `read_pem` |
| `unknown_issuer` | nobody on your list signed this, or the server did not send the one between, or somebody in between has an authority of their own | tell the server's owner to send the whole chain; put an authority on your list only if you got it from its owner by another way |
| `distrusted` | your system refuses this certificate, whoever signed it | do not go on; the server's owner needs another certificate |
| `host_mismatch` | the certificate is for other names; `x509_first` prints the DNS names | ask for one of those names, or get a new certificate |
| `bad_reference_identity` | what you asked for is no name and no address, such as `example.com:443` or `[::1]` | cut off the port and the brackets |
| `expired`, `not_yet_valid` | the time of the certificate with this number is over or has not come; or your clock is wrong | look at the clock first; nothing is said yet about the name and the issuer |
| `bad_signature` | somebody else signed it, or one bit differs, or you left that algorithm out | do not go on |
| `not_a_ca` | a certificate that may not sign others stands above another, or is your trusted one | see [the device](#a-certificate-of-its-own-for-a-device) |
| `too_many_certificates` | the server sent more than eight | `x509::verify_chain<16>` takes more |
| `search_budget` | a chain made to keep you busy | nothing: the limits are there for that |
| `own_certificate` throws `vtr::invalid_argument` | a name that is no host name or has more than 64 characters | check a name that a user typed before you call it |

## Testing your program

The failures matter more than the success: a program that calls no check at all passes a
test with a good certificate. So give yours a wrong name, a wrong time, a missing
certificate and one changed bit, as [above](#is-this-the-server-i-asked-for). The time is
a parameter, so no test has to wait and none fails in five years.

`openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 30 -subj
/CN=test -addext subjectAltName=DNS:test.example -keyout key.pem -out test.pem` makes a
certificate to try: send it, and trust it. It is an authority that can sign for every
name, so never leave it on the list of a real program. Whole chains of all kinds, good and
bad, are in [x509-limbo](https://x509-limbo.com/).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Each of the three tasks is one call on a file as it lies on the disk. What is missing is
somebody outside who has looked, and the certificates that were withdrawn.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- "A revoked certificate validates until it expires" breaks 4: and so does a stolen key.
- Held by the release check: `tests/certificate_test.cpp`, `tests/der_test.cpp`,
  `tests/hostname_test.cpp`, `tests/limbo_test.cpp`, `tests/path_test.cpp`.
