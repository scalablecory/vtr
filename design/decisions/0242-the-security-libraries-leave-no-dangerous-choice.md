# 0242: The security libraries leave no dangerous choice to a program

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 6)
- Governs: `libraries/security/crypto/`, `libraries/core/random/`,
  `hal/linux/random-linux/`, `hal/windows/random-windows/`, `cmake/vtr.cmake`,
  `libraries/security/x509/`, `libraries/security/x509-crypto/`, `hal/linux/x509-linux/`,
  `hal/windows/x509-windows/`

## Context

`crypto`, `x509` and `x509-crypto` were made for this repository's TLS, which derives its
nonces, compares its tags and knows its algorithms. A program that uses them alone has to
do all that itself, and their guides (12l batch 6) show how much care that takes. Readers
of the guides found four defects:

- a key that was never filled in is 32 zero bytes, and locks and opens without a word;
- `seal` in place at another offset loses the content and answers `true`;
- `x509::verify_chain` does not compile with a `const` verifier, and the error comes from
  inside;
- the function that signs for `x509::issue` cannot say no: a program that puts an empty
  signature in the place of an error gets a certificate that nobody can verify.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. The target programs were written out in full, before the
library, and are the libraries' examples now.

Bounds: the calls of `tls`, `quic` and `web` stay as they are. `hello_web` grows only by
what items 3 and 12 cost, whose defects lose content or make a useless certificate. The
lead chose that over an image that stays the same. It links the ciphers, the DRBG, the
P-256 signer, `x509::parse` and `issue`, and no path validation, so what changes in
`verify_chain` is measured on a TLS client as well.

## Alternatives

- **Better warnings in the guides.** They are there now. A reader who copies one block
  does not read them.
- **A box that finds its own chance** (`box(key).lock(name, content)`). A portable library
  may not name an operating system, and a hidden source cannot be replaced in a test or in
  an image. The program names the source once, when it makes the box.
- **A box that counts its nonces.** The count has to survive a restart, a copy of the disk
  and a second machine. When it does not, the key is lost.
- **XChaCha20-Poly1305**, whose nonce of 24 bytes has room for any number of boxes. It is
  an expired draft and no RFC, and decision 0045 takes established algorithms only.
- **A key of its own for each box**, by HKDF from 32 random bytes. Sound, without the
  limit of item 2, and a format that no other library opens. Left for the box in pieces.
- **`false` or an empty `optional` when the source of chance fails.** The guides' programs
  handle it, and it is the line that gets left out. `[[nodiscard]]` stops only the
  careless.
- **`signer::generate(chance)` that returns a signer.** A maker has to keep the private
  key, and the Ed25519 signer no longer has it. So the key is made, kept, and the signer
  made of it (item 1).
- **One function for every algorithm that a certificate knows**, with the algorithm as an
  argument. It is `verifier::verify`, and stays for whoever has a protocol that says
  which.
- **The system's certificates through OpenSSL or `CertGetCertificateChain`.** The first is
  not ours to link, and the second decides by itself, with rules other than
  `verify_chain`'s.

## Decision

### `random` and `crypto`

- **1. A key cannot be empty.** `box::key`, `ed25519::key`, `ecdsa_p256_sha256::key` and
  `ecdsa_p384_sha384::key` are types of their own, so one is not taken for another. There
  is no default constructor. `generate(chance)` makes one, `from_bytes(kept)` takes one
  that was kept and refuses a wrong size, all zeros, and for ECDSA a number outside the
  group, and `view()` gives the bytes to keep. It is erased when it goes. A move copies,
  so no key is left empty by one. `ed25519::signer(key)` and `ecdsa...::signer(key)`
  cannot fail. `secret<N>` stays, for protocols.
- **2. `crypto::box`** is ChaCha20-Poly1305 with a fresh nonce from the source in front:
  nonce, content, tag, 28 bytes more than the content, which other libraries can open.
  `box(key, chance).lock(name, content)` and `open(name, box)` (since decision 0279 item
  12: `lock({.name = ..., .content = ...})`). The name is authenticated and not in the
  box. One key is good for 2^32 boxes: two equal nonces are then as likely as one in 2^33.
  A box cannot count over restarts, so the header and the guide say so.
- **3. Overlap.** The box takes content from anywhere, inside the room for the result too:
  it moves it first. A name inside the room is refused. The ciphers' own `seal` and `open`
  answer `false`, with nothing written, for content that overlaps the result and does not
  begin with it. `seal` does the same for a result over the associated data or the nonce,
  which it reads again for the tag: it had answered `true` for a box that nobody can open.
  The check is in the two functions of each cipher and not in the headers, where every
  caller gets a copy (Evidence). Every image that seals pays for it.
- **4. `hmac<H>::verify(secret, message, tag)`** compares in constant time. An empty
  secret and a shortened tag are `false`.
