# 0045: Crypto provider contracts, algorithm set and the security area

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-11; the owner
  has not reviewed it)
- Date: 2026-12-11
- Phase: 10
- Governs: `examples/https/`, `hal/aarch64/`, `hal/x86_64/`, `hal/linux/net-linux/`,
  `hal/windows/net-windows/`, `libraries/net/net-config/`, `libraries/net/tcp/`,
  `libraries/security/crypto/`, `libraries/security/tls-stream/`,
  `libraries/security/tls/`, `libraries/security/x509-crypto/`,
  `libraries/security/x509/`, `platforms/web-host/`, `tools/x509-certs/limbo.py`

## Context
Phase 10 (M4) asks for `crypto`, `x509` and `tls` libraries: established primitives only,
constant-time, CPU acceleration selected at initialization, validation against published
vectors, and TLS 1.3 "behind a crypto-provider interface". `plan/decisions-and-risks.md`
lists "crypto provider contracts" as the decision to close in this phase; the
architecture's open-decision table asks for "independent implementations, constant-time
guarantees, hardware acceleration and external interoperability adapters". M4 is "the M1
application serves TLS 1.3 with the project's own TLS stack, and a plaintext build
contains no TLS code".

Forces:
- Pay-for-use: a server that negotiates only AES-128-GCM with X25519 and an ECDSA P-256
  certificate must not link ChaCha20, P-384, RSA or Ed25519 code.
- The freestanding profiles: no heap, no exceptions, no `__int128` on the 32-bit targets
  (Cortex-M33, RV32), no compiler-rt on UEFI (no 128-bit division).
