# crypto

Status: experimental (0.1.0). Not reviewed for production use. Decision 0045.

Names: target `vtr::crypto`, include `<vtr/crypto/...>`, namespace `vtr::crypto`.

Established cryptographic primitives, written from the standards, for the project's TLS
stack and anything else that needs them, and calls on top of them that leave a program no
dangerous choice (decision 0242). Portable (no OS or hardware API) and freestanding. No
outsider has examined it, and it has no FIPS validation. [USAGE.md](USAGE.md) says for
whom it is, and shows it in use.

Each public header opens with its contract and standard; `## Files` says which holds
what. The entry points:

- For programs: `box` (content locked under a key and a name, with its nonce inside),
  `passphrase_box` (the same under words that a person knows), `keep_password` and
  `check_password` (the line that a server keeps for a user, and the check at a login),
  `hmac<H>::verify`, the private keys `box::key`, `ed25519::key`,
  `ecdsa_p256_sha256::key` and `ecdsa_p384_sha384::key`, `hex` and `from_hex`, and
  `base64url` for a token. They take
  text or bytes, and their randomness from a `random::entropy_source`.
- Hashes, MACs and KDFs: `sha256`, `sha384`, `sha512`, `blake2b<N>`, `hmac<H>`,
  `hkdf_extract<H>`, `hkdf_expand<H>`; `argon2id`, for a key from words; `pbkdf2<H>`, for
  protocols that name it.
- AEADs: `chacha20_poly1305`, `aes128_gcm`, `aes256_gcm` (the accelerated path chosen
  from a `cpu_features` the platform fills; the library never probes the CPU).
- Randomness: `hmac_drbg`, instantiated from the platform's `random::entropy_ref` (no
  default: forgetting it does not compile).
- Key exchange: `x25519`, `ecdh_p256`, `ecdh_p384`.
- Signatures: `ecdsa_p256_sha256`, `ecdsa_p384_sha384`, `ed25519` (sign and verify);
  `rsa_pkcs1_*` and `rsa_pss_*` (verify only).
- The contracts the TLS stack is written against: `vtr/crypto/concepts.hpp`.

