# crypto: hashes, locked boxes and signatures, also without an operating system

A backup goes to somebody else's disk. A server is told by the internet that you pushed a
commit. A door lock is offered a new program. Each time somebody could be lying, and a few
lines can settle it, if the arithmetic under them is right.

**To protect something that matters, take [libsodium](https://doc.libsodium.org/) today.**
It does what this page does with fewer ways to go wrong, it hashes passwords, which this
library cannot, and [an outside expert has examined
it](https://www.privateinternetaccess.com/blog/libsodium-audit-results/). For a small
board there is [Monocypher](https://monocypher.org/), examined by a [security
firm](https://monocypher.org/quality-assurance/audit), too. For TLS and for certificates
take OpenSSL.

**No outsider has examined this library.** It is experimental, and this is all that stands
behind it:

- Claude, an AI model, wrote it from the published standards. Another session of the same
  model, which had not written it, [reviewed
  it](../../../plan/reviews/2026-12-11-p10-crypto-x509.md) and found 14 points, four of
  them errors. All are dealt with. The faster code for AES, SHA-2 and P-256 signatures is
  newer than that review. No person with a name in cryptography has read any of it.
- It gives the published answers: those of NIST, of the RFCs, and of
  [Wycheproof](https://github.com/C2SP/wycheproof), a collection of inputs that broke
  other libraries.
- How long it takes must not tell your key. Whether a secret decides a branch or a place
  in memory is [checked with valgrind](tests/README.md) on x86-64, for each algorithm that
  handles a secret, as GCC 14 and Clang 20 build it at several levels of optimization. On
  Arm and RISC-V it is not checked. On a Cortex-M3 the time of an agreement or a signature
  does tell something of the key, because the processor multiplies small numbers faster.
- It has no FIPS validation.

What it is for: programs that have no libsodium below them, such as this repository's TLS
on a machine that boots without an operating system, and people who want to read how it is
done. It allocates nothing, throws nothing, and links only the algorithms that you name.

## A first program

A download has arrived, and the publisher's page shows its SHA-256. Is it the same file?

<!-- example: examples/crypto_first.cpp -->
```cpp
// Did the download arrive as it was sent? Prints a file's SHA-256, and compares it with the
// one that the publisher gives.
#include <fstream>
#include <iostream>
#include <print>
#include <string>
#include <vector>
#include <vtr/crypto/sha2.hpp>

int main(int argc, char** argv) {
  if (argc < 2) {
    std::println(stderr, "usage: {} FILE [SHA-256]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  vtr::crypto::sha256 hash;
  std::vector<char> piece(65536);
  while (file.read(piece.data(), std::ssize(piece)) || file.gcount() > 0)
    hash.update(std::as_bytes(std::span(piece).first(static_cast<std::size_t>(file.gcount()))));
  if (!file.eof()) { // a file that is not there, or a disk that fails
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }

  std::string digits;
  for (const std::byte b : hash.finish())
    digits += std::format("{:02x}", std::to_integer<int>(b));
  std::println("{}", digits);
  if (argc > 2)
    std::println("{}", digits == argv[2] ? "as published" : "NOT AS PUBLISHED: do not use it");
  return argc > 2 && digits != argv[2] ? 1 : 0;
}
```

<!-- output: examples/crypto_first.out -->
```text
$ crypto_first letter.txt
38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
$ crypto_first letter.txt 38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
as published
$ crypto_first letter.txt 38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
0d9bd73b231d84dd0a76c7115ed3a0641a4ddff697fc87a34ec0f6e3d5480cd7
NOT AS PUBLISHED: do not use it
$ crypto_first lettre.txt
cannot read lettre.txt
```

The file is read in pieces, so it may be larger than the memory. It prints what
`sha256sum` prints. That one is about seven times as fast on a processor with SHA
instructions, which this library does not use: 4 s against 0.6 s for a gigabyte, here on a
busy Ryzen 9 5950X.

The published number protects you only if it reached you another way than the file.
Whoever can replace the file on a web page can replace the number beside it. For that
there are [signatures](#take-an-update-only-from-its-maker).

Link `vtr::crypto`. `sha384` and `sha512` are used in the same way.
[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Is this call from GitHub?

GitHub calls a URL of yours when somebody pushes, and anybody can call it. So GitHub signs
each call with a secret that you typed in on its page. The header is
`X-Hub-Signature-256`:

<!-- example: examples/crypto_webhook.cpp#signed -->
```cpp
std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// Whether `signature`, the header X-Hub-Signature-256, was made from exactly this body by
// somebody who knows the secret. With no secret nothing is.
bool signed_with(std::string_view secret, std::string_view body, std::string_view signature) {
  if (secret.empty())
    return false;
  std::string expected = "sha256=";
  for (const std::byte b : crypto::hmac<crypto::sha256>::mac(bytes(secret), bytes(body)))
    expected += std::format("{:02x}", std::to_integer<int>(b));
  return crypto::equal(bytes(expected), bytes(signature)); // not ==, see below
}
```

`crypto` is `vtr::crypto`; the headers are `<vtr/crypto/hmac.hpp>` and
`<vtr/crypto/sha2.hpp>`. Four things decide whether this protects you:

- **`crypto::equal`, not `==`.** `==` stops at the first byte that differs, and the time
  it takes tells a patient caller how far he got. `equal` looks at all of them.
- **The body as it arrived,** before a JSON parser has touched it: one space more is
  another body.
- **No secret, no entry.** An HMAC with an empty secret works, and everybody can make it.
  A setting that somebody forgot must not open the door.
- **An old call can come again.** The signature does not say when it was made. If a second
  time does harm, remember what you have done already.

Never sign with `sha256` over the secret and the body instead: whoever has one such result
can make the one of a longer body.

## Lock a file before it leaves

A box that only your key opens, for a disk that is not yours. First the bytes that nobody
can guess. They come from the system, never from `std::mt19937`, the clock or a constant:

<!-- example: examples/system_entropy.hpp -->
```cpp
// The system's own source of bytes that nobody can guess, for keys and nonces.
#pragma once

#ifdef _WIN32
#include <vtr/random/bcrypt.hpp> // vtr::random-windows
using system_entropy = vtr::random::bcrypt_source;
#else
#include <vtr/random/getrandom.hpp> // vtr::random-linux
using system_entropy = vtr::random::getrandom_source;
#endif
```

Link `vtr::random-linux` or `vtr::random-windows`, too. `fill` returns `false` if there
are none, and then there must be no key.

<!-- example: examples/crypto_backup.cpp#box -->
```cpp
using cipher = crypto::chacha20_poly1305;
using key = crypto::secret<cipher::key_size>; // is erased when it goes
using byte_view = std::span<const std::byte>;

byte_view bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// The nonce, then the locked content and the tag: 28 bytes more than the content. `name` is
// not in it, but `open` works only with the same one. Empty: the system gave no random bytes.
std::vector<std::byte> lock(const key& k, std::string_view name, byte_view content) {
  std::vector<std::byte> box(cipher::nonce_size + content.size() + cipher::tag_size);
  const auto nonce = std::span(box).first<cipher::nonce_size>();
  system_entropy chance;
  if (!chance.fill(nonce) || // a new one for each box: never the same twice with one key
      !cipher(k.view()).seal(nonce, bytes(name), content,
                             std::span(box).subspan(cipher::nonce_size)))
    return {};
  return box;
}

// The content. Empty: another key, another name, or not a byte of it can be believed.
std::optional<std::vector<std::byte>> open(const key& k, std::string_view name, byte_view box) {
  if (box.size() < cipher::nonce_size + cipher::tag_size)
    return std::nullopt;
  std::vector<std::byte> content(box.size() - cipher::nonce_size - cipher::tag_size);
  if (!cipher(k.view()).open(box.first<cipher::nonce_size>(), bytes(name),
                             box.subspan(cipher::nonce_size), content))
    return std::nullopt;
  return content;
}
```

<!-- example: examples/crypto_backup.cpp#use -->
```cpp
int main() {
  key mine;
  system_entropy chance;
  if (!chance.fill(mine.view())) // once in the life of the key; then keep it somewhere safe
    return 1;

  constexpr std::string_view letter = "We meet at 8.";
  auto box = lock(mine, "letter.txt", bytes(letter));
  if (box.empty())
    return 1;
  std::println("{} bytes became {}", letter.size(), box.size());

  const auto say = [&](std::string_view what, const key& k, std::string_view name) {
    const auto content = open(k, name, box);
    std::println(
        "{}: {}", what,
        !content ? "refused"
                 : std::string(reinterpret_cast<const char*>(content->data()), content->size()));
  };
  say("my key", mine, "letter.txt");
  say("as another file", mine, "will.txt");
  key other;
  if (!chance.fill(other.view()))
    return 1;
  say("another key", other, "letter.txt");
  box[20] ^= std::byte{1};
  say("one bit changed", mine, "letter.txt");
}
```

<!-- output: examples/crypto_backup.out -->
```text
13 bytes became 41
my key: We meet at 8.
as another file: refused
another key: refused
one bit changed: refused
```

The headers are `<vtr/crypto/chacha20_poly1305.hpp>` and `<vtr/crypto/secret.hpp>`.

**A nonce must never come twice with one key.** Two boxes with the same one give away both
contents to a large part, and let a stranger make boxes that open. The library does not
notice. Drawn from the system it is safe for four billion boxes with one key; draw a new
one for each box, also when the same file is locked again.

What the box does not do:

- **Make a key of a password.** Do not hash a password with `sha256` for it: a graphics
  card tries billions of them in a second. That takes Argon2, which libsodium has.
- **Hide everything.** The size, the name of the file and when it changed can be seen.
- **Notice an old box.** Last year's `letter.txt` opens as well as today's. Put a number
  into `name`, if that matters.
- **Take a file in pieces.** The whole content is in memory, twice. `seal` and `open` can
  also work in place.

And a lost key is a lost backup.

With `crypto::aes256_gcm` it is the same, and nine times as fast where the processor has
instructions for AES, but only if you tell it so: its second argument is
[what the processor can do](README.md#files). Without them it is far slower than ChaCha20.

## Take an update only from its maker

A device that takes a program from the network must not take everybody's. The maker signs
with a private key that never leaves his computer. The device needs the public key only,
and whoever takes the device apart can sign nothing with it.

<!-- example: examples/crypto_update.cpp#update -->
```cpp
struct update {
  std::uint32_t version;
  byte_view program;
  std::array<std::byte, crypto::ed25519::signature_size> signature;
};

// What is signed: which product this is for, the version, and the program's SHA-256.
std::array<std::byte, 48> to_sign(std::uint32_t version, byte_view program) {
  constexpr std::string_view product = "door-lock v1";
  std::array<std::byte, 48> text{};
  std::ranges::copy(std::as_bytes(std::span(product)), text.begin());
  crypto::store_be32(&text[12], version);
  std::ranges::copy(crypto::sha256::hash(program), &text[16]);
  return text;
}

// On the maker's computer, the only place where the private key is.
update sign(const crypto::ed25519::signer& maker, std::uint32_t version, byte_view program) {
  return {version, program, maker.sign(to_sign(version, program))};
}

// On the device, which has the maker's public key in its own program. Before anything of the
// new program is started.
bool may_install(byte_view maker_public_key, std::uint32_t installed, const update& next) {
  return next.version > installed &&
         crypto::ed25519::verify(maker_public_key, to_sign(next.version, next.program),
                                 next.signature);
}
```

<!-- example: examples/crypto_update.cpp#maker -->
```cpp
int main() {
  crypto::secret<crypto::ed25519::seed_size> seed; // the private key: keep this, and tell nobody
  system_entropy chance;
  if (!chance.fill(seed.view()))
    return 1;
  const auto maker = crypto::ed25519::signer::from_seed(seed.view());
  const byte_view trusted = maker.public_key(); // 32 bytes, which everybody may know

  constexpr std::string_view program = "open the door for the right card";
  constexpr std::string_view evil = "open the door for every card....";
  update next = sign(maker, 7, std::as_bytes(std::span(program)));
  const auto say = [&](const char* what, std::uint32_t installed) {
    std::println("{}: {}", what, may_install(trusted, installed, next) ? "installed" : "refused");
  };
  say("version 7 over 6", 6);
  say("version 7 over 8", 8);
  next.version = 9;
  say("7 that says it is 9", 8);
  next.version = 7;
  next.program = std::as_bytes(std::span(evil));
  say("another program", 6);
}
```

<!-- output: examples/crypto_update.out -->
```text
version 7 over 6: installed
version 7 over 8: refused
7 that says it is 9: refused
another program: refused
```

What is signed says all that the device decides by. Without the version in it, an old
program with a known hole could be sent as a new one; without the product, the program of
another device of yours.

- **Check what you will start.** First the whole program in its place, then the signature
  over what is read back from there, then the switch to it. What is checked in one place
  and read again from another can have changed.
- **Keep the seed offline, and a second key.** If the only one is lost or stolen, the
  devices outside can never be helped again. Put two public keys into the first program.
- **Write down the version** once the new program runs, or the old one is welcome again.

The headers are `<vtr/crypto/ed25519.hpp>`, `<vtr/crypto/sha2.hpp>` and
`<vtr/crypto/bytes.hpp>`. Checking a signature took 0.5 ms on a laptop of 2014
([measured](README.md#benchmarks)); on a small board it was not measured. Without an
operating system the public key and `verify` are the same; only making keys needs random
bytes, for which `<vtr/x86_64/x86_64.hpp>` and `<vtr/aarch64/aarch64.hpp>` have a source.

### Which one do I take?

| You want to know or do | Take |
|---|---|
| Is it the same file? | `sha256` |
| Does it come from somebody who shares a secret with me? | `hmac<sha256>` |
| Does it come from the maker, and everybody may check it? | `ed25519` |
| Nobody else may read it | `chacha20_poly1305` or `aes256_gcm` |
| Talk to somebody over a network | not this: TLS |
| Keep the passwords of users | not this: Argon2, from libsodium |

`x25519`, `hkdf_expand`, ECDSA and RSA are here because TLS and certificates are made of
them. A protocol of your own from these parts is easily one that looks right and is not.

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `open` or `verify` returns `false` | another key, another name, a changed byte, a wrong size | treat it as a lie; it does not say which, and an attacker should not learn it |
| `open` returned `false`, and `out` is unchanged | nothing is written before the tag is right | do not use `out` |
| `seal` returns `false` | `out` is not 16 bytes longer than the content | your own mistake: send nothing |
| `fill` returns `false` | the system has no random bytes | stop: no key, no nonce |

The functions that return a `bool` are `[[nodiscard]]`: a compiler warns when you do not
look at it. A key in a `crypto::secret` is erased when it goes. A `std::string` or a
`std::vector` that once held it is not, and neither is a swap file.

## Testing your program

The two sides of a test are as important as each other: what is right is taken, and what
is nearly right is not. GitHub's documentation gives a secret, a body and the signature
that goes with them, and `signed_with` from above has to agree:

<!-- example: examples/crypto_webhook.cpp#check -->
```cpp
int main() {
  const char* secret = std::getenv("WEBHOOK_SECRET"); // the one that you typed in at GitHub
  if (!secret) {
    std::println(stderr, "set WEBHOOK_SECRET");
    return 1;
  }
  constexpr std::string_view signature =
      "sha256=757107ea0eb2509fc211221cce984b8a37570b6d7586c22c46f4379c8b043e17";
  for (const std::string_view body : {"Hello, World!", "Hello, World?"})
    std::println("{}: {}", body, signed_with(secret, body, signature) ? "from GitHub" : "403");
  std::println("no signature: {}", signed_with(secret, "Hello, World!", "") ? "taken" : "403");
}
```

<!-- output: examples/crypto_webhook.out -->
```text
Hello, World!: from GitHub
Hello, World?: 403
no signature: 403
```

The test sets `WEBHOOK_SECRET` to `It's a Secret to Everybody`, which is a good name for a
secret in a published test and for no other. Take values that somebody else worked out: a
test that locks and opens with your own two functions passes also when both are wrong in
the same way.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The parts are here and give the right answers. The easy form is not, and a guide about
security should not be a list of what to watch for. The list below is what we want to
improve. What comes after "Wanted" does not exist yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- `if (!chance.fill(nonce) || // a new one for each box: never the same twice with one key`
  breaks 5: the one mistake that ruins everything is left to you. Wanted:
  `crypto::box(key).lock(name, content)`, which draws it itself.
- "Password hashing (Argon2, scrypt, PBKDF2)" breaks 4: a key from a password is the first
  thing that a person asks of a program for backups.
- "An AEAD over a message in pieces" breaks 4: a film does not fit into the memory of a
  small machine. Wanted: a box that is written and read in pieces, which notices a missing
  end.
- `return crypto::equal(bytes(expected), bytes(signature)); // not ==, see below` breaks
  5: wanted `hmac<sha256>::verify(secret, body, signature)`, where `==` is no choice.
- `digits += std::format("{:02x}", std::to_integer<int>(b));` breaks 1: every program that
  shows a hash writes this loop. Wanted: `crypto::hex(hash.finish())`.
- `byte_view bytes(std::string_view text) { return std::as_bytes(std::span(text)); }`
  breaks 1: wanted functions that take text as it is.
- `const auto maker = crypto::ed25519::signer::from_seed(seed.view());` breaks 3:
  `signer::generate` makes a key that cannot be saved, so a program draws the seed itself.
  Wanted: `generate` from the system's source, and `seed()`.
- `using system_entropy = vtr::random::getrandom_source;` breaks 3: wanted one name for
  the source of the system that the program is built for.