- Hardware APIs (CPUID, ID registers, `getauxval`) may appear only in `hal/` and
  `platforms/`; intrinsic headers (`immintrin.h`, `arm_neon.h`) are allowed in portable
  libraries (check-deps' `SIMD_HEADERS`).
- RFC 8446 9.1's mandatory set: TLS_AES_128_GCM_SHA256 (MUST),
  TLS_AES_256_GCM_SHA384 and TLS_CHACHA20_POLY1305_SHA256 (SHOULD); secp256r1 (MUST) and
  X25519 (SHOULD) for key exchange; rsa_pkcs1_sha256 in certificates, rsa_pss_rsae_sha256
  and ecdsa_secp256r1_sha256 for CertificateVerify (MUST). Verifying real chains also
  needs P-384 (Let's Encrypt's ECDSA intermediates and ISRG Root X2) and, commonly,
  RSA-2048 to 4096.
- The library areas are fixed in `cmake/registry.json`; adding one takes a decision (as
  0033 did for `media`).

## Alternatives
- A. One crypto library with runtime-registered algorithms (a table of function pointers
  the TLS stack searches by code point). Simple to extend; every algorithm registered is
  linked whether negotiated or not, against pay-for-use. Rejected.
- B. Static providers: algorithms are concrete types satisfying concepts (`hash`,
  `aead`, `key_exchange`, `signer`, `verifier`); a TLS provider is a type naming the
  suites, groups and signature schemes a composition offers, as type lists, and the TLS
  state machines are templates over it. Negotiation dispatches over the listed types with
  a fold (a switch the compiler builds), so only the listed algorithms are linked. An
  external provider (an OpenSSL-backed one for differential tests, a hardware engine
  later) is another type satisfying the same concepts.
- C. B, with a type-erased provider for hosted builds that want run-time configuration.
  Possible later as an adapter over B; not needed for M4.

## Decision
B. Details:

**1. Area.** A seventh area, `security`, holds `crypto`, `x509` and `tls`
(`libraries/security/<name>/`, targets `vtr::crypto`, `vtr::x509`, `vtr::tls`). They are
portable: no OS or hardware API, freestanding-clean, `std::expected`-style errors.

**Algorithms** (established only; each validated against its RFC or NIST vectors and the
Wycheproof sets where they exist):
- **2.** Hashes and KDFs: SHA-256, SHA-384, SHA-512 (FIPS 180-4), HMAC (RFC 2104), HKDF
  (RFC 5869). No SHA-1 or MD5: a certificate signed with either is rejected. For
  passphrases also BLAKE2b and Argon2id ([0279](0279-a-secret-that-a-program-keeps.md)
  item 7).
- **3.** AEADs: AES-128-GCM and AES-256-GCM (FIPS 197, SP 800-38D), ChaCha20-Poly1305
  (RFC 8439).
- **4.** Key exchange: X25519 (RFC 7748), ECDH on P-256 and P-384 (SP 800-56A, uncompressed
  points, on-curve check).
- **5.** Signatures: ECDSA P-256 and P-384 sign and verify (FIPS 186-5; nonces per RFC 6979
  hedged with fresh entropy, RFC 6979 3.6), Ed25519 sign and verify (RFC 8032), RSA
  verify only (PKCS#1 v1.5 and PSS, RFC 8017, moduli 2048 to 4096 bits). RSA signing is
  not provided: the project's servers use ECDSA or Ed25519 keys.
- **6.** A deterministic random bit generator: HMAC-DRBG with SHA-256 (SP 800-90A), seeded and
  reseeded from the platform entropy source (`random::entropy_source`); its config has
  no default seed, so a composition that forgets it fails to compile.

**7. Arithmetic.** One constant-time multiprecision core, templated on the limb type:
64-bit limbs with a 128-bit product where the compiler has `unsigned __int128`, 32-bit
limbs with a 64-bit product elsewhere (Cortex-M, RV32). Montgomery multiplication over a
fixed-size modulus serves the P-256 and P-384 fields and scalars, the 2^255-19 field and
the Ed25519 scalar field, and RSA's public operation (which handles no secret, so it may
be variable-time). A specialized 2^255-19 field may replace the generic one later only
with a benchmark showing it pays.

**8. Constant time.** Code that handles secrets has no secret-dependent branch, memory
index, or variable-time instruction (no division; no data-dependent shift counts on
the targets where they are variable-time). It is checked, not asserted: a ctest target
runs the secret-handling operations under valgrind's memcheck with the secrets marked
undefined (the ctgrind technique, `<valgrind/memcheck.h>` client requests, a
development-tool dependency accepted by this record), so a branch or index on a secret
is reported as a use of an undefined value. Software AES is bitsliced (no tables);
software GHASH multiplies with integer multiplications on spaced bits (no tables).

**9. Acceleration selected at initialization.** `crypto::cpu_features` (AES, carry-less
multiply, SHA-256, SHA-512 flags) is filled by the platform: `hal/x86_64` from CPUID,
`hal/aarch64` from the ID registers. Linux processes use the same functions (amended
2026-12-11, decided by Claude under the delegation): CPUID is unprivileged, and Linux
emulates EL0 reads of the AArch64 ID registers, so no `hal/linux/` component and no
`getauxval` is needed; the tests compare the probes with `__builtin_cpu_supports` and
`getauxval(AT_HWCAP)`. A program over `net::network` does not choose (amended 2026-12-29):
its network says it, `net.crypto_features()`, and what sets up TLS asks there. The
networks of Linux and Windows are of the kind `hosted`, which may not depend on
`hal/x86_64`, so they ask as a process does (`<cpuid.h>`, `getauxval`); `net::machine`
passes on what its card says, from `hal/x86_64`. The question makes a virtual machine
leave its processor, so the first call asks and the network keeps the answer: who asks for
each connection pays a load. `cpu_features` has only the AES
and carry-less multiply flags until a SHA path exists. A provider is constructed with it
and picks an implementation once per key setup (AES-NI with PCLMULQDQ, ARMv8 AES with
PMULL, or the bitsliced fallback); the per-record path carries one predictable branch.
When the build's target guarantees an instruction set
(`__AES__ && __PCLMUL__ && __SSSE3__`, or `__ARM_FEATURE_AES`), the fallback is not
compiled, and the key holds no bitsliced round keys (`VTR_CRYPTO_AES_GUARANTEED`;
implemented for review P10C-8, checked by `crypto_footprint_aes_guaranteed`). Accelerated
functions are compiled with `__attribute__((target(...)))`, so the baseline build contains
them.

**Contracts** (concepts in `vtr/crypto/concepts.hpp`; each algorithm has a contract test
suite run against the vtr implementation and, in tests, the OpenSSL-backed adapter):
- **10.** `hash`: `block_size`, `digest_size`, `update(span)`, `finish() -> std::array`; copyable
  (TLS forks the transcript hash).
- **11.** `aead`: `key_size`, `nonce_size` (12), `tag_size` (16); `seal(nonce, aad, in, out)`
  and `open(...) -> bool`, in place allowed; `open` writes no plaintext on a failed tag
  (it decrypts only after the tag has been checked, or wipes the output).
- **12.** `key_exchange`: `generate(drbg&) -> key_share`, `public_key()`, `agree(peer) ->
  expected<shared_secret>` rejecting invalid points and the all-zero X25519 output.
- **13.** `verifier`: `verify(public_key, message, signature) -> bool` per signature scheme.
- **14.** `signer`: `sign(drbg&, message) -> signature`.
- **15.** Secrets live in types whose destructors wipe them (`crypto::secret<N>`); comparisons of
  tags and MACs are constant-time (`crypto::equal`).

**16. TLS provider.** `tls::provider<Suites, Groups, Schemes>`: three type lists. The TLS
library ships `tls::default_provider` (all of the above) and compositions name smaller
ones. The certificate store and the server's key are separate, also static.

**17. TLS scope for M4.** TLS 1.3 only (RFC 8446): client and server, HelloRetryRequest,
ALPN (RFC 7301), SNI (RFC 6066), PSK resumption with tickets (psk_dhe_ke; tickets sealed
with an AEAD key drawn from entropy, rotated), KeyUpdate, close_notify, record padding
accepted. Not in M4: 0-RTT early data (replay risk; the server rejects it and the client
does not send it), client certificates (the server does not request them), TLS 1.2,
compression, and post-quantum hybrid groups (revisit when ML-KEM's TLS code points are
final and a dev-machine reference exists).

**18. External adapter.** An OpenSSL-backed provider exists only in tests (differential
tests against the vtr implementations, and interoperability through `openssl s_client`,
`s_server` and curl). It is a third-party development tool, accepted by this record; no
library links it.

**19. Review.** The libraries' READMEs say "not reviewed for production use". Phase 10's
adversarial review covers them; a production claim needs an independent human review,
which is the owner's to commission.

## Consequences
- A composition pays only for what its provider lists; the footprint check for M4
  compares a plaintext build (no `tls`, no `crypto` symbols) with the HTTPS one.
- The generic Montgomery core is slower than specialized curve code (expected two to
  three times for X25519); handshakes are not the M4 bottleneck, and the benchmark
  records the gap against OpenSSL so a later specialization has a baseline.
- The constrained profiles (Cortex-M, RV32) compile the same code with 32-bit limbs;
  they have no entropy source on QEMU, so they cannot construct a DRBG there until a
  TRNG driver exists (the RP2350's TRNG, against its register model, phase 13b).
- Revisit if the type-list provider costs too much compile time, or if an owner wants
  run-time configuration (alternative C).

## Amendment: public-key details (2026-12-11, decided by Claude under the delegation)

Settled while implementing the public-key half; the owner has not reviewed them.
- **Fallible contracts.** `key_exchange::generate` returns `expected<K, error>` and
  `signer::sign` returns `expected<signature, error>`: the DRBG reseeds from the entropy
  source, which can fail. The DRBG is the concrete `crypto::hmac_drbg` (over a
  `random::entropy_ref`), not a template parameter, so the contracts name one type.
- **ECDSA's wire form is DER.** `verify` and `sign` use the X9.62 Ecdsa-Sig-Value TLS and
  X.509 carry, decoded strictly; `verify_raw` and `sign_raw` take IEEE P1363 r || s;
  `verify_digest` takes a digest of any hash for certificates.
- **Ed25519 verifies with the cofactorless equation**, by comparing the encoding of
  [S]B - [k]A with R (RFC 8032 5.1.7 permits it; ref10, libsodium and Go do the same).
  Which public keys are refused: the amendment of 2026-12-24 below.
- **RSA keys:** odd moduli of 2048 to 4096 bits, odd public exponents from 3 to 2^64 - 1;
  a PKCS#1 v1.5 DigestInfo without the NULL parameters is refused (Wycheproof
  "acceptable").
- **Private keys** are drawn by rejection sampling (FIPS 186-5 A.2.2), the in-range
  verdict declassified; the loops are bounded (64 tries, then `retries_exhausted`).
- **HMAC_DRBG** takes its nonce from the entropy source (48 bytes at instantiation),
  reseeds after 2^32 requests by default, and offers prediction resistance as a flag.

## Amendment: a table of P-256's generator (2026-12-23, decided by Claude under the delegation)

Only the multiplication of P-256's generator by a secret scalar changes (key generation,
ECDSA signing; phase 12k item 6); the owner has not reviewed it. The generic Montgomery
core with complete formulas, slower than code for one curve, stays.
- **A signed comb:** two rows of four teeth over 16 affine points, 1,024 bytes that the
  compiler computes. From operation costs measured on the PC's Ryzen 9 5950X: 1,024 bytes
  about 58 us a multiplication, 2,048 about 48, 4,096 about 40, no table 199.
