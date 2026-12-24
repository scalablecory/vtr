# crypto: hashes, locked boxes and signatures, also without an operating system

A backup goes to somebody else's disk. A server is told by the internet that you pushed a
commit. A door lock is offered a new program. Each time somebody could be lying, and a few
lines can settle it, if the arithmetic under them is right.

**To protect something that matters, take [libsodium](https://doc.libsodium.org/) today.**
It does what this page does with fewer ways to go wrong, it hashes passwords, which this
library cannot, and [an outside expert examined it in
2017](https://www.privateinternetaccess.com/blog/libsodium-audit-results/). For a small
board there is [Monocypher](https://monocypher.org/), which a [security
firm](https://monocypher.org/quality-assurance/audit) examined in 2020. For TLS and for
certificates take OpenSSL.

**No outsider has examined this library.** It is experimental, and this is what stands
behind it:

- **Who wrote it and who read it.** Claude, an AI model, wrote it from the published
  standards. On 2026-12-11 another session of the same model [reviewed
  it](../../../plan/reviews/2026-12-11-p10-crypto-x509.md) and found two errors: a random
  generator that gave the same numbers after a move, and a read past the end in RSA-PSS.
  Both are fixed. Most of the library has changed since, those two places among it, and
  nobody has reviewed that. While this page was written, a third error came to light: a
  public key that was never filled in accepted signatures from anybody. It is fixed, too,
  and says what to expect of code that so few have read.
- **What it computes.** In its tests it gives the published answers of NIST, of the RFCs,
  and of [Wycheproof](https://github.com/C2SP/wycheproof), a collection of inputs that
  broke other libraries, wherever its functions can express the question.
- **What its time tells.** How long it takes must not tell your key. [Valgrind
  checks](tests/README.md#crypto_ct_test-and-crypto_ct_planted) that no secret decides a
  branch or a place in memory, on x86-64 Linux, as GCC 14 and Clang 20 build it with
  `-O2`, `-O3` and `-Os`. That a multiplication always takes the same time is assumed. On
  Arm, RISC-V and Windows nothing is checked. On a Cortex-M3, which multiplies small
  numbers faster, an agreement, a signature or a locked box may tell something of the key.
- **It has no FIPS validation.**

What it is for: programs that have no libsodium below them, such as this repository's TLS
on a machine that boots without an operating system, and people who want to read how it is
done. It allocates nothing, throws nothing, and links only the algorithms that you name.

## A first program

A download has arrived, and the publisher's page shows its SHA-256. Is it the same file?

<!-- example: examples/crypto_first.cpp -->
```cpp
// Did the download arrive as it was sent? Prints a file's SHA-256, and compares it with the
// one that the publisher gives.
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <print>
#include <span>
#include <string>
#include <string_view>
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
  if (argc < 3)
    return 0;
  const auto small = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
  const bool same = std::ranges::equal(digits, std::string_view(argv[2]), {}, {}, small);
  std::println("{}", same ? "as published" : "NOT AS PUBLISHED: do not use it");
  return same ? 0 : 1;
}
```

<!-- output: examples/crypto_first.out -->
```text
$ crypto_first letter.txt
38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
$ crypto_first letter.txt 38C7641B0A2AA2CE4EB27ED9A7C949797F070026BEE9E4282A8EE10D9876F585
38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
as published
$ crypto_first letter.txt 38c7641b0a2aa2ce4eb27ed9a7c949797f070026bee9e4282a8ee10d9876f585
0d9bd73b231d84dd0a76c7115ed3a0641a4ddff697fc87a34ec0f6e3d5480cd7
NOT AS PUBLISHED: do not use it
$ crypto_first lettre.txt
cannot read lettre.txt
```

The file is read in pieces, so it may be larger than the memory. The digits are those of
`sha256sum`, which is about seven times as fast on a processor with SHA instructions: this
library does not use them ([measured](README.md#benchmarks)).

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
// The 32 bytes in "sha256=" and 64 hexadecimal digits.
std::optional<std::array<std::byte, 32>> bytes_in(std::string_view signature) {
  constexpr std::string_view start = "sha256=";
  if (!signature.starts_with(start) || signature.size() != start.size() + 64)
    return std::nullopt;
  const char* at = signature.data() + start.size();
  std::array<std::byte, 32> out;
  for (std::byte& b : out) {
    unsigned value = 0;
    const char* const next = at + 2;
    if (std::from_chars(at, next, value, 16).ptr != next)
      return std::nullopt;
    b = static_cast<std::byte>(value);
    at = next;
  }
  return out;
}

std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// Whether `signature`, the header X-Hub-Signature-256, was made from exactly this body by
// somebody who knows the secret. With no secret nothing is.
[[nodiscard]] bool signed_with(std::string_view secret, std::string_view body,
                               std::string_view signature) {
  const auto sent = bytes_in(signature);
  if (secret.empty() || !sent)
    return false;
  const auto right = crypto::hmac<crypto::sha256>::mac(bytes(secret), bytes(body));
  return crypto::equal(right, *sent); // not ==, see below
}
```

`crypto` is `vtr::crypto`; the headers are `<vtr/crypto/hmac.hpp>` and
`<vtr/crypto/sha2.hpp>`. These decide whether it protects you:

- **`crypto::equal`, not `==`.** `==` may stop at the first byte that differs, and the
  time it takes tells a patient caller how many were right. `equal` looks at all of them.
- **The body as it arrived,** before a JSON parser has touched it: one space more is
  another body.
- **Only the body is signed.** The other headers, which event it is among them, are what
  the caller says.
- **No secret, no entry.** An HMAC with an empty secret works, and everybody can make it.
  A setting that somebody forgot must not open the door.
- **An old call can come again.** The signature does not say when it was made. If a second
  time does harm, remember what you have done already, by something in the body.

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

Link `vtr::random-linux` or `vtr::random-windows`, too; for macOS there is none. `fill`
returns `false` if there are none, and then there must be no key: what it leaves in the
buffer may be zeros. On Linux it waits while the machine boots, until the system has
enough.

<!-- example: examples/crypto_backup.cpp#box -->
```cpp
using cipher = crypto::chacha20_poly1305;
using key = crypto::secret<cipher::key_size>; // 32 bytes, zeros until it is filled
using byte_view = std::span<const std::byte>;
using maybe_bytes = std::optional<std::vector<std::byte>>;

byte_view bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// The nonce, then the locked content and the tag: 28 bytes more than the content. The name
// is not in it, but `open` works only with the same one. It is what the standard calls
// associated data: any bytes, and no secret. Nothing when the system gave no random bytes,
// or the content is over 256 GiB.
[[nodiscard]] maybe_bytes lock(const key& k, std::string_view name, byte_view content) {
  std::vector<std::byte> box(cipher::nonce_size + content.size() + cipher::tag_size);
  const auto nonce = std::span(box).first<cipher::nonce_size>();
  system_entropy chance;
  if (!chance.fill(nonce)) // a new one for each box: never the same twice with one key
    return std::nullopt;
  if (!cipher(k.view()).seal(nonce, bytes(name), content,
                             std::span(box).subspan(cipher::nonce_size)))
    return std::nullopt;
  return box;
}

// The content. Nothing: another key, another name, or not a byte of it can be believed.
[[nodiscard]] maybe_bytes open(const key& k, std::string_view name, byte_view box) {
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
  if (!box)
    return 1;
  std::println("{} bytes became {}", letter.size(), box->size());

  const auto say = [&](std::string_view what, const key& k, std::string_view name) {
    const auto content = open(k, name, *box);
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
  (*box)[20] ^= std::byte{1};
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
one for each box, also when the same file is locked again. Two virtual machines that start
from one snapshot may draw the same bytes. Give each a key of its own that was made
outside it: one that they draw after the start may be the same, too.

### Keep the key

The program above forgets its key when it ends. Yours writes the 32 bytes somewhere, and
they are the whole secret:

- Not beside the boxes, and not in the program: a file that only its user can read, or
  what the system has for passwords.
- Read all 32 bytes back, or stop. A key that was never filled in is 32 zeros: it locks
  and opens without complaint, and everybody has it. The library does not notice, neither
  here nor with the seed of a [signature](#take-an-update-only-from-its-maker).
- A second copy where a fire does not reach the first, on paper for example. A lost key is
  a lost backup.
- A file is not erased by erasing the `crypto::secret`. Neither is a `std::string` that
  once held the key, or the swap file.

### What the box does not do

- **Make a key of a password.** Do not hash a password with `sha256` for it: a graphics
  card tries billions of them in a second. That takes Argon2, which libsodium has.
- **Hide everything.** The size, the name of the file and when it changed can be seen.
- **Notice an old box.** Last year's `letter.txt` opens as well as today's. If that
  matters, put a number into `name`, and keep the newest one with the key, not with the
  boxes.
- **Say why it stayed shut.** Another key and a changed file look the same. Lock a known
  word with each key, and you can tell a wrong key from a damaged file.
- **Take a file in pieces.** The whole content is in memory, twice; without room for it
  `std::bad_alloc` is thrown. If you cut a file yourself, put the number of the piece and
  how many there are into `name`. Otherwise pieces can be swapped or missing, and each one
  still opens.
- **Work in place,** as it is written here. `seal` and `open` can, if `out` begins exactly
  where the input does. With any other overlap both return `true` and the content is lost.
- **Use the processor's instructions for AES.** `crypto::aes256_gcm` can, and has the same
  functions. It is much slower where there are none, and a repeated nonce does more harm:
  read [its hazards](README.md#known-hazards) first.

## Take an update only from its maker

A device that takes a program from the network must not take everybody's. The maker signs
with a private key that never leaves the maker's computer. The device needs the public key
only, and whoever takes the device apart can sign nothing with it.

<!-- example: examples/crypto_update.cpp#update -->
```cpp
constexpr std::string_view product = "door lock"; // one of its own for each product

struct update {
  std::uint32_t version;
  byte_view program;
  std::array<std::byte, crypto::ed25519::signature_size> signature;
};

// What is signed: the SHA-256 of the product's name, the version, the program's SHA-256.
std::array<std::byte, 68> to_sign(std::uint32_t version, byte_view program) {
  std::array<std::byte, 68> text{};
  std::ranges::copy(crypto::sha256::hash(std::as_bytes(std::span(product))), &text[0]);
  crypto::store_be32(&text[32], version);
  std::ranges::copy(crypto::sha256::hash(program), &text[36]);
  return text;
}

// On the maker's computer, the only place where the private key is.
update sign(const crypto::ed25519::signer& maker, std::uint32_t version, byte_view program) {
  return {version, program, maker.sign(to_sign(version, program))};
}

// On the device, which has the maker's public key in its own program. Before anything of the
// new program is started.
[[nodiscard]] bool may_install(byte_view maker_public_key, std::uint32_t installed,
                               const update& next) {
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
another device of yours. Each part has a fixed size, so none can run into the next.

- **Check what you will start.** First the whole program in a spare place, then the
  signature over what is read back from there, then the switch to it. What is checked in
  one place and read again from another can have changed.
- **Write down the version** once the new program runs, or the old one is welcome again.
- **Keep the seed offline, and a second key.** If the only one is lost, the devices
  outside can never be updated again. Put two public keys into the first program and the
  second seed into a safe. If one is stolen, the update that throws it out has to reach
  the devices before the thief does.
- **It is checked at the installation only.** Whoever can write to the device's memory
  does not need a signature, unless the device also checks at each start.

A public key that was never filled in accepts nothing: `verify` refuses 32 zeros and the
few other keys that would believe everybody. It cannot see that a public key was made from
a seed that was never filled in. So the maker looks at `fill`, as above.

The headers are `<vtr/crypto/ed25519.hpp>`, `<vtr/crypto/sha2.hpp>` and
`<vtr/crypto/bytes.hpp>`. Checking a signature took 0.5 ms on a laptop of 2014, and
hashing the program 8 ms for each MiB ([measured](README.md#benchmarks)); on a small board
neither was measured. Without an operating system checking is the same. Only making a key
needs random bytes; `<vtr/x86_64/x86_64.hpp>` and `<vtr/aarch64/aarch64.hpp>` have a
source, for processors with an instruction for it.

### Which one do I take?

| You want to know or do | Take |
|---|---|
| Is it the same file? | `sha256` |
| Does it come from somebody who shares a secret with me? | `hmac<sha256>` |
| Does it come from the maker, and everybody may check it? | `ed25519` |
| Nobody else may read it | `chacha20_poly1305` |
| Talk to somebody over a network | not this: TLS |
| Keep the passwords of users | not this: Argon2, from libsodium |

`x25519`, `hkdf_expand`, ECDSA and RSA are here because TLS and certificates are made of
them. A protocol of your own from these parts is easily one that looks right and is not.

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `open` or `verify` returns `false` | another key, another name, a changed byte, a wrong size | treat it as a lie; it does not say which, and an attacker should not learn it |
| the same, for what is right as well | `out` is not exactly 16 bytes shorter than the box without its nonce, or the public key is not the maker's 32 bytes | your own mistake |
| `open` returned `false`, and `out` is unchanged | nothing is written before the tag is right | do not use `out` |
| `seal` returns `false` | `out` is not 16 bytes longer than the content, or that is over 256 GiB (64 GiB with AES) | your own mistake: send nothing |
| `fill` returns `false` | the system has no random bytes | stop: no key, no nonce |

The library's functions that return a `bool` are `[[nodiscard]]`: a compiler warns when
you do not look at it. A key in a `crypto::secret` is erased when the object goes; a
program that crashes or calls `std::exit` may leave it in memory.

## Testing your program

The two sides of a test are as important as each other: what is right is taken, and what
is nearly right is not. [GitHub's
documentation](https://docs.github.com/en/webhooks/using-webhooks/validating-webhook-deliveries)
gives a secret, a body and the signature that goes with them, and `signed_with` from above
has to agree:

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

The parts are here, and they pass the published tests. The easy form is not, and a guide
about security should not be a list of what to watch for.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- `if (!chance.fill(nonce)) // a new one for each box: never the same twice with one key`
  breaks 5: the one mistake that ruins everything is left to you. Wanted:
  `crypto::box(key).lock(name, content)`, which draws it itself.
- "Password hashing (Argon2, scrypt, PBKDF2)" breaks 4: a key from a password is the first
  thing that a person asks of a program for backups.
- "An AEAD over a message in pieces" breaks 4: a film does not fit into the memory of a
  small machine. Wanted: a box that is written and read in pieces, which notices a missing
  end.
- `return crypto::equal(right, *sent); // not ==, see below` breaks 5: wanted
  `hmac<sha256>::verify(secret, body, signature)`, where `==` is no choice.
- `digits += std::format("{:02x}", std::to_integer<int>(b));` breaks 1: every program that
  shows a hash writes this loop, and the webhook the other way round. Wanted:
  `crypto::hex(hash.finish())` and its opposite.
- `byte_view bytes(std::string_view text) { return std::as_bytes(std::span(text)); }`
  breaks 1: wanted functions that take text as it is.
- `const auto maker = crypto::ed25519::signer::from_seed(seed.view());` breaks 3:
  `signer::generate` makes a key that cannot be saved, so a program draws the seed itself.
  Wanted: `generate` from the system's source, and `seed()`.
- `using system_entropy = vtr::random::getrandom_source;` breaks 3: wanted one name for
  the source of the system that the program is built for.
- Held by the release check: `vtr/crypto/hmac_drbg.hpp hmac_drbg_config`,
  `tests/aead_test.cpp`, `tests/aes_gcm_test.cpp`, `tests/ct_test.cpp`,
  `tests/drbg_test.cpp`, `tests/ecdsa_test.cpp`, `tests/ed25519_test.cpp`,
  `tests/hash_test.cpp`, `tests/mp_test.cpp`, `tests/rsa_test.cpp`,
  `tests/x25519_test.cpp`.