- **5. Text is taken as it is.** `crypto::input` is made from text or from bytes, and the
  new functions take it. `hash`, `mac`, `sign` and `verify` that exist get an overload for
  text, and the ones for bytes stay. A key is never made from text: a password is no key.
  `as_text(bytes)` is the way back, `hex(bytes)` and `from_hex<N>(text)` write and read
  hexadecimal without a branch or an index that depends on it, since keys are kept so.
- **6. When the source of chance fails,** what needs it throws `io_failure`
  (`crypto::error::entropy_failure`): `generate`, `lock`, `sign` with a source and
  `own_certificate`. There is then no key, no box, no signature and no certificate, and no
  weaker source steps in. ECDSA could sign without fresh bytes (RFC 6979). It does not,
  because a machine whose source is broken should stop before it makes its next key.
- **7. A predictable source is refused** when a program compiles, by `generate`, `box`,
  `own_certificate` and `sign` with a source, with a sentence that says why. After a
  restart `random::seeded_source` gives the same bytes again, and so the same nonces. A
  source says so about itself (`static constexpr bool predictable = true`). A test that
  means it writes `random::predictable_on_purpose(source)`. Two ways past it stay:
  `random::entropy_ref` hides what is behind it, and `hmac_drbg` takes one, so a generator
  seeded from a predictable source is not noticed.
- **8. One name for the system's source:** `random::system_source`, in
  `<vtr/random/system.hpp>`. `random-linux` and `random-windows` each have that header,
  and a program names `random-system` in CMake, which is the one for the system it is
  built for. A board has no such header, and its program names the board's own source.

### `x509` and `x509-crypto`

- **9. `verify_chain_for(host, sent, trusted, now)`** in `x509-crypto`: is this chain
  good, for this name, now. It has "chain" in its name because it judges certificates,
  which anybody can copy, and not the server that shows them. `now` is a
  `std::chrono::sys_seconds`, or one of minutes, hours or days; milliseconds and another
  clock's time do not compile. (The header tells one by its form, `judged_at`, since
  `<chrono>` would cost every includer two seconds. An image has no such clock, and
  names its count: `judged_at::seconds_since_1970(count)`.) The refusal says why and at
  which certificate. The algorithms are a template argument, all by default. Its comment,
  and the guide beside the call, say what it does not do: whoever shows the chain need not
  hold its key, which is TLS's to check, and whether a certificate was withdrawn is not
  asked.
- **10. `signed_by(certificate, text, signature)`** has one algorithm for each kind of
  key: ECDSA with SHA-256 for P-256 and with SHA-384 for P-384, Ed25519, and RSA PKCS #1
  v1.5 with SHA-256, which `openssl dgst -sha256 -sign` writes. TLS 1.3 does not sign with
  the last one, so a server's RSA signature cannot be shown as one under a text. A
  certificate with a keyUsage must allow digitalSignature or nonRepudiation. One with an
  extKeyUsage must name document signing (id-kp-documentSigning, RFC 9336, for what people
  read) or any purpose, because otherwise it is for something else. With both extensions
  both must allow it, each looked at by itself (RFC 5280 4.2.1.12). With neither it is
  allowed. This call looks the purpose up in the certificate, so `x509::parse` does not
  grow. The refusal tells "not signed" from "this certificate is not for that", and both
  from a kind of key that it cannot check, which is no judgment about the text. It says
  nothing about who the holder is, or whether the certificate is still good.
- **11. `own_certificate(name, key, chance)`** is a device's certificate in one call, with
  the profile of `x509::issue`. `fingerprint(der)` gives the text that browsers show.
- **12. A signer can say no.** `issue` takes a `sign` that returns an `optional` or an
  `expected`, and throws `invalid_argument` when it is empty. What `sign` throws passes,
  as today, so item 6 needs nothing more. A plain signature of no bytes, which is written
  into the certificate today, is refused the same way.
- **13. `verify_chain` takes a `const` verifier.**
- **14. `x509::read_pem(text)`** gives a `certificate_list`, which has its own copy. It
  reads the blocks marked CERTIFICATE (RFC 7468), ignores text around them, and passes
  over others, a private key among them, without decoding them. When there is no
  certificate, it says what there is instead: a key, a locked one, a request, DER, or text
  of two bytes a character. Limits: 4 MiB of text and
  1,024 certificates. A damaged certificate refuses the whole file, with its line. It is
  fuzzed from its first commit.