- **Constant time as before:** a lookup reads its row's whole table under masks, the sign
  is a masked choice, and no digit is zero, so no case is exceptional.
- **Apart from public data:** verification keeps the general multiplication, and a program
  that only verifies links no table. P-384 has none.
- **Wiped as well now:** the MACs a nonce comes from, a nonce's inverse, the copies of the
  DRBG's output, and the projective result of every secret multiplication with its z and
  1/z (P-256, P-384, X25519, Ed25519): z of k G tells bits of k (Naccache, Smart and
  Stern, "Projective coordinates leak", 2004), and a few bits of many nonces give the key.
  What the last addition leaves in its working space is covered by one of public points.

## Amendment (auto-accepted, 2026-12-24): Ed25519 public keys of small order are refused

Decided by Claude under the delegation; the owner has not reviewed it. `ed25519::verify`
refuses a public key A that is one of the eight points whose order divides the cofactor,
which RFC 8032 5.1.7 allows.
- **Why:** [k]A then takes at most eight values, so R of small order with S = 0, which
  needs no key, verifies whenever R = -[k]A. A key of 32 zero bytes, one that was never
  filled in, is such a point: 83 of 400 messages verified under it, and a certificate
  chain to an anchor with that key did.
- **How:** x of [4]A is zero, two doublings after decoding: only the identity and the
  point of order 2 have x = 0, so this holds exactly when [8]A is the identity. No list of
  encodings that could miss one; decoding already refuses the non-canonical ones.
