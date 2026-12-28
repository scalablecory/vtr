# crypto: hashes, encryption and signatures, also without an operating system

A backup goes to somebody else's disk. A server is told by the internet that you pushed a
commit. A door lock is offered a new program. Each time somebody could be lying, and a few
lines can settle it, if the arithmetic under them is right.

**To protect something that matters, take [libsodium](https://doc.libsodium.org/) today.**
It does all that this page does. It also locks a file in pieces, which this library
cannot, and [an outside expert examined it in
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
  nobody has reviewed that: the box and the keys below are newer. While this page was
  written, a third error came to light: a public key that was never filled in accepted
  signatures from anybody. It is fixed, too, and says what to expect of code that so few
  have read.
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
done. It links only the algorithms that you name.

## A first program

A download has arrived, and the publisher's page shows its SHA-256. Is it the same file?

<!-- example: examples/crypto_first.cpp -->
```cpp
// Did the download arrive as it was sent? Prints a file's SHA-256, and compares it with the
// one that the publisher gives.
#include <cstdio>
#include <fstream>
#include <print>
#include <span>
#include <vector>
#include <vtr/core/output.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/sha2.hpp>

namespace crypto = vtr::crypto;

int main(int argc, char** argv) {
  if (argc < 2) {
    std::println(stderr, "usage: {} FILE [SHA-256]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  crypto::sha256 hash;
  std::vector<char> piece(65536);
  while (file.read(piece.data(), std::ssize(piece)) || file.gcount() > 0)
    hash.update(std::as_bytes(std::span(piece).first(static_cast<std::size_t>(file.gcount()))));
  if (!file.eof()) { // a file that is not there, or a disk that fails
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }

  const auto digest = hash.finish();
  std::println("{}", crypto::hex(digest).view());
  const bool same = argc < 3 || crypto::from_hex<32>(argv[2]) == digest;
  if (argc > 2)
    std::println("{}", same ? "as published" : "NOT AS PUBLISHED: do not use it");
  return vtr::end_of_output(same ? 0 : 1, 2);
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
Whoever can replace the file on a web page can replace the number beside it. Against that
there are [signatures](#take-an-update-only-from-its-maker).

Link `vtr::crypto`. `sha384` and `sha512` are used in the same way.
[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Is this call from GitHub?

GitHub calls a URL of yours when somebody pushes, and anybody can call it. So GitHub signs
each call with a secret that you typed in on its page. The header is
`X-Hub-Signature-256`:

<!-- example: examples/crypto_webhook.cpp#signed -->
```cpp
// Whether `header`, X-Hub-Signature-256, was made from exactly this body by somebody who
// knows the secret.
[[nodiscard]] bool from_github(std::string_view secret, std::string_view body,
                               std::string_view header) {
  constexpr std::string_view start = "sha256=";
  if (!header.starts_with(start))
    return false;
  const auto sent = crypto::from_hex<32>(header.substr(start.size()));
  return sent && crypto::hmac<crypto::sha256>::verify(secret, body, *sent);
}
```

`crypto` is `vtr::crypto`; the headers are `<vtr/crypto/hmac.hpp>`, `<vtr/crypto/hex.hpp>`
and `<vtr/crypto/sha2.hpp>`. `verify` looks at all bytes of the signature, however early
one is wrong, so its time tells a patient caller nothing. For an empty secret it is
`false`: a setting that somebody forgot must not open the door. The rest is yours:

- **The body as it arrived,** before a JSON parser has touched it: one space more is
  another body.
- **Only the body is signed.** The other headers, which event it is among them, are what
  the caller says.
- **An old call can come again.** The signature does not say when it was made. If a second
  time does harm, remember what you have done already, by something in the body.

Never sign with `sha256` over the secret and the body instead: whoever has one such result
can make the one of a longer body.

## Lock a file before it leaves

A box that only your key opens, for a disk that is not yours. The whole program is
[crypto_backup.cpp](examples/crypto_backup.cpp). The key and the files are the work of
[`secrets`](../secrets/USAGE.md), which goes with it.

<!-- example: examples/crypto_backup.cpp#key -->
```cpp
// The same key in each run, from whatever folder it is started. Nobody else can read its file.
crypto::box::key my_key(const std::string& file, system_source& chance) {
  return secrets::read_or_make_key<crypto::box::key>(file, chance, [&] {
    std::println("I made a new key. Put a copy of it into a safe: {}", file);
  });
}
```

<!-- example: examples/crypto_backup.cpp#box -->
```cpp
// All of a file, whoever else can read it: it is no secret of this program's.
secrets::bytes load(const std::string& name) {
  auto there = secrets::read(name, SIZE_MAX);
  if (!there)
    throw std::runtime_error("there is no such file");
  return std::move(there->content);
}

int main(int argc, char** argv) {
  const std::string_view what = argc == 3 ? argv[1] : "";
  if (what != "lock" && what != "open") {
    std::println(stderr, "usage: {} lock|open FILE", argv[0]);
    return 2;
  }
  const std::string file = argv[2], locked = file + ".locked";
  // The box knows its file by name, not by folder: both may move.
  const std::string name = std::filesystem::path(file).filename().string();
  if (what == "lock" && name == "backup.key") {
    std::println("the key cannot open the box that it lies in: put a copy of it into a safe");
    return 1;
  }
  std::string at = "backup.key"; // the file that a failure is about
  try {
    const std::string kept = secrets::path_for("crypto_backup", "backup.key");
    system_source chance;
    if (what == "lock") {
      at = file;
      const auto content = load(file);
      at = kept;
      const crypto::box mine(my_key(kept, chance), chance);
      at = locked;
      secrets::make(locked, mine.lock({.name = name, .content = content}), secrets::if_possible);
      std::println("{} is ready", locked);
    } else {
      at = locked;
      const auto box = load(locked);
      at = kept;
      const crypto::box mine(secrets::read_key<crypto::box::key>(kept), chance);
      const auto content = mine.open(name, box);
      if (!content) {
        std::println("{} was changed, or is another file, or was locked with another key", locked);
        return 1;
      }
      at = file;
      secrets::make(file, *content, secrets::if_possible); // never over one that is there
      std::println("{} is back", file);
    }
  } catch (const std::exception& e) { // a file, or a key that is none, or no random bytes
    std::println("{}: {}", at, e.what());
    return 1;
  }
}
```

<!-- output: examples/crypto_backup.out -->
```text
$ crypto_backup lock letter.txt
I made a new key. Put a copy of it into a safe: ~/.local/share/crypto_backup/backup.key
letter.txt.locked is ready
$ crypto_backup open letter.txt
letter.txt is back
$ cat letter.txt
We meet at 8.
# somebody calls the box will.txt.locked
$ crypto_backup open will.txt
will.txt.locked was changed, or is another file, or was locked with another key
# somebody changes one bit of letter.txt.locked
$ crypto_backup open letter.txt
letter.txt.locked was changed, or is another file, or was locked with another key
# backup.key is empty
$ crypto_backup open letter.txt
~/.local/share/crypto_backup/backup.key: the file with the secret is empty: take the copy, or remove the file if nothing was ever made with it
```

The headers are `<vtr/crypto/box.hpp>`, `<vtr/random/system.hpp>` and
`<vtr/secrets/system.hpp>`; link `vtr::random-system` and `vtr::secrets-system`, too. They
are for Linux and Windows. For macOS there are none.

- **A box** is 28 bytes longer than what is in it. The name is not in it, but only the
  same name opens it: nobody can pass one file off as another. Here the name is without
  the folder, so a box may move to another one, and two files of the same name in two
  folders can be swapped. It is ChaCha20-Poly1305 with the nonce in front, which other
  libraries can open as well.
- **The key and the nonce,** a number that no two boxes may share, come from the system.
  If it has none, `generate` and `lock` throw, and there is no key and no box. A source
  that says it repeats itself, as `random::seeded_source` does, does not compile here.
- **One key is good for four billion boxes.** Two virtual machines that start from one
  snapshot may draw the same bytes. Give each a key of its own that was made outside it:
  one that they draw after the start may be the same, too.
- **Without a heap,** the same calls take a buffer first:
  `mine.lock(room, {.name = name, .content = content})`.

### Keep the key

Whoever reads `backup.key` can open everything, and without it nobody can.

- Not beside the boxes, and not in the program: a file that only its user can read, or
  what the system has for passwords. `read_or_make_key` makes such a file, and refuses one
  that others can read or change, and a disk that knows no rights
  ([more](../secrets/USAGE.md)).
- One place for it, from whatever folder the program is started: `path_for` names it. In
  another folder the program would make a second key, which opens none of the old boxes.
  To open, it takes `read_key`, which never makes one.
- A second copy where a fire does not reach the first, on paper for example.
  `crypto::hex(key.view())` writes the key as text, and `crypto::from_hex<32>` reads it.
- `from_bytes` throws for a file that was cut or never filled in. It cannot see that a key
  is the wrong one.
- A `box::key` is erased when it goes. The file is not, nor is a `std::vector` with what
  was in the box, nor the swap file.

### What the box does not do

- **Make a key of a password.** Do not hash a password with `sha256` for it: a graphics
  card tries billions of them in a second. Take a
  [box that opens with a passphrase](#keep-notes-that-open-with-a-passphrase).
- **Hide everything.** The size, the name of the file and when it changed can be seen.
- **Notice an old box.** Last year's `letter.txt` opens as well as today's. If that
  matters, put a number into the name, and keep the newest one with the key, not with the
  boxes.
- **Say why it stayed shut.** Another key and a changed file look the same. Lock a known
  word with each key, and you can tell a wrong key from a damaged file.
- **Take a file in pieces.** The whole content is in memory, twice; without room for it
  `std::bad_alloc` is thrown. If you cut a file yourself, put the number of the piece and
  how many there are into the name. Otherwise pieces can be swapped or missing, and each
  one still opens.
- **Use the processor's instructions for AES.** `crypto::aes256_gcm` can. It is a part for
  protocols, which number their messages: you give the nonce yourself, and one that comes
  twice gives the content away. Read [its hazards](README.md#known-hazards) first.

## Keep notes that open with a passphrase

A key has to lie somewhere. A passphrase lies in your head: whoever has the computer has
the file, and still cannot read it. `crypto_vault add` takes a note, and `crypto_vault`
shows them all. To open the file:

<!-- example: examples/crypto_vault.cpp#open -->
```cpp
// The notes as text, a line for each, and the box that locks them again without a second wait.
struct vault {
  crypto::passphrase_box box;
  secrets::bytes notes;
};

std::optional<vault> unlock(std::span<const std::byte> locked, system_source& chance) {
  const auto words = secrets::ask_passphrase("Your passphrase: ");
  auto opened = crypto::passphrase_box::open(words, "notes", locked, chance);
  if (!opened) {
    std::println("{}", describe(opened.error().why));
    return std::nullopt;
  }
  vault mine{opened->box, secrets::bytes(opened->content)};
  crypto::wipe(opened->content); // `notes` is erased when it goes; this would not be
  return mine;
}
```

To make it, once:

<!-- example: examples/crypto_vault.cpp#make -->
```cpp
vault make_vault(const std::string& file, system_source& chance) {
  std::println("There is no vault yet. I make one: {}", file);
  std::println("Nobody can bring a forgotten passphrase back, and without it the notes are lost.");
  const auto words = secrets::ask_new_passphrase("A passphrase for it: ");
  return {crypto::passphrase_box::make(words, crypto::argon2_cost::half_a_second(), chance), {}};
}
```

And to change it, one window at a time:

<!-- example: examples/crypto_vault.cpp#add -->
```cpp
int add(const std::string& file, system_source& chance) {
  const auto mine = secrets::lock(file); // one at a time, until this returns
  if (!mine) {
    std::println("another window is changing the vault");
    return 1;
  }
  // Only a file that is not there is a new vault. One that is empty was lost, and is refused.
  const auto kept = find_vault(file);
  const auto open = kept ? unlock(kept->content, chance) : make_vault(file, chance);
  if (!open)
    return 1;
  const auto note = secrets::ask_passphrase("The note (it is not shown): ");
  if (note.empty()) {
    std::println("nothing was typed, so nothing is changed");
    return 1;
  }
  const std::size_t before = open->notes.size();
  secrets::bytes notes = open->notes.resized(before + note.size() + 1);
  std::ranges::copy(note, notes.begin() + before);
  notes.data()[notes.size() - 1] = std::byte{'\n'};
  const auto locked = open->box.lock({.name = "notes", .content = notes});
  if (kept)
    secrets::replace(file, locked, secrets::if_possible);
  else // refuses, if a vault came back while somebody typed: from a backup, or another computer
    secrets::make(file, locked, secrets::if_possible);
  std::println("The note is in the vault.");
  return 0;
}
```

<!-- output: examples/crypto_vault.out -->
```text
$ crypto_vault
There is no vault yet: `crypto_vault add` makes one.
$ crypto_vault add
There is no vault yet. I make one: ~/.local/share/crypto_vault/notes.vault
Nobody can bring a forgotten passphrase back, and without it the notes are lost.
The note is in the vault.
# from another folder
$ crypto_vault add
The note is in the vault.
$ crypto_vault
the spare key is under the third pot
the safe: 31-4-15
# a slip of the finger
$ crypto_vault
the passphrase is wrong, or the beginning of the file is damaged
# one byte of the notes is changed on the disk
$ crypto_vault
the passphrase is right, but the file is damaged, or was locked under another name
# the file is empty
$ crypto_vault add
this file was not locked with a passphrase by this program, or its beginning is damaged
# while another window waits for its passphrase
$ crypto_vault add
another window is changing the vault
```

- **It takes half a second on purpose,** and 256 MiB of memory. Whoever steals the file
  has to pay that for each word that they try. Your program pays once: `opened->box` locks
  the changed notes without another wait.
- **A long passphrase is what protects it.** Four or five words that have nothing to do
  with each other are good. A name with a year is found all the same.
- **A forgotten passphrase cannot be brought back,** by you or by anybody. Say so before
  the person makes one up, as this program does.
- **A slip and a damaged file are two answers.** When the first 68 bytes of the file are
  damaged it looks like a wrong passphrase, and the message says that too.
- **The passphrase is never an argument.** Other programs can see the command line, and
  the shell keeps it. `ask_passphrase` does not show what is typed, and a script can give
  it on the standard input.
- **A new vault never takes the place of one that is there.** `secrets::make` refuses, if
  a backup or another computer brought the old one back while somebody typed. A link to a
  stick that is not plugged in is no missing vault either.
- **It does not notice an old file.** Whoever can write there can put last week's in the
  place of today's, and it opens. Nor does the lock keep out a program that copies files
  between computers: what it writes while you type a note is replaced.

On a computer with little memory take `argon2_cost::small_machine()`, and ask for a longer
passphrase. The file says which it was made with, so both open.

## Take an update only from its maker

A device that takes a program from the network must not take everybody's. The maker signs
with a private key that never leaves the maker's computer. The device needs the public key
only, and whoever takes the device apart can sign nothing with it.

<!-- example: examples/crypto_update.cpp#update -->
```cpp
struct update {
  std::uint32_t version;
  std::string_view program;
  crypto::ed25519::signature signature;
};

// What is signed: the SHA-256 of the product's name, the version, the program's SHA-256.
std::array<std::byte, 68> to_sign(std::uint32_t version, std::string_view program) {
  std::array<std::byte, 68> text{};
  std::ranges::copy(crypto::sha256::hash("door lock"), &text[0]); // its own for each product
  crypto::store_be32(&text[32], version);
  std::ranges::copy(crypto::sha256::hash(program), &text[36]);
  return text;
}

// On the maker's computer, the only place where the private key is.
update sign(const crypto::ed25519::signer& maker, std::uint32_t version, std::string_view program) {
  return {version, program, maker.sign(to_sign(version, program))};
}

// On the device, which has the maker's public key in its own program. Before anything of the
// new program is started.
[[nodiscard]] bool may_install(crypto::ed25519::public_key maker, std::uint32_t installed,
                               const update& next) {
  return next.version > installed &&
         crypto::ed25519::verify(maker, to_sign(next.version, next.program), next.signature);
}
```

<!-- example: examples/crypto_update.cpp#maker -->
```cpp
int main() try {
  vtr::random::system_source chance;
  const auto key = crypto::ed25519::key::generate(chance); // keep key.view(), and tell nobody
  const crypto::ed25519::signer maker(key);
  const auto& trusted = maker.public_key(); // 32 bytes, which everybody may know

  update next = sign(maker, 7, "open the door for the right card");
  const auto say = [&](std::string_view what, std::uint32_t installed) {
    std::println("{}: {}", what, may_install(trusted, installed, next) ? "installed" : "refused");
  };
  say("version 7 over 6", 6);
  say("version 7 over 8", 8);
  next.version = 9;
  say("7 that says it is 9", 8);
  next.version = 7;
  next.program = "open the door for every card....";
  say("another program", 6);
} catch (const vtr::failure& e) { // the system gave no random bytes: there is no key
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/crypto_update.out -->
```text
version 7 over 6: installed
version 7 over 8: refused
7 that says it is 9: refused
another program: refused
```

The next version is signed with the same key. The maker's program reads it back with
`crypto::ed25519::key::from_bytes`, as [the backup](#lock-a-file-before-it-leaves) does.

What is signed says all that the device decides by. Without the version in it, an old
program with a known hole could be sent as a new one; without the product, the program of
another device of yours. Each part has a fixed size, so none can run into the next.

- **Check what you will start.** First the whole program in a spare place, then the
  signature over what is read back from there, then the switch to it. What is checked in
  one place and read again from another can have changed.
- **Write down the version** once the new program runs, or the old one is welcome again.
- **Keep the private key offline, and a second one.** If the only one is lost, the devices
  outside can never be updated again. Put two public keys into the first program and the
  second private key into a safe. If one is stolen, the update that throws it out has to
  reach the devices before the thief does.
- **It is checked at the installation only.** Whoever can write to the device's memory
  does not need a signature, unless the device also checks at each start.

A public key that was never filled in accepts nothing: `verify` refuses 32 zeros and the
few other keys that would believe everybody.

The headers are `<vtr/crypto/ed25519.hpp>`, `<vtr/crypto/sha2.hpp>`,
`<vtr/crypto/bytes.hpp>` and `<vtr/random/system.hpp>`. Checking a signature took 0.5 ms
on a laptop of 2014, and hashing the program 8 ms for each MiB
([measured](README.md#benchmarks)); on a small board neither was measured. Without an
operating system checking is the same. Only making a key needs random bytes;
`<vtr/x86_64/x86_64.hpp>` and `<vtr/aarch64/aarch64.hpp>` have a source, for processors
with an instruction for it.

### Which one do I take?

| You want to know or do | Take |
|---|---|
| Is it the same file? | `sha256` |
| Does it come from somebody who shares a secret with me? | `hmac<sha256>` |
| Does it come from the maker, and everybody may check it? | `ed25519` |
| Nobody else may read it | `box` |
| The same, with a passphrase that a person knows in the place of a key | [`passphrase_box`](#keep-notes-that-open-with-a-passphrase) |
| Talk to somebody over a network | not this: TLS |
| Keep the passwords of users | [`passwords`](../passwords/USAGE.md) in a server; `keep_password` and `check_password` in a program that does nothing else meanwhile |

`chacha20_poly1305`, `x25519`, `hkdf_expand`, ECDSA and RSA are here because TLS and
certificates are made of them. A protocol of your own from these parts is easily one that
looks right and is not.

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `open` returns nothing, or `verify` `false` | another key, another name, a changed byte, a wrong size | treat it as a lie; it does not say which, and an attacker should not learn it |
| `vtr::io_failure`, "the system gave no random bytes" | a sandbox forbids the call, for example | stop; do not make a key another way |
| `vtr::invalid_argument`, "this is no private key" | a file that is cut, or was never filled in | take the copy |
| `vtr::out_of_space` or `vtr::invalid_argument`, from `lock` or `open` with a buffer | it is too small, or the name lies in it | your own mistake; a box takes 28 bytes more than its content |
| the compiler says "this source gives the same bytes again" | a source for tests | `random::system_source`, or in a test `random::predictable_on_purpose` |

The compiler warns when you do not look at what `open` or `verify` returns. A key is
erased when the object goes; a program that crashes or calls `std::exit` may leave it in
memory.

## Testing your program

The two sides of a test are as important as each other: what is right is taken, and what
is nearly right is not. [GitHub's
documentation](https://docs.github.com/en/webhooks/using-webhooks/validating-webhook-deliveries)
gives a secret, a body and the signature that goes with them, and `from_github` from above
has to agree:

<!-- example: examples/crypto_webhook.cpp#check -->
```cpp
int main() {
  const char* secret = std::getenv("WEBHOOK_SECRET"); // the one that you typed in at GitHub
  if (!secret) {
    std::println(stderr, "set WEBHOOK_SECRET");
    return 1;
  }
  constexpr std::string_view header =
      "sha256=757107ea0eb2509fc211221cce984b8a37570b6d7586c22c46f4379c8b043e17";
  for (const std::string_view body : {"Hello, World!", "Hello, World?"})
    std::println("{}: {}", body, from_github(secret, body, header) ? "from GitHub" : "403");
  std::println("no signature: {}", from_github(secret, "Hello, World!", "") ? "taken" : "403");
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

The mistakes that ruin everything, a nonce that comes twice and a key that is none, are no
longer left to you. What is missing is what the first person with a film asks for, and a
reader who did not help to write it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- "An AEAD over a message in pieces" breaks 4: a film does not fit into the memory of a
  small machine. Wanted: a box that is written and read in pieces, which notices a missing
  end.
- Held by the release check: `vtr/crypto/hmac_drbg.hpp hmac_drbg_config`,
  `tests/aead_test.cpp`, `tests/aes_gcm_test.cpp`, `tests/ct_test.cpp`,
  `tests/drbg_test.cpp`, `tests/ecdsa_test.cpp`, `tests/ed25519_test.cpp`,
  `tests/hash_test.cpp`, `tests/mp_test.cpp`, `tests/rsa_test.cpp`,
  `tests/x25519_test.cpp`.
