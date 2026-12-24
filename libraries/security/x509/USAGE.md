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
  repairs, much of the checking since then, and all of the part that writes certificates
  have had no reviewer.
- **What it decides.** It is run against 535 cases of
  [x509-limbo](https://x509-limbo.com/), a collection of good and bad chains that other
  libraries are compared with. 475 come out as the collection says. Most of the other 60
  are about things that this library does not do, the withdrawn certificates among them:
  it would take those. In 21 it decides otherwise on purpose and takes a certificate that
  the collection refuses, `*.co.uk` for one; [the
  list](tests/README.md#x509_limbo_test) says which.
- **What it leaves out.** Among other things it does not ask whether a certificate was
  withdrawn, and does not read PEM files. [The others](README.md#not-supported).

What it is for: programs with no OpenSSL below them, such as this repository's TLS on a
machine that boots without an operating system. It allocates nothing, and it does no
cryptography itself: [`x509-crypto`](../x509-crypto/USAGE.md) checks the signatures.

## A first program

For which names is this certificate, and is it still good on the day that matters?

<!-- example: examples/x509_first.cpp -->
```cpp
// For which names is this certificate, and is it still good on the day that matters?
#include <chrono>
#include <fstream>
#include <iterator>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <vtr/x509/certificate.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) {
  sys_seconds when = floor<seconds>(system_clock::now());
  if (argc < 2 || (argc > 2 && !(std::istringstream(argv[2]) >> parse("%F", when)))) {
    std::println(stderr, "usage: {} CERTIFICATE.der [YEAR-MONTH-DAY]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }
  const std::string der(std::istreambuf_iterator<char>(file), {});
  const auto cert = x509::parse(std::as_bytes(std::span(der))); // looks into `der`: keep it
  if (!cert) {
    std::println(stderr, "{}: {}", argv[1], x509::to_string(cert.error()));
    return 2;
  }

  x509::for_each_name(cert->san, [](const x509::general_name& name) {
    if (name.type == x509::name_type::dns_name)
      std::println("for {}", std::string_view(reinterpret_cast<const char*>(name.value.data()),
                                              name.value.size()));
    return true; // the next one, too
  });
  const sys_seconds from{seconds(cert->not_before)}, until{seconds(cert->not_after)};
  std::println("good from {:%F} until {:%F %T} UTC", from, until);
  const bool good = from <= when && when <= until;
  std::println("on {:%F %T}: {}", when, good ? "still good" : "NOT GOOD");
  return good ? 0 : 1;
}
```

<!-- output: examples/x509_first.out -->
```text
$ x509_first leaf.der 2026-12-24
for example.com
for www.example.com
for *.wild.example.com
good from 2025-06-01 until 2029-06-01 00:00:00 UTC
on 2026-12-24 00:00:00: still good
$ x509_first leaf.der 2030-01-01
for example.com
for www.example.com
for *.wild.example.com
good from 2025-06-01 until 2029-06-01 00:00:00 UTC
on 2030-01-01 00:00:00: NOT GOOD
$ x509_first leaf.pem
leaf.pem: unexpected_tag
```

Run it from a timer with the date in three weeks, and let the timer tell you when the exit
code is not 0: then Sunday stays quiet. It looks at a file. The server may still send the
old one, and a certificate above it can expire as well.

It reads the binary form, DER. A file that begins with `-----BEGIN CERTIFICATE-----` is
PEM: `openssl x509 -in site.pem -outform DER -out site.der` turns it into the other. A
date means midnight at its beginning, UTC. Only DNS names are printed; there may be IP
addresses, too.

It says what the certificate claims, and not whether that is true: anybody can write one
for `example.com`. Whether somebody whom you trust has signed it is the next question.

Link `vtr::x509`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Is this the server I asked for?

A server sends its own certificate and those of the authorities between it and one that
you know. `verify_chain` looks for the way there, and checks each step of it:

<!-- example: examples/x509_server.cpp#check -->
```cpp
// `sent` as the server sent them, its own first; `now` in seconds since 1970, UTC.
[[nodiscard]] x509::result<void> check(std::string_view host, std::span<const x509::bytes> sent,
                                       std::span<const x509::certificate> trusted,
                                       x509::der::seconds now) {
  const auto wanted = x509::reference_identity::from_host(host);
  if (!wanted)
    return std::unexpected(wanted.error());
  vtr::x509_crypto::verifier signatures;
  const auto path = x509::verify_chain(sent, trusted, now, *wanted, signatures);
  if (!path)
    return std::unexpected(path.error());
  return {};
}
```

<!-- example: examples/x509_server.cpp#cases -->
```cpp
void say(std::string_view what, x509::result<void> answer) {
  std::println("{}: {}", what, answer ? "trusted" : x509::to_string(answer.error()));
}

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const std::span trusted(&*root, 1);
  const x509::bytes sent[] = {x509::example::leaf(), x509::example::intermediate()};
  const auto now = x509::example::now; // a program asks its clock
  const auto later = now + 3650 * std::int64_t{86400};

  say("www.example.com", check("www.example.com", sent, trusted, now));
  say("example.org", check("example.org", sent, trusted, now));
  say("ten years later", check("www.example.com", sent, trusted, later));
  say("the middle one not sent", check("www.example.com", std::span(sent).first(1), trusted, now));
  say("nobody trusted", check("www.example.com", sent, {}, now));

  std::vector<std::byte> forged(sent[0].begin(), sent[0].end());
  forged[15] ^= std::byte{1}; // one bit of its serial number
  const x509::bytes with_forged[] = {forged, sent[1]};
  say("one bit changed", check("www.example.com", with_forged, trusted, now));
}
```

<!-- output: examples/x509_server.out -->
```text
www.example.com: trusted
example.org: host_mismatch
ten years later: expired
the middle one not sent: unknown_issuer
nobody trusted: unknown_issuer
one bit changed: bad_signature
```

The headers are `<vtr/x509/path.hpp>` and `<vtr/x509-crypto/verifier.hpp>`; link
`vtr::x509-crypto`, too. `chain.hpp` holds three certificates that were made for this
example. What the answer is worth depends on what you put in:

- **Trusted is not proven.** Anybody can send a copy of a server's certificate. The server
  must also show that it has the key, by signing something new. TLS does that; if you
  check a chain without TLS, it is your task.
- **The name that was asked for,** from the user or your settings. Never one that the
  server sent. `reference_identity::none()` checks no name at all: then every certificate
  of every website will do.
- **The clock.** At a wrong time an expired certificate is good. A device that does not
  know the time must not guess it. [`ntp`](../../net/ntp/README.md) can ask, but nobody
  signs the answer, so whoever is in between can choose it. Keep the latest time that you
  have seen, and refuse an earlier one.
- **The trusted ones.** They come from you: one for your own servers, or the list of your
  system, each converted to DER. `parse_trust_anchor` reads one. It looks into your bytes,
  so keep them for as long as the certificate. Each can vouch for every name in the world,
  unless its certificate says otherwise. So take them from their owner and never from the
  connection that you are checking.
- **Withdrawn certificates.** `verify_chain` does not know about them. OpenSSL can look
  into a list of them that you fetch and give to it; it does not by itself.
- **The answer.** Look at it before anything is sent. The compiler warns if you call
  `check` and take no answer at all. It does not notice one that you take and never read.

A wildcard, `*.wild.example.com`, stands for one word, and never for all of `*.com`. But
the library does not know that `co.uk` is as wide as `com`, and takes `*.co.uk`.

## A certificate of its own for a device

No authority signs for `heating.local`. So the heating signs its own certificate, and the
laptop asks its user once: is this the number on the display? From then on it knows the
heating again.

<!-- example: examples/own_certificate.hpp#make -->
```cpp
namespace crypto = vtr::crypto;
namespace x509 = vtr::x509;
using signer = crypto::ecdsa_p256_sha256::signer; // holds the private key

// The certificate for `key`, for the one DNS name. Empty: no random bytes. Throws
// `vtr::invalid_argument` for what is no host name, and for one of more than 64 characters.
std::vector<std::byte> own_certificate(const signer& key, crypto::hmac_drbg& chance,
                                       std::string_view name) {
  std::array<std::byte, 16> serial;
  if (!chance.generate(serial))
    return {};
  std::array<std::byte, x509::p256_spki_size> public_key;
  x509::p256_spki(key.public_key(), public_key);
  const auto id = crypto::sha256::hash(key.public_key());

  std::vector<std::byte> out(x509::leaf_bound(name.size(), 0, name.size()));
  bool is_signed = true;
  const auto written = x509::issue(
      {.serial = serial,
       .common_name = name,
       .dns_name = name,
       .ip_addresses = {},
       .subject_key_id = std::span(id).first<20>()},
      public_key,
      [&](std::span<const std::byte> text) {
        const auto signature = key.sign(chance, text);
        is_signed = signature.has_value();
        return signature.value_or(signer::signature{});
      },
      out);
  out.resize(is_signed ? written.size() : 0);
  return out;
}
```

<!-- example: examples/x509_device.cpp#use -->
```cpp
// What the device shows on its display, and a browser among the certificate's details.
std::string fingerprint(std::span<const std::byte> certificate) {
  std::string text;
  for (const std::byte b : crypto::sha256::hash(certificate))
    text += std::format("{}{:02X}", text.empty() ? "" : ":", std::to_integer<int>(b));
  return text;
}

int main() {
  system_entropy source;
  auto chance = crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(source)});
  crypto::secret<32> stored; // the private key: keep it, and the certificate with it
  if (!chance || !source.fill(stored.view()))
    return 1;
  const auto key = signer::from_private(stored.view());
  if (!key) // one time in four billion: draw again
    return 1;
  const auto mine = own_certificate(*key, *chance, "heating.local");
  if (mine.empty())
    return 1;
  std::println("SHA-256 {}", fingerprint(mine));

  // The laptop kept this at the first visit, after somebody had compared it.
  const std::string known = fingerprint(mine);
  const auto other = signer::generate(*chance);
  if (!other)
    return 1;
  const auto false_one = own_certificate(*other, *chance, "heating.local");
  const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
    std::println("{}: {}", who, fingerprint(shown) == known ? "the known certificate" : "STRANGER");
  };
  say("the device", mine);
  say("another of that name", false_one);
}
```

<!-- output: examples/x509_device.out -->
```text
SHA-256 ...
the device: the known certificate
another of that name: STRANGER
```

The headers are `<vtr/x509/issue.hpp>`, `<vtr/random/entropy.hpp>` and four of `crypto`:
`ecdsa.hpp`, `hmac_drbg.hpp`, `secret.hpp` and `sha2.hpp`. Link `vtr::crypto` and
`vtr::random-linux` or `vtr::random-windows`, too; [`crypto`'s
guide](../crypto/USAGE.md#lock-a-file-before-it-leaves) shows `system_entropy.hpp`. The
dots stand for 32 numbers that are new in each run.

- **Compare the number once, by another way.** On the display, on a sticker, over the
  phone: all 32, not only the first. Somebody in between who comes first is believed for
  good otherwise.
- **Compare it inside TLS each time after that.** Alone it proves nothing: the certificate
  is public, and a copy of it has the same number. TLS makes the device show that it has
  the key as well. Do not make such a certificate a trusted one for `verify_chain`: it is
  no authority, and the answer is `not_a_ca`.
- **Keep the key and the certificate, both.** This program forgets them when it ends, and
  the device would be a stranger after each start. A new certificate for the old key has
  another number, too. [Where to put 32 bytes that nobody may
  see](../crypto/USAGE.md#keep-the-key).
- **It never expires,** which suits a device without a clock. It begins on 2026-01-01. If
  the key is stolen, nothing withdraws it: the user has to forget the old number.
- **An address is no name.** For `192.168.1.5` leave the DNS name empty, and put the four
  bytes into `ip_addresses`; `leaf_bound` takes their number.

Browsers show a warning for such a page, and are right: they cannot see the display. The
number is among the certificate's details, a click or two behind the warning.

## When it goes wrong

`x509::to_string` gives the words on the left, all but the last. A connection that ends
with one of them must end; "continue anyway" is safe only for somebody who has just
compared the number on the display. The words that are missing here are explained in
`<vtr/x509/error.hpp>`.

| What you see | Why | What to do |
|---|---|---|
| `unexpected_tag`, `bad_tag` | this is no DER; most often it is PEM | convert it, see above |
| `truncated` | the file is empty or cut off | fetch it again |
| `unknown_issuer` | none of your trusted ones signed this, or the server did not send the one between, or somebody in between has an authority of their own | tell the server's owner to send the whole chain; put an authority on your list only if you got it from its owner by another way |
| `host_mismatch` | the certificate is for other names; `x509_first` prints the DNS names | ask for one of those names, or get a new certificate |
| `bad_reference_identity` | what you asked for is no name and no address, such as `example.com:443` or `[::1]` | cut off the port and the brackets |
| `expired`, `not_yet_valid` | the time of one certificate in the chain, your trusted one included, is over or has not come; or your clock is wrong | look at the clock first; nothing is said yet about the name and the issuer |
| `bad_signature` | somebody else signed it, or one bit differs, or your verifier was built without that algorithm | do not go on |
| `not_a_ca` | a certificate that may not sign others stands above another, or is your trusted one | see [the device](#a-certificate-of-its-own-for-a-device) |
| `too_many_certificates` | the server sent more than eight | `verify_chain<16>` takes more |
| `search_budget` | a chain made to keep you busy | nothing: the limits are there for that |
| `issue` throws `vtr::invalid_argument` | a name that is no host name or has more than 64 characters, or a serial of zeros | check a name that a user typed before you call it |

## Testing your program

The failures matter more than the success: a program that calls no check at all passes a
test with a good certificate. So give `check` a wrong name, a wrong time, a missing
certificate and one changed bit, as [above](#is-this-the-server-i-asked-for). The bit
matters most: only it notices a program whose verifier believes every signature. The time
is a parameter, so no test has to wait and none fails in five years.

`openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 30 -subj
/CN=test -addext subjectAltName=DNS:test.example -keyout key.pem -outform DER -out
test.der` makes a certificate to try: send it, and trust it. It is an authority that can
sign for every name, so never leave it on the list of a real program. Whole chains of all
kinds, good and bad, are in [x509-limbo](https://x509-limbo.com/).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Reading and checking take few lines. Around them you still do by hand what every program
needs.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- "reading PEM files (only DER)" breaks 4: nearly every certificate on a disk is one, the
  list of your system included. Wanted: `x509::read_pem(text)`, and
  `x509::system_anchors()` where there is a system.
- "A revoked certificate validates until it expires" breaks 4: and so does a stolen key.
- `std::println("for {}", std::string_view(reinterpret_cast<const char*>(name.value.data()),`
  breaks 1: wanted `for (std::string_view name : cert->dns_names())`.
- `std::println("{}: {}", what, answer ? "trusted" : x509::to_string(answer.error()));`
  breaks 2: `expired` does not say which certificate, nor when. Wanted: an error that
  names it.
- `std::vector<std::byte> own_certificate(const signer& key, crypto::hmac_drbg& chance,`
  breaks 1: every device needs these thirty lines. Wanted: one call that makes the key and
  the certificate.
- `bool is_signed = true;` breaks 5: a signer that fails cannot say so through `issue`,
  and the caller has to remember it beside the call.
- Held by the release check: `tests/certificate_test.cpp`, `tests/der_test.cpp`,
  `tests/hostname_test.cpp`, `tests/limbo_test.cpp`, `tests/path_test.cpp`.
