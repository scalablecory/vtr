# 0242: The security libraries leave no dangerous choice to a program

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (batch 6)
- Governs: none cited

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
owner has not asked for them. The target programs are written out in full, before the
library: `crypto_target.cpp`, `crypto_update_target.cpp`, `x509_target.cpp`,
`x509_crypto_target.cpp`, `x509_crypto_server_target.cpp` and
`x509_crypto_device_target.cpp`, in the components' `examples/`.

Bounds: the calls of `tls`, `quic` and `web` stay as they are, and `hello_web` does not
grow. It links the ciphers, the DRBG, the P-256 signer, `x509::parse` and `issue`, and no
path validation, so what changes in `verify_chain` is measured on a TLS client as well.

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
  group, and `view()` gives the bytes to keep. It is erased when it goes.
  `ed25519::signer(key)` and `ecdsa...::signer(key)` cannot fail. `secret<N>` stays, for
  protocols.
- **2. `crypto::box`** is ChaCha20-Poly1305 with a fresh nonce from the source in front:
  nonce, content, tag, 28 bytes more than the content, which other libraries can open.
  `box(key, chance).lock(name, content)` and `open(name, box)`. The name is authenticated
  and not in the box. One key is good for 2^32 boxes: two equal nonces are then as likely
  as one in 2^33. A box cannot count over restarts, so the header and the guide say so.
- **3. Overlap.** The box takes content from anywhere, inside the room for the result too:
  it moves it first. A name inside the room is refused. The ciphers' own `seal` and `open`
  get a check in the header that answers `false`, with nothing written, for content that
  overlaps the result and does not begin with it. Where both pointers are visibly the
  same, as in `tls`'s records, a compiler can leave it out. If `hello_web` still grows by
  a byte, `seal` stays as it is, its comment and the guide say what it does, and the Linux
  lead gets the number and decides.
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
- **7. One name for the system's source:** `random::system_source`, in
  `<vtr/random/system.hpp>`. `random-linux` and `random-windows` each have that header,
  and a program names `random-system` in CMake, which is the one for the system it is
  built for. A board has no such header, and its program names the board's own source.

### `x509` and `x509-crypto`

- **8. `verify_server(host, sent, trusted, now)`** in `x509-crypto`: is this chain good,
  for this name, now. `now` is `std::chrono::sys_seconds`, so milliseconds do not compile.
  The refusal says why and at which certificate. The algorithms are a template argument,
  all by default. It does not ask whether a certificate was withdrawn, and its comment says
  so.
- **9. `signed_by(certificate, text, signature)`** has one algorithm for each kind of key:
  ECDSA with SHA-256 for P-256 and with SHA-384 for P-384, Ed25519, and RSA PKCS #1 v1.5
  with SHA-256, which `openssl dgst -sha256 -sign` writes. TLS 1.3 does not sign with the
  last one, so a server's RSA signature cannot be shown as one under a text. A certificate
  with a keyUsage must allow digitalSignature or nonRepudiation. One with an extKeyUsage
  must allow any purpose, because otherwise it is for something else (RFC 5280 4.2.1.12).
  The refusal tells "not signed" from "this certificate is not for that". It says nothing
  about who the holder is, or whether the certificate is still good.
- **10. `own_certificate(name, key, chance)`** is a device's certificate in one call, with
  the profile of `x509::issue`. `fingerprint(der)` gives the text that browsers show.
- **11. A signer can say no.** `issue` takes a `sign` that returns an `optional` or an
  `expected`, and throws `invalid_argument` when it is empty. What `sign` throws passes,
  as today, so item 6 needs nothing more. A plain signature of no bytes, which is written
  into the certificate today, is refused the same way, under item 3's condition: not at
  the price of a byte in `hello_web`.
- **12. `verify_chain` takes a `const` verifier.**
- **13. `x509::read_pem(text)`** gives a `certificate_list`, which has its own copy. It
  reads the blocks marked CERTIFICATE (RFC 7468), ignores text around them, and passes
  over others, a private key among them, without decoding them. Limits: 4 MiB of text and
  1,024 certificates. A damaged certificate refuses the whole file, with its line. It is
  fuzzed from its first commit.
- **14. `x509::system_anchors()`** in `<vtr/x509/system_anchors.hpp>`, by two components,
  `x509-linux` and `x509-windows`, and `x509-system` in CMake as in item 7. It reads once,
  and a new call reads again. It leaves out what `x509` cannot parse, and says how many.
  With nothing left it throws `state_conflict` (`not_found`): a list of nobody would look
  like a server that is not believed. It reads no environment variable, because whoever
  sets `SSL_CERT_FILE` would choose whom a program trusts. A path is an argument.
- **15. `certificate::dns_names()`** is a range of `std::string_view`.

### Who owns the memory

| | memory | without the heap |
|---|---|---|
| keys, `box`, `hex`, `fingerprint` | inside the object | the same |
| `box::lock(name, content)`, `open(name, box)` | a `std::vector` that the caller gets | `lock(room, name, content)` and `open(room, name, box)`, which return the filled part of `room` |
| `own_certificate` | inside the object, for a name of 64 characters | the same |
| `read_pem`, `system_anchors` | a `certificate_list` on the heap: the certificates and the views into them. It can be moved, and the views stay good | `parse` on DER, as today |
| `verify_server`, `signed_by` | none; they look at the caller's bytes during the call | the same |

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
| a forged, expired or foreign certificate | `verify_server(...)` | `x509::error`, and at which one |
| a text that was not signed | `signed_by(...)` | `not_signed` |
| a certificate for a web server | `signed_by(...)` | `not_for_signing` |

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
| password hashing | Argon2id (RFC 9106) and BLAKE2b (RFC 7693) with their vectors, memory of the caller's, advice on its cost for small machines, and an addition to decision 0045's set | the lead, by a record |
| a box in pieces | a format that notices a missing, moved or repeated piece (the STREAM construction, or a key for each box). No RFC has one, so a record, and somebody outside the project who reads it | the lead for the record, the owner for the reader |
| revocation | CRLs (RFC 5280 6.3) or OCSP, fetched over a network, and an answer to "what if the list cannot be fetched". It changes decision 0046 item 8 | the owner, since each answer refuses good servers or takes bad ones |

## Consequences

The shortest program is now the safe one. The parts below stay for protocols, with their
hazards: a raw cipher keyed with zeros still works, because a protocol derives its keys
and a check there would cost every image. Two components are new, and `random` and `x509`
get a header that depends on the system. `web_host`'s `self_signed` stays: it reissues
when addresses change, and is the Linux lead's.

We revisit item 2 when a program locks more than 2^32 boxes with one key, and item 14 when
Windows' missing authorities turn a real user away.

## Evidence

Nothing is built and nothing measured yet. The numbers go here: `hello_web` on kvm-x86_64
and qemu-aarch64 for items 3, 5 and 11, a TLS client for items 8 and 12, and the
constant-time check for the box, `hmac::verify`, the keys and hexadecimal. That
`hello_web` links no path validation is from `nm` on an image of kvm-x86_64 (2026-12-24).