Examples: `examples/crypto_first.cpp` (a file's SHA-256), `examples/crypto_webhook.cpp`
(whether GitHub made a call), `examples/crypto_backup.cpp` (a file locked and opened),
`examples/crypto_update.cpp` (a signed program for a device).

The public-key code is one multiprecision core (`detail/mp.hpp`: fixed-size integers,
Montgomery multiplication, constant-time selection), templated on the limb: 64-bit limbs
with 128-bit products where the compiler has `unsigned __int128`, 32-bit limbs elsewhere
(Cortex-M, RV32). Curves (`detail/weierstrass.hpp`, `detail/curve25519.hpp`) and RSA
(`detail/rsa.hpp`) are templates over it; each algorithm is its own translation unit, so a
composition links only what it names (`crypto_footprint_tls_minimal`).

Untrusted input: AEAD records and their associated data (from the wire, through TLS), a `box` from a disk and hexadecimal digits, fuzzed by `crypto_aead_fuzz` (forgeries refused with nothing written, round trips); signatures, public keys, key shares and RSA moduli and exponents (from certificates and handshakes), fuzzed by `crypto_verify_fuzz` (no forgery under fixed keys, round trips, anything without a crash under keys from the input); a file locked with a passphrase, and the cost that it asks for, fuzzed by `crypto_passphrase_fuzz` (nothing opens, nothing over the bound is tried, round trips); the line kept for a user's password, fuzzed by `crypto_password_fuzz` (refused, or exactly the line of its cost, salt and result)
Footprint gate: `crypto_footprint`

## Files

Public headers (`include/vtr/crypto/`):

- `include/vtr/crypto/box.hpp`: `box`, content locked under a key and a name.
- `include/vtr/crypto/passphrase_box.hpp`: `passphrase_box`, a file locked with a
  passphrase, and `passphrase_refusal`, why one stays shut.
- `include/vtr/crypto/password.hpp`: `keep_password`, the line that is kept for a user's
  password, `check_password`, and both without their slow part (`password_making`,
  `password_checking`).
- `include/vtr/crypto/key.hpp`: `basic_key`, a private key that is never empty, under each
  scheme's `key`.
- `include/vtr/crypto/input.hpp`: `input`, text or bytes as a parameter, and `as_text`.
- `include/vtr/crypto/base64.hpp`: `base64url`, for a token, written in the same way.
- `include/vtr/crypto/hex.hpp`: `hex` and `from_hex<N>`, without a branch or an index that
  depends on a digit.
- `include/vtr/crypto/concepts.hpp`: the `hash`, `aead`, `key_exchange`, `verifier` and
  `signer` concepts the TLS stack and the MAC and KDF templates are written against.
- `include/vtr/crypto/cpu_features.hpp`: `cpu_features`, the instructions the platform
  reports; the default selects the portable code.
- `include/vtr/crypto/error.hpp`: `error`, why a public-key operation, a source of chance
  or the DRBG failed, and `describe`, its text.
- `include/vtr/crypto/bytes.hpp`: big- and little-endian loads and stores, `wipe` and
  `assign_secret` (which wipes what it assigned from), constant-time `equal`.
- `include/vtr/crypto/secret.hpp`: `secret<N>`, a copyable fixed-size secret wiped on
  destruction.
- `include/vtr/crypto/sha2.hpp`: `sha256`, `sha384`, `sha512` (incremental, state wiped).
- `include/vtr/crypto/blake2b.hpp`: `blake2b<N>`, a hash of 1 to 64 bytes, and a MAC when
  it is made with a key.
- `include/vtr/crypto/argon2.hpp`: `argon2id`, a key from a passphrase in the caller's
  memory; `argon2id_start` and `argon2id_run`, the same in steps; and `argon2_cost`, what
  one costs, with three named ones.
- `include/vtr/crypto/hmac.hpp`: `hmac<H>` over any hash with its `verify`, `hkdf_extract`
  and `hkdf_expand`.
- `include/vtr/crypto/pbkdf2.hpp`: `pbkdf2<H>`, and `pbkdf2_block<H>`, one block of it in
  steps.
- `include/vtr/crypto/hmac_drbg.hpp`: `hmac_drbg` (SHA-256, SP 800-90A) and its config,
  seeded from a `random::entropy_source`.
- `include/vtr/crypto/aes_gcm.hpp`: `aes128_gcm` and `aes256_gcm`, the implementation
  chosen when the key is set from `cpu_features`.
- `include/vtr/crypto/chacha20_poly1305.hpp`: `chacha20_xor`, `chacha20_block`,
  `poly1305` and the `chacha20_poly1305` AEAD.
- `include/vtr/crypto/x25519.hpp`: `x25519_function` and the `x25519` key-exchange share.
- `include/vtr/crypto/ecdh.hpp`: `ecdh_p256` and `ecdh_p384` key-exchange shares, with
  full validation of the peer's point.
- `include/vtr/crypto/ecdsa.hpp`: `ecdsa_p256_sha256` and `ecdsa_p384_sha384`, sign and
  verify with DER signatures.
- `include/vtr/crypto/ed25519.hpp`: `ed25519` sign and strict verify (RFC 8032 pure).
- `include/vtr/crypto/rsa.hpp`: `rsa_public_key` and the PKCS#1 v1.5 and PSS verifiers for
  SHA-256, SHA-384 and SHA-512 (verification only).

Internals (`include/vtr/crypto/detail/`):

- `include/vtr/crypto/detail/mp.hpp`: the constant-time multiprecision core: fixed-size
  limb arrays and Montgomery arithmetic, under every public-key algorithm.
- `include/vtr/crypto/detail/weierstrass.hpp`: P-256 and P-384 parameters and
  `weierstrass<C, L>`, projective points with complete addition formulas.
- `include/vtr/crypto/detail/generator_comb.hpp`: P-256's generator times a secret scalar,
  for key generation and signing: a table of 1,024 bytes made by the compiler.
- `include/vtr/crypto/detail/curve25519.hpp`: the 2^255 - 19 field, the X25519 ladder, the
  edwards25519 group, point encoding and the scalar field modulo L.
- `include/vtr/crypto/detail/ec.hpp`: key generation, ECDH, ECDSA with hedged RFC 6979
  nonces, and the DER codec for ECDSA signatures.
- `include/vtr/crypto/detail/ed25519.hpp`: Ed25519 key expansion, signing and verification
  over `curve25519<L>`.
- `include/vtr/crypto/detail/rsa.hpp`: RSAVP1, EMSA-PKCS1-v1_5 by re-encoding and
  EMSA-PSS-VERIFY with MGF1 (public data, variable time).
- `include/vtr/crypto/detail/aes.hpp`: the GHASH state's type and the declarations of the
  x86 and ARM accelerated AES-GCM paths.
- `include/vtr/crypto/detail/declassify.hpp`: `declassify` and `declassify_bytes`, the
  public-decision markers the constant-time test hooks.
- `include/vtr/crypto/detail/ecdh_impl.hpp`: the member definitions of `ecdh`, included
  by one source file per curve.
- `include/vtr/crypto/detail/ecdsa_impl.hpp`: the member definitions of `ecdsa`, included
  by one source file per scheme.

Sources (`src/`; one translation unit per algorithm, so a composition links only what it
names):

- `src/sha2.cpp`: SHA-2 compression and padding, with the round constants.
- `src/blake2b.cpp`: BLAKE2b's compression function and blocks.
- `src/argon2.cpp`: Argon2id over them, one lane after the other.
- `src/hmac_drbg.cpp`: the DRBG's instantiate, reseed and generate.
- `src/aes_gcm.cpp`: bitsliced portable AES, the shared key schedule, GCM seal and open,
  and the dispatch to the accelerated paths.
- `src/aes_x86.cpp`: AES-GCM with AES-NI and PCLMULQDQ (target attributes).
- `src/aes_arm.cpp`: AES-GCM with the ARMv8 AES and PMULL instructions (target
  attributes).
- `src/chacha20_poly1305.cpp`: ChaCha20, Poly1305 (26-bit limbs) and the AEAD.
- `src/x25519.cpp`: X25519 over `detail/curve25519.hpp`.
- `src/ed25519.cpp`: Ed25519 over `detail/curve25519.hpp` and `detail/ed25519.hpp`.
- `src/ecdh_p256.cpp`, `src/ecdh_p384.cpp`: ECDH on one curve each (instantiate
  `detail/ecdh_impl.hpp`).
- `src/ecdsa_p256.cpp`, `src/ecdsa_p384.cpp`: ECDSA on one curve each (instantiate
  `detail/ecdsa_impl.hpp`).
- `src/rsa_pkcs1.cpp`, `src/rsa_pss.cpp`: the two RSA verification schemes over
  `detail/rsa.hpp`.
- `src/box.cpp`: the forms of `box` that work in the caller's buffer.
- `src/passphrase_box.cpp`: the header of a locked file, its key, and `lock` in the
  caller's buffer.
- `src/password.cpp`: the line of a kept password, written, read and compared.

## Ownership, cancellation, allocation

Nothing blocks, except a source of chance that does. Nothing allocates but the forms of
`box` and `passphrase_box` that return a `std::vector`, one allocation each, and
Argon2id's memory in the forms of `passphrase_box`, `keep_password` and `check_password`
that are given none: as much as the cost says, for that one call, wiped and given back.
The others work in the caller's buffer. A `box` refers to its source, which must outlive
it. Hash and HMAC objects hold their state inline (SHA-256 112 bytes, SHA-512 216 bytes,
an HMAC twice its hash) and wipe it in their destructors; the compression functions wipe
their message schedules. Digests are returned by value as `std::array`; a caller that
treats one as a secret (an HKDF PRK) wipes it. An AES-GCM key object is 1,232 bytes on
x86-64 (the round keys in both byte and bitsliced form, and H); it wipes them in its
destructor.

Private keys and shared secrets are `secret<N>` (wiped on destruction); key-share and
signer objects own theirs. Public-key operations work on the stack: a P-384 scalar
multiplication keeps a 16-point table (2.3 KB with 64-bit limbs), RSA verification about
5 KB (the 4096-bit modulus, its Montgomery constants and the encoded message). The DRBG
holds 64 bytes of state, wiped in its destructor; it is movable, not copyable. A private
key type copies when it is moved, so that none is left empty.

### Errors

What throws is new with decision 0242, and only what makes a key or draws from a source:

- `generate(chance)` of a key, `box::lock` and an ECDSA `sign(chance, message)`:
  `io_failure` with `error::entropy_failure` when the source says no, and with
  `error::retries_exhausted` when it gives what is no key 8 times.
- `from_bytes` of a key: `invalid_argument` with `error::invalid_private_key`.
- `box::lock` and `box::open` in a buffer: `out_of_space` when it is too small,
  `invalid_argument` when the name lies where the result goes; `lock` also for content
  over 256 GiB. The forms that return a vector let std::bad_alloc through.
- `argon2id`: `invalid_argument` for a cost, a salt or a result that RFC 9106 does not
  allow, `out_of_space` when the memory is too small. `blake2b` with an empty key or a too
  long one: `invalid_argument`.
- `passphrase_box::make`: `invalid_argument` (`error::empty_passphrase`,
  `error::cost_too_low`, or for a cost that Argon2id does not allow), and as `box`. `open`
  in a buffer: `out_of_space` and `invalid_argument` as `box::open`, before its work. The
  forms without a buffer let std::bad_alloc through; the cost is never made smaller for
  it. Why a file does not open is a value, `passphrase_refusal`.
- `keep_password`: as `passphrase_box::make`, and `error::cost_too_high` for a cost whose
  lines `check_password` would refuse. `check_password`: `malformed_data` for a
  text that is no kept password (`error::not_a_kept_password`) or asks for too much
  (`error::kept_too_costly`), `invalid_argument` for a cost, `out_of_space` or
  std::bad_alloc for the memory, all before its work. A wrong password is a value.

After a throw nothing was made: the buffer is as it was, and the object can be used again.
Whether something is genuine is a value, `false` or nothing, because a stranger decides
how often it is asked. The older functions, which draw from `hmac_drbg`, return their
failures as `std::expected`. All others are `noexcept`.

## Limits and frames

- Message lengths are counted in bytes in 64 bits: up to 2^61 - 1 bytes (the bit length
  must fit 64 bits for SHA-256; SHA-512's 128-bit field is written from the same count).
- `hkdf_expand` refuses more than 255 hash lengths of output (RFC 5869), leaving `out`
  untouched.
- `hmac_drbg::generate` gives at most 65,536 bytes per call (2^19 bits, SP 800-90A table
  2), refusing more with `out` untouched; `reseed_interval` is clamped to [1, 2^48] (the
  default 2^32). A source failure fails instantiate, reseed, and a generate that needs a
  reseed, leaving the state untouched; the next call tries the source again. A
  moved-from generator is dead: its generate and reseed return false and
  `reseed_counter()` is 0 (assigning a live generator to it revives it).
- RSA: moduli of 2048 to 4096 bits, odd public exponents from 3 to 2^64 - 1, signatures
  exactly the modulus length; a PSS salt length above emLen - hLen - 2 is refused before
  any sum that could wrap. ECDSA DER signatures use short-form lengths only (they are
  below 128 bytes for both curves).
- Rejection loops (private keys, RFC 6979 candidates) are bounded at 64 tries; each retry
  has probability below 2^-32, so reaching the bound reports `retries_exhausted`.
- One `box::key` is good for 2^32 boxes: the chance that two of them had the same nonce is
  then 2^-33. Nothing counts them.
- `passphrase_box::open` allows what `argon2_cost::few_seconds()` asks for, in up to 64
  lanes, unless it is told another bound: 1 GiB, and 4 GiB gone through in all. `make`
  takes less than 7 MiB, or than 35 MiB gone through, only as a `weak_cost`.
- A kept password is a line of up to 118 characters (`kept_password::most_size`), with 16
  bytes of salt and 32 of result. `check_password` reads others' lines too: Argon2id
  version 19, 8 to 64 bytes of salt, 16 to 64 of result in steps of 8, and the bounds of
  `passphrase_box::open`.
- No coroutines.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- **A nonce must never repeat under one AEAD key.** `aes_gcm` and `chacha20_poly1305`
  are stateless and copyable, so nothing in the API can stop a repeat: under AES-GCM it
  reveals the GHASH key and allows forgeries under that key, under ChaCha20-Poly1305 the
  message's one-time Poly1305 key, and under both the XOR of the two plaintexts. The
  caller derives nonces so they cannot repeat (TLS 1.3 XORs the record sequence number
  into the per-key IV, RFC 8446 5.3). Review P10C-9. `box` draws its own from the source
  that it is given.
- **A box does not say how old it is, and its key does not count.** Whoever can write to
  the disk can put last year's box in the place of today's. Two boxes with one nonce, from
  a source that repeats itself after a restart or in a copy of a virtual machine, give
  both contents away. A source that says so about itself does not compile;
  `random::entropy_ref` and `hmac_drbg` hide what is behind them.
- The SHA-2 code is portable scalar code with no secret-dependent branches or indices;
  there is no SHA-NI or ARMv8 SHA path.
- The portable AES is bitsliced (four blocks at a time, the S-box computed as an inversion
  in GF(2^8)) and the portable GHASH multiplies with integer products of operands with
  every fourth bit kept, so neither indexes a table by a secret. Both are slower than the
  accelerated paths; a target with neither instruction set pays that (`tls_bench` seals 16
  KiB records with the portable AES-GCM; its numbers, once taken, go in tls's
  `## Benchmarks`). A target that guarantees the instructions (`-maes -mpclmul -mssse3` or
  a -march with them; `__ARM_FEATURE_AES`) compiles neither, and its keys carry no
  bitsliced round keys (272 bytes instead of 1,232). Integer multiplication is assumed
  constant-time; that holds on x86-64 and the Cortex-A cores but not on some small cores
  (Cortex-M0's optional 32-cycle multiplier), where the constrained profile should prefer
  ChaCha20-Poly1305.
- The public-key arithmetic leans on the same assumption: the Montgomery core multiplies
  secret limbs. On a core whose multiplier takes data-dependent time (Cortex-M3's UMULL
  terminates early on small operands) X25519, ECDH and signing leak through timing, and so
  may Poly1305 and the portable GHASH, which multiply by a secret too.
  Whether the Cortex-M33's and the Hazard3's (a configuration option) multipliers are
  fixed-latency is not verified here.
- Constant time is checked by memcheck on x86-64 builds only: `crypto_ct_test` at the
  preset's level (gcc -Og in linux-gcc, clang -O2 in linux-clang), and
  `crypto_ct_test_O2`, `crypto_ct_test_O3`, `crypto_ct_test_Os` and
  `crypto_ct_test_limb32` (32-bit limbs, the Cortex-M and RV32 arithmetic, at -O3) with
  each preset's compiler (review P10C-7).
  The AArch64, Cortex-M33 and RV32 machine code is not checked (valgrind does not run
  there), nor are variable-time instructions, which memcheck cannot see.
- The accelerated AES-GCM paths wipe their key stream and the powers of H they make, and
  read the round keys from the key object (`crypto_aes_gcm_test` searches the stack after
  a seal and an open). The compiler may still spill a register: the search is evidence for
  GCC 14 at -Og and Clang 20 at -O2, the builds that run it, and no guarantee.
- What is wiped: private keys, nonces and what they are made from, a nonce's inverse,
  shared secrets, the DRBG's state and output, SHA-2's message schedules, and the
  projective result of every secret multiplication with its z and 1/z: z tells bits of the
  scalar (Naccache, Smart and Stern, 2004), and a few bits of many nonces give the key.
  The table entry a multiplication's last digit chose is wiped too, and its negative.
- `crypto_signing_test` searches the stack for these after a P-256 signature and
  agreement, an X25519 agreement, an Ed25519 signature and their parts, with 64-bit limbs
  and one key each, on linux-gcc, linux-clang and linux-aarch64: evidence for those
  builds, no guarantee. It does not search for P-384's secrets (the same templates), for
  the points and field elements inside a multiplication before the last step, for single
  words such as the last digit, or for registers. A stack that outlives its secrets should
  still be cleared by the caller.
- Ed25519 verification is cofactorless and refuses public keys of small order, zeros
  included, which RFC 8032 allows. It accepts public keys of mixed order: a signer who
  chooses such a key can make signatures that cofactored verifiers judge differently.
  Protocols that need every implementation to agree (consensus) need more than this
  verifier.
- The generic Montgomery field is slower than specialized curve code (decision 0045
  expects two to three times for X25519); the numbers are pending, as below.
- **The time of a "no" is only nearly the same.** `check_password` does the same work for
  a wrong password, for a name that nobody has and for a line of a lower cost than
  today's. Small memory is a little faster than the same work in large, and new memory
  much slower than memory that was used before. A line that was kept with more memory or
  at a higher cost than today's takes longer: do not lower either while such lines are
  there. A line that is damaged is refused at once.
- **A line that was cut may look whole.** Without its last 11 characters it reads as one
  with a shorter result, and every password is wrong for it. So does one in sixteen
  without the last 21. Any other cut is told.
- Argon2id's places in memory depend on the passphrase and the salt after the first half
  of its first pass, as RFC 9106 has it: a program on the same processor may learn
  something of them. `crypto_ct_test` checks every other step.

## Not supported

SHA-1, MD5, SHA-224, SHA-512/224 and SHA-512/256, SHA-3; bit-oriented (non-byte) messages.
AES-192; AES decryption and modes other than GCM; GCM nonces other than 96 bits and tags
shorter than 128 bits (TLS 1.3 uses neither). X448, Ed448, Ed25519ctx and Ed25519ph; P-521
and other curves; compressed points; ECDSA with other hash pairings except through
`verify_digest`; RSA signing, encryption and decryption, moduli below 2048 or above 4096
bits, PSS with an MGF1 hash other than the signature's; Hash_DRBG and CTR_DRBG. Argon2d
and Argon2i, scrypt, bcrypt; Argon2id's lanes side by side. BLAKE2s, and BLAKE2b
with a salt, a personal text or a tree. An AEAD over a message in pieces: the whole
message is in memory at once. A nonce of 192 bits (XChaCha20). A build for macOS's own
source of random bytes. RFC 7748's 1,000,000-iteration X25519 value is not run (about a
minute in a debug build); the 1,000-iteration one is.

## Verification

- Known answers for every primitive: the NIST CAVP files (SHA-2, HMAC, AES, GCM,
  HMAC_DRBG), the RFC examples (4231, 6979, 7748, 8032, 8439, FIPS 180-4 and 197) and
  the Wycheproof sets the types can express, at both limb widths where the arithmetic
  differs (`crypto_hash_test`, `crypto_aead_test`, `crypto_aes_gcm_test` on both paths,
  `crypto_mp_test`, `crypto_drbg_test`, `crypto_x25519_test`, `crypto_ecdsa_test` and
  `crypto_rsa_test` in shards, `crypto_ed25519_test`).
- Edge cases against OpenSSL, pyca/cryptography and Python's integers; every flipped
  bit, wrong size and non-canonical encoding refused.
- `crypto_overlap_test`: the result of a cipher at every place around its input.
- `crypto_box_test` and `crypto_keys_test`: the calls for programs; `crypto_lock_names_*`:
  a content and its name in each other's place do not compile.
- `crypto_pbkdf2_test`: the answers of RFC 7914 and of OpenSSL, in steps of any size.
- `crypto_argon2_test`, `crypto_passphrase_test` and `crypto_passphrase_memory_test`: a
  file locked with a passphrase, down to a machine without the memory.
- `crypto_vault_runs`: a file of notes with a passphrase, from two folders, by two at
  once, typed into carelessly, damaged, and brought back while a new one is made.
- `crypto_password_test`: the lines of Argon2's reference implementation, what is no line,
  and that each "no" costs the same.
- `crypto_signing_test`: every entry of the generator's table and edge, patterned and
  random scalars against the general multiplication; the stack searched for secrets.
- `crypto_ct_test`: decision 0045's constant-time check under valgrind, with the
  `crypto_ct_planted` control.
- `crypto_aead_fuzz`, `crypto_verify_fuzz`, `crypto_passphrase_fuzz`,
  `crypto_password_fuzz`; `crypto_footprint_tls_minimal`; `crypto_dropped_*`, a dropped
  answer draws a warning; `crypto_predictable_*`.

Per-test evidence is in `tests/README.md`. Mutations are in `tests/mutations.json`, those
of signing, SHA-2's schedule and the wipes in `tests/signing_mutations.json`; the older
ones are listed in `tests/README.md` as prose, with the equivalent mutants.

## Benchmarks

`crypto_bench`: SHA-256 and SHA-512 of 16 KiB, HMAC-SHA-256 of 64 bytes with the key
set up once, one HKDF-SHA-256 expansion; X25519 agreement, P-256 ECDSA signing and
verification, Ed25519 signing and verification, RSA-2048 PKCS#1 v1.5 verification.
2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang
(clang 20, optimized), under the measurement lock on a quiet machine (1-minute load 0.77
to 1.08, no other work), `tools/bench/collect.py --runs 5 crypto_bench`, fastest median
of five:

| Benchmark | µs/op |
|---|---|
| SHA-256 of 16 KiB | 124.7 |
| SHA-512 of 16 KiB | 95.3 |
| HMAC-SHA-256 of 64 bytes, key set up once | 1.74 |
| HKDF-SHA-256 expand of 32 bytes (one TLS traffic key) | 2.40 |
| X25519 agreement (one side) | 213.8 |
| ECDSA P-256 SHA-256 sign of 64 bytes | 422.2 |
| ECDSA P-256 SHA-256 verify of 64 bytes | 750.9 |
| Ed25519 sign of 64 bytes | 232.1 |
| Ed25519 verify of 64 bytes | 493.6 |
| RSA-2048 PKCS#1 v1.5 SHA-256 verify (a forged signature, full work) | 282.1 |

AES-GCM with the CPU's instructions, before and after GHASH took four blocks for each
reduction. 2026-12-23, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under WSL2, a
different machine from the table above; linux-clang (clang 20, optimized), under the
measurement lock on a quiet machine (1-minute load 0.35 to 1.12, the benchmark's own),
`tools/bench/collect.py --runs 5 --ab`, fastest median of five:

| Benchmark | Before (ns/op) | After (ns/op) |
|---|---|---|
| AES-128-GCM seal of 16 KiB | 8,273 | 3,427 |
| AES-128-GCM open of 16 KiB | 8,095 | 3,427 |
| AES-128-GCM seal of 1,200 bytes | 658 | 324 |
| AES-128-GCM seal of 64 bytes | 90.6 | 86.3 |
| GHASH of 16 KiB (additional data, no text) | 5,938 | 1,852 |
| AES-256-GCM seal of 16 KiB | 9,009 | 3,984 |

Idle-looking browser processes were alive on the Windows side of the machine, outside
WSL's load average and not measured, so a difference under about 3% is not shown by these
numbers. The 64-byte seal keeps the single-block loop: read its row as no slower, not as a
gain.

The check for overlapping bytes (decision 0242 item 3) adds 29 instructions to the 1,080
of the 64-byte seal, and no time that shows: 87.3 ns before (36a483949), 87.2 after
(cfca41241). 2026-12-25, the same machine, compiler and command; 1-minute load 0.97 to
0.98.

Before and after the generator's comb, the wipe by words and the SHA-2 schedule wiped once
a call. 2026-12-23, the same machine, compiler, command and caveat; 1-minute load 0.93 to
1.00:

| Benchmark | Before (µs) | After (µs) |
|---|---|---|
| ECDSA P-256 SHA-256 sign of 64 bytes | 230.4 | 100.0 |
| SHA-256 of 16 KiB | 56.2 | 49.3 |
| SHA-512 of 16 KiB | 40.4 | 32.0 |
| HMAC-SHA-256 of 64 bytes, key set up once | 0.761 | 0.629 |
| HKDF-SHA-256 expand of 32 bytes | 1.040 | 0.855 |
| ECDSA P-256 SHA-256 verify of 64 bytes | 412.7 | 425.2 |
| X25519 agreement (one side) | 119.5 | 123.2 |
| Ed25519 sign of 64 bytes | 127.2 | 130.5 |
| RSA-2048 PKCS#1 v1.5 SHA-256 verify | 139.8 | 147.1 |

The changes of 3% in the middle rows are at the limit of what these numbers can show.
RSA's 5% is seen in every run. Its product, `mont_mul` of 64 limbs, is the same 207
instructions in both programs and runs as many of them; only its address differs (its
loops start 16 bytes earlier within a cache line), so the likely cause is where the linker
put it. The times are from before z and 1/z were wiped (Known hazards). By callgrind's
count that adds 1.2% to the instructions of a P-256 signature, 0.8% to X25519's and 0.7%
to those of an Ed25519 signature; it was not timed.

Against tools that use the processor's SHA instructions, on a busy machine: a file of 1 GB
took `crypto_first` (linux-gcc) 3.2 to 4.2 s of processor time in three runs, `sha256sum`
0.45 to 0.50 s and `openssl sha256` 0.45 to 0.54 s. 2026-12-24, the same Ryzen 9 5950X,
1-minute load 8 to 12, so only the ratio of about seven is worth something.

GHASH was 72% of a 16 KiB seal and is 54%. Ciphering eight blocks side by side instead of
four was measured and left out: 3,147 ns for 16 KiB, but 88.4 and 88.3 in two runs for 64
bytes against 86.3 (2.4%, so a loss there is likely and not shown), and 462 more bytes.
The AArch64 path has no number: it has run only under qemu-user. The portable AES-GCM and
ChaCha20-Poly1305 are timed through `tls_bench` (a 16 KiB record sealed and opened with
each suite), in the `tls` README.