- **15. `x509::system_anchors()`** in `<vtr/x509/system_anchors.hpp>`, by two components,
  `x509-linux` and `x509-windows`, and `x509-system` in CMake as in item 8. It reads once,
  and a new call reads again. It leaves out what `x509` cannot parse, and says how many.
  With nothing left it throws `state_conflict` (`not_found`): a list of nobody would look
  like a server that is not believed. It reads no environment variable, because whoever
  sets `SSL_CERT_FILE` would choose whom a program trusts. A path is an argument.
  - **On Windows the list also knows whom the system distrusts:** the store of untrusted
    certificates, the lists in it, and Microsoft's list in the registry.
    `verify_chain_for` and `tls::connect` ask about the server's certificate and each one
    above it. A list that is damaged, or whose kind of hash is unknown, is a failure of
    `system_anchors`: passing it over would believe somebody whom Windows refuses. A span
    of the list's certificates does not carry this.
  - **An authority that the list lacks** is asked of Windows by `tls::connect` and
    `tls::over`, once for each handshake, with requests, AIA and revocation off. It is
    asked when the path fails and nothing is wrong with the server's own certificate: an
    authority of the right name that is expired, or has another key, must not hide the
    good one. What Windows names is believed only as one more root: `x509` checks the
    chain against it again. `verify_chain_for` does not ask, because it reads only its
    arguments.
  - **An authority can have a date** until which a server's certificate must have been
    issued. The list keeps it beside the certificate, and `certificates()` shows only
    those without one, so that who does not know of dates trusts too few and never too
    many. `x509-windows` reads it from Windows' marks, as its README's table says;
    Mozilla's lists have such dates too, and `x509-linux` does not read them.
  - **An authority for some names only** is not in the list. Rules for names beside a root
    would be a second kind of name constraint, and Windows judges it when it is asked.
  - **That authority is not kept.** Keeping it needs a lock or a rule about threads, and a
    rule for when Windows stops trusting it. Without, a program that holds a list from
    before pays 1 to 4 ms again for each connection to such a server; one that lets
    `tls::connect` read the list each time finds it there, since Windows added it.
  - **An authority that only Microsoft's servers have stays unknown.** Asking for it sends
    a request from inside a call that blocks.
- **16. `certificate::dns_names()`** is a range of `std::string_view`.

### Who owns the memory

| | memory | without the heap |
|---|---|---|
| keys, `box`, `hex`, `fingerprint` | inside the object | the same |
| `box::lock(name, content)`, `open(name, box)` | a `std::vector` that the caller gets | `lock(room, name, content)` and `open(room, name, box)`, which return the filled part of `room` |
| `own_certificate` | inside the object, for a name of 64 characters | the same |
| `read_pem`, `system_anchors` | a `certificate_list` on the heap: the certificates and the views into them. It can be moved, and the views stay good | `parse` on DER, as today |
| `verify_chain_for`, `signed_by` | none; they look at the caller's bytes during the call | the same |

The heap is used where a size is the file's or the message's own, once at a time (decision
0205 item 6). These functions are in headers of their own, so a program that includes none
links nothing new.

### Refusals side by side

| | in the program | says |
|---|---|---|
| no random bytes | `box::key::generate(chance)`, `lock` | throws `io_failure`, `entropy_failure` |
| a key file of zeros, or too short | `box::key::from_bytes(kept)` | throws `invalid_argument` |
| too little room | `mine.lock(room, name, content)` | throws `out_of_space` |
| a changed box, another name, another key | `mine.open(name, box)` | an empty `optional`, and not which |
| a call without a signature, or no secret | `hmac<sha256>::verify` | `false` |
| a name of 65 characters | `own_certificate(name, key, chance)` | throws `invalid_argument` |
| a file that is no PEM, or damaged | `read_pem(text)` | `no_certificate`, or `damaged` with the line |
| a machine without a list | `system_anchors()` | throws `state_conflict`, `not_found` |
| a forged, expired or foreign certificate | `verify_chain_for(...)` | `x509::error`, and at which one |
| a text that was not signed | `signed_by(...)` | `not_signed` |
| a certificate for a web server | `signed_by(...)` | `not_for_signing` |
| a key of a kind that is not known, or left out | `signed_by(...)` | `unsupported_key` |
| a source that repeats itself | `box(key, seeded)` | does not compile |

The same three mistakes at each new call:

| | after a move | overlapping bytes | a wrong size |
|---|---|---|---|
| a key | a move copies: both are the key | none are written | `from_bytes` throws `invalid_argument` |
| `box::lock` | a move copies | content anywhere is fine; a name inside the room throws `invalid_argument` | throws `out_of_space`; over 256 GiB `invalid_argument` |
| `box::open` | a move copies | a box anywhere is fine; a name inside the room throws `invalid_argument` | a box under 28 bytes is an empty `optional`; too little room throws `out_of_space` |
| `seal`, `open` of a cipher | a move copies, as today | `false`, nothing written, unless content and result begin together; for `seal`, also over the nonce or the associated data | `false`, nothing written, as today |
| `hmac::verify` | no object | only reads | `false` |
| `from_hex<N>` | no object | returns a copy | an empty `optional` |
| `sign(chance, text)` | a signer's move copies | returns a copy | a text of any size |
| `read_pem` | an empty list | returns a copy | over a limit: `too_large` |
| `system_anchors` | an empty list, so `unknown_issuer` | returns a copy | over a limit it throws `out_of_space` |
| `verify_chain_for` | no object | only reads | none sent: `truncated`; over 8: `too_many_certificates` |
| `signed_by` | no object | only reads | `not_signed` |
| `own_certificate` | a move copies | the object's own | a name over 64 characters throws `invalid_argument` |