- **A small-order R is still accepted.** Under any other key the equation then needs
  S from the private key; only its holder can make one, and S tells that key.
- **A mixed-order A is still accepted.** Signing under it needs the discrete logarithm of
  its large part. Its holder can make signatures that a cofactored verifier judges
  differently, which only a protocol of many verifiers has to exclude.
- **Others** (their sources, read 2026-12-24): libsodium's `crypto_sign_verify_detached`
  refuses a small-order A and a small-order R; Go's `crypto/ed25519`, OpenSSL's
  `ossl_ed25519_verify` and BoringSSL's `ED25519_verify` check neither.
- **The alternative** was to accept such keys, as RFC 8032, Go and OpenSSL do, and to name
  the hazard in the README only. No honest signer has such a key, so refusing costs no
  valid signature; Wycheproof's 8 cases under one are "acceptable", none is "valid" (its
  21 cases under a mixed-order key stay accepted).

## Evidence
- RFC 8446 section 9.1 (mandatory-to-implement), read 2026-12-11.
- Host (2026-12-11): AES-NI, PCLMULQDQ, AVX2, BMI2; no SHA-NI. OpenSSL 3.0.13, curl 8.5.0,
  Python `cryptography` 41.0.7 available for interop and vector generation.
- `tools/check-deps/check_deps.py` `SIMD_HEADERS` allows `immintrin.h` and `arm_neon.h`
  in portable libraries; CPUID and ID-register reads are inline assembly, hence `hal/`.