A file that cannot be read is the program's to notice, and never a judgment about somebody
else. The target programs have an answer of its own for it.

What comes from somebody else is a value. What says that this machine or this program is
broken throws (decision 0096 item 4). The older functions keep their `expected` until
phase 13j's E9 converts them.

### What each system's list misses

| | read from | misses |
|---|---|---|
| Linux | the first that exists of the five files that Debian, Fedora, openSUSE, RHEL and Alpine use, `/etc/ssl/certs/ca-certificates.crt` first | An authority that Mozilla trusts only for certificates from before a date: the file has no place for that. A small container often has no file. |
| Windows | the user's ROOT store, which shows the machine's too, without what is in Disallowed or is marked as not for servers | Windows loads many authorities only when one is first needed, and this function does not cause that. So a good server can be `unknown_issuer` here and fine in a browser. |
| both | | What was withdrawn. What a company's own proxy or a virus scanner has added is in the list, as the system means it. |

### Not now

| | what it would take | who decides |
|---|---|---|
| password hashing | Argon2id is there since decision 0279, for a file locked with a passphrase. Missing: a stored form of a user's password, with its check | the lead, by a record |
| a box in pieces | a format that notices a missing, moved or repeated piece (the STREAM construction, or a key for each box). No RFC has one, so a record, and somebody outside the project who reads it | the lead for the record, the owner for the reader |
| revocation | CRLs (RFC 5280 6.3) or OCSP, fetched over a network, and an answer to "what if the list cannot be fetched". It changes decision 0046 item 8 | the owner, since each answer refuses good servers or takes bad ones |

## Consequences

The shortest program is now the safe one. The parts below stay for protocols, with their
hazards: a raw cipher keyed with zeros still works, because a protocol derives its keys
and a check there would cost every image. Two components are new, and `random` and `x509`
get a header that depends on the system. `web_host`'s `self_signed` stays: it reissues
when addresses change, and is the Linux lead's.

We revisit item 2 when a program locks more than 2^32 boxes with one key, and item 15 when
Windows' missing authorities turn a real user away.

## Evidence

Item 3 (2026-12-24): `hello_web`'s symbols against 36a483949 grow by 267 bytes on
kvm-x86_64 (AES-GCM's `seal` by 91 and `open` by 38, ChaCha20-Poly1305's by 91 and 47) and
by 292 on qemu-aarch64 (116, 48, 96, 32). The same check in the headers had cost 500 and
596, because `tls` and `quic` got copies. Sealing 64 bytes with AES-128-GCM on the CPU's
instructions takes 1,109.1 instructions in place of 1,080.1 (`tools/perf/insn.py` on
`crypto_bench`, linux-clang). The 29 are the same for a message of any length. The time is
not measured. `crypto_overlap_test` tries every offset, and in the tree no caller passes
what is refused now: `tls` and `quic` work in place behind their header, and tickets and
the Retry tag have buffers of their own.

Item 12 costs `hello_web` 19 bytes on kvm-x86_64 and 12 on qemu-aarch64, all in
`wrap_certificate`. Its host panicked already when it could not sign.

Items 1, 2, 4, 5 and 6 cost a program that does not use them nothing: `hello_web`'s symbols
change by +2 bytes on kvm-x86_64 and by -32 on qemu-aarch64 (against ada343c9d), from
signing with the DRBG, which shares its code with signing from a source. `crypto_ct_test`
finds no branch and no index that depends on a secret in the box, `hmac::verify`, the keys
and hexadecimal, at the preset's level, `-O2`, `-O3`, `-Os` and with 32-bit limbs, with GCC
14 and Clang 20. A comparison that stops early and a digit that decides a branch, put in
for the test, are both found.

Items 9 and 13 cost a program that checks chains through TLS 240 bytes of symbols: the
`https` example, client and server in one, on linux-clang against c4840938c, where 110 are
in `check_issuer`, 57 in `extend` and 43 in `verify`. They are the number of the
certificate that an error is about, which `x509` now finds whether or not it is asked for.
`hello_web` links no path validation (`nm` on an image of kvm-x86_64, 2026-12-24), so it
pays nothing. `own_certificate` adds no code that touches its key: generating, reading and
signing are `crypto`'s, which `crypto_ct_test` checks.
