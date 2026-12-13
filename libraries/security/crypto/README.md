# crypto

Status: experimental (0.1.0). Not reviewed for production use. Decision 0045.

Established cryptographic primitives, written from the standards, for the project's TLS
stack and anything else that needs them. Portable (no OS or hardware API), freestanding,
no allocation, no exceptions. Decision 0045's algorithm set: hashes, MAC and KDF, AEADs,
key exchange, signatures and a DRBG.

## API

- `vtr/crypto/sha2.hpp`: `sha256`, `sha384`, `sha512` (FIPS 180-4). `update(span)`,
  `finish()` (const: reads a running hash, which can continue; copying forks it), and
  `hash(span)` in one call.
- `vtr/crypto/hmac.hpp`: `hmac<H>` (RFC 2104) over any `hash`: keyed once, then
  `update`/`finish` per message (copy the keyed object to reuse the key);
  `hkdf_extract<H>` and `hkdf_expand<H>` (RFC 5869).
- `vtr/crypto/chacha20_poly1305.hpp`: `chacha20_poly1305` (RFC 8439 AEAD; `seal`,
  `open`, in place allowed, nothing written on a refused tag), and its parts
  `chacha20_block`, `chacha20_xor` and `poly1305`.
- `vtr/crypto/aes_gcm.hpp`: `aes128_gcm`, `aes256_gcm` (FIPS 197 with SP 800-38D GCM,
  96-bit nonces, 128-bit tags; the same `seal`/`open` contract). The constructor takes
  the key and a `cpu_features` (`vtr/crypto/cpu_features.hpp`): with `aes` and `clmul`
  both set it uses AES-NI with PCLMULQDQ on x86-64, or the ARMv8 AES and PMULL
  instructions on AArch64; otherwise, and on every other target, the portable path.
  The library never probes the CPU; the HAL or the composition fills the features.
  `implementation()` says which path a key uses.
- `vtr/crypto/hmac_drbg.hpp`: `hmac_drbg` (SP 800-90A HMAC_DRBG with SHA-256),
  `instantiate(hmac_drbg_config)` with the platform's `random::entropy_ref` (no default:
  forgetting it does not compile), `generate`, `reseed`, optional prediction resistance,
  automatic reseed after `reseed_interval` requests. Every key generation and ECDSA
  signature draws from one.
- `vtr/crypto/x25519.hpp`: `x25519` (RFC 7748) as a key-exchange share: `generate`,
  `from_private`, `public_key()`, `agree(peer)`; `x25519_function` is the bare function.
- `vtr/crypto/ecdh.hpp`: `ecdh_p256`, `ecdh_p384` (SP 800-56A; uncompressed points with
  full validation), the same interface.
- `vtr/crypto/ecdsa.hpp`: `ecdsa_p256_sha256`, `ecdsa_p384_sha384`: `verify(key, msg,
  der)`, `verify_raw` (r || s), `verify_digest` (any hash); `::signer` with `generate`,
  `from_private`, `sign` (DER) and `sign_raw`, nonces per RFC 6979 hedged with DRBG output.
- `vtr/crypto/ed25519.hpp`: `ed25519::verify`, `ed25519::signer` (`from_seed`,
  `generate`, `sign`; deterministic).
- `vtr/crypto/rsa.hpp`: `rsa_pkcs1_sha256/384/512` and `rsa_pss_sha256/384/512`
  verification (`verify` with salt = hash length for PSS; `verify_digest` with an
  explicit salt length), keys as `rsa_public_key{modulus, exponent}` big-endian.
- `vtr/crypto/concepts.hpp`: the `hash`, `aead`, `key_exchange`, `verifier` and `signer`
  contracts the TLS stack is written against; `vtr/crypto/secret.hpp`: `secret<N>`, bytes
  wiped on destruction; `vtr/crypto/error.hpp`: why a public-key operation failed.
- `vtr/crypto/bytes.hpp`: big- and little-endian loads and stores, `wipe` (stores the
  optimizer cannot drop), constant-time `equal`.

Examples: `examples/digest.cpp` (a digest, an HMAC tag and an HKDF key);
`examples/tls_keys.cpp` (a DRBG, an X25519 agreement, an ECDSA P-256 signature).

The public-key code is one multiprecision core (`detail/mp.hpp`: fixed-size integers,
Montgomery multiplication, constant-time selection), templated on the limb: 64-bit limbs
with 128-bit products where the compiler has `unsigned __int128`, 32-bit limbs elsewhere
(Cortex-M, RV32). Curves (`detail/weierstrass.hpp`, `detail/curve25519.hpp`) and RSA
(`detail/rsa.hpp`) are templates over it; each algorithm is its own translation unit, so a
composition links only what it names (`crypto_footprint_tls_minimal`).

Untrusted input: AEAD records and their associated data (from the wire, through TLS), fuzzed by `crypto_aead_fuzz` (forgeries refused with nothing written, round trips); signatures, public keys, key shares and RSA moduli and exponents (from certificates and handshakes), fuzzed by `crypto_verify_fuzz` (no forgery under fixed keys, round trips, anything without a crash under keys from the input)
Footprint gate: `crypto_footprint`

## Files

Public headers (`include/vtr/crypto/`):

- `include/vtr/crypto/concepts.hpp`: the `hash`, `aead`, `key_exchange`, `verifier` and
  `signer` concepts the TLS stack and the MAC and KDF templates are written against.
- `include/vtr/crypto/cpu_features.hpp`: `cpu_features`, the instructions the platform
  reports; the default selects the portable code.
- `include/vtr/crypto/error.hpp`: `error`, why a public-key operation or the DRBG failed.
- `include/vtr/crypto/bytes.hpp`: big- and little-endian loads and stores, `wipe`,
  constant-time `equal` and selection.
- `include/vtr/crypto/secret.hpp`: `secret<N>`, a copyable fixed-size secret wiped on
  destruction.
- `include/vtr/crypto/sha2.hpp`: `sha256`, `sha384`, `sha512` (incremental, state wiped).
- `include/vtr/crypto/hmac.hpp`: `hmac<H>` over any hash, `hkdf_extract` and
  `hkdf_expand`.
- `include/vtr/crypto/hmac_drbg.hpp`: `hmac_drbg` (SHA-256, SP 800-90A) and its config,
  seeded from a `random::entropy_source`.
- `include/vtr/crypto/aes_gcm.hpp`: `aes128_gcm` and `aes256_gcm`, the implementation
  chosen when the key is set from `cpu_features`.
- `include/vtr/crypto/chacha20_poly1305.hpp`: `chacha20_xor`, `chacha20_block`,
  `poly1305` and the `chacha20_poly1305` AEAD.
- `include/vtr/crypto/x25519.hpp`: `x25519_function` and the `x25519` key-exchange share.
- `include/vtr/crypto/ecdh.hpp`: `ecdh_p256` and `ecdh_p384` key-exchange shares, with full
  validation of the peer's point.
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
- `include/vtr/crypto/detail/curve25519.hpp`: the 2^255 - 19 field, the X25519 ladder, the
  edwards25519 group, point encoding and the scalar field modulo L.
- `include/vtr/crypto/detail/ec.hpp`: key generation, ECDH, ECDSA with hedged RFC 6979
  nonces, and the DER codec for ECDSA signatures.
- `include/vtr/crypto/detail/ed25519.hpp`: Ed25519 key expansion, signing and verification
  over `curve25519<L>`.
- `include/vtr/crypto/detail/rsa.hpp`: RSAVP1, EMSA-PKCS1-v1_5 by re-encoding and
  EMSA-PSS-VERIFY with MGF1 (public data, variable time).
- `include/vtr/crypto/detail/aes.hpp`: the GHASH reduction and the declarations of the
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

## Ownership, cancellation, allocation

Nothing allocates or blocks. Hash and HMAC objects hold their state inline (SHA-256 112
bytes, SHA-512 216 bytes, an HMAC twice its hash) and wipe it in their destructors; the
compression functions wipe their message schedules. Digests are returned by value as
`std::array`; a caller that treats one as a secret (an HKDF PRK) wipes it. An AES-GCM
key object is 1,232 bytes on x86-64 (the round keys in both byte and bitsliced form, and H); it
wipes them in its destructor.

Private keys and shared secrets are `secret<N>` (wiped on destruction); key-share and
signer objects own theirs. Public-key operations work on the stack: a P-384 scalar
multiplication keeps a 16-point table (2.3 KB with 64-bit limbs), RSA verification about
5 KB (the 4096-bit modulus, its Montgomery constants and the encoded message). The DRBG
holds 64 bytes of state, wiped in its destructor; it is movable, not copyable.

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
- No coroutines.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- **A nonce must never repeat under one AEAD key.** `aes_gcm` and `chacha20_poly1305`
  are stateless and copyable, so nothing in the API can stop a repeat: under AES-GCM it
  reveals the GHASH key and allows forgeries under that key, under ChaCha20-Poly1305 the
  message's one-time Poly1305 key, and under both the XOR of the two plaintexts. The
  caller derives nonces so they cannot repeat (TLS 1.3 XORs the record sequence number
  into the per-key IV, RFC 8446 5.3). Review P10C-9.
- The SHA-2 code is portable scalar code with no secret-dependent branches or indices;
  there is no SHA-NI or ARMv8 SHA path yet (the development machine has no SHA-NI).
- The portable AES is bitsliced (four blocks at a time, the S-box computed as an
  inversion in GF(2^8)) and the portable GHASH multiplies with integer products of
  operands with every fourth bit kept, so neither indexes a table by a secret. Both are
  slower than the accelerated paths; a target with neither instruction set pays that
  (not yet measured: `tls_bench` seals 16 KiB records with the portable AES-GCM, and has
  no numbers yet). A target that guarantees the instructions (`-maes
  -mpclmul -mssse3` or a -march with them; `__ARM_FEATURE_AES`) compiles neither, and its
  keys carry no bitsliced round keys (272 bytes instead of 1,232). Integer multiplication is assumed constant-time; that
  holds on x86-64 and the Cortex-A cores but not on some small cores (Cortex-M0's
  optional 32-cycle multiplier), where the constrained profile should prefer
  ChaCha20-Poly1305.
- The public-key arithmetic leans on the same assumption: the Montgomery core multiplies
  secret limbs. On a core whose multiplier takes data-dependent time (Cortex-M3's UMULL
  terminates early on small operands) X25519, ECDH and signing leak through timing.
  Whether the Cortex-M33's and the Hazard3's (a configuration option) multipliers are
  fixed-latency is not verified here.
- Constant time is checked by memcheck on x86-64 builds only: `crypto_ct_test` at the
  preset's level (gcc -O0 in linux-gcc, clang -O2 in linux-clang), and
  `crypto_ct_test_O2`, `crypto_ct_test_Os` and `crypto_ct_test_limb32` (32-bit limbs,
  the Cortex-M and RV32 arithmetic, at -O3) with each preset's compiler (review P10C-7).
  The AArch64, Cortex-M33 and RV32 machine code is not checked (valgrind does not run
  there), nor are variable-time instructions, which memcheck cannot see.
- Only the long-lived secrets are wiped (private keys, nonces, shared secrets, the DRBG
  state, the intermediate scalars of signing). Field temporaries left on the stack by the
  arithmetic are not; a stack that outlives its secrets should be cleared by the caller.
- Ed25519 verification is cofactorless and accepts small- and mixed-order public keys
  (RFC 8032 allows both): a signer who chooses such a key can make signatures that
  cofactored verifiers judge differently. Protocols that need strong unforgeability
  across implementations (consensus) need more than this verifier.
- The generic Montgomery field is slower than specialized curve code (decision 0045
  expects two to three times for X25519); the numbers are pending, as below.

## Not supported

SHA-1, MD5, SHA-224, SHA-512/224 and SHA-512/256, SHA-3; bit-oriented (non-byte)
messages. AES-192; AES decryption and modes other than GCM; GCM nonces other than 96
bits and tags shorter than 128 bits (TLS 1.3 uses neither). X448, Ed448, Ed25519ctx and
Ed25519ph; P-521 and other curves; compressed points; ECDSA with other hash pairings
except through `verify_digest`; RSA signing, encryption and decryption, moduli below 2048
or above 4096 bits, PSS with an MGF1 hash other than the signature's; Hash_DRBG and
CTR_DRBG. RFC 7748's 1,000,000-iteration X25519 value is not run (about a minute in a
debug build); the 1,000-iteration one is.

## Verification

- `crypto_hash_test`: the NIST CAVP byte-oriented files for SHA-256, SHA-384 and SHA-512
  (ShortMsg, LongMsg and Monte Carlo; SHA-384's and SHA-512's LongMsg trimmed to their
  first 32 cases to keep the tree small), the CAVP HMAC file's SHA-2 sections (900
  cases, truncated tags), and the Wycheproof HMAC and HKDF sets for each hash (including
  modified tags and oversized HKDF output); FIPS 180-4 examples, RFC 4231 case 6;
  incremental input split at every position, finish-and-continue, padding at the block
  boundaries.
- `crypto_aead_test`: RFC 8439's ChaCha20 block, encryption and Poly1305 examples; the
  Wycheproof ChaCha20-Poly1305 set (325 cases; those with nonces other than 96 bits
  cannot be expressed through the type and are marked invalid there); 150 Poly1305
  edge cases checked against OpenSSL (`tools/crypto-vectors/poly1305_edges.py`: largest
  r, s all ones, accumulators constructed at p - 2 to 2^130 - 2, a carry through two
  full limbs, every length 0 to 80), whole and in 7-byte pieces; in-place seal and
  open; wrong sizes and every flipped bit of ciphertext, tag, aad and nonce refused.
- `crypto_aes_gcm_test`, on the portable path and on the host's accelerated one (x86-64
  here; AArch64 under qemu-user with `linux-aarch64`): FIPS 197 appendix C; the CAVP ECB
  known answers for 128- and 256-bit keys (GFSbox, KeySbox, VarKey, VarTxt: 689 cases);
  the CAVP GCM encrypt and decrypt files' sections with 96-bit IVs and 128-bit tags (750
  each, the decrypt ones with forged tags refused and nothing written); the Wycheproof
  AES-GCM cases the types can express (133 of 316); a 1,000-byte message against
  pyca/cryptography; GHASH against SP 800-38D's bitwise algorithm; the two paths
  against each other on 300 random inputs; in place, every flipped bit, wrong sizes;
  path selection only with both features.
- `crypto_ct_test` (decision 0045's constant-time check): the hashes, HMAC, HKDF,
  `equal`, ChaCha20-Poly1305 and AES-GCM (portable, and AES-NI where the host has it)
  run under valgrind memcheck with keys and messages
  marked undefined; a secret-dependent branch or memory index is an error. The only
  exemption is `detail::declassify` at a public decision (an AEAD's accept or reject).
  It compiles the library's sources again with that hook active, with the same flags.
  `crypto_ct_planted` is the control: a secret-indexed load and a secret branch with a
  side effect must fail it (an early-exit comparison does not: clang -O2 makes it a
  branchless vector compare). Registered on the non-sanitizer presets; a skip without
  valgrind.
- `crypto_aead_fuzz`: random records refused with nothing written; round trips; for
  ChaCha20-Poly1305 and both AES-GCM key sizes (portable path).
- `crypto_mp_test`: the Montgomery core at both limb widths against Python's integers
  (`tools/crypto-vectors/mp_vectors.py`, 426 cases each: products, sums, differences,
  powers and inverses for moduli of 64 to 4096 bits, operands at 0, 1, m-1 and random);
  masks, selection, byte conversion; reduction by m = 2^64 - 59.
- `crypto_drbg_test`: the CAVP HMAC_DRBG SHA-256 sections, without and with prediction
  resistance (64 cases each, four per parameter group); a failed instantiation; the
  reseed interval; a failed reseed leaves the output untouched; requests over 2^19 bits
  refused; personalization; moves.
- `crypto_x25519_test`, both limb widths: RFC 7748 5.2 (with the 1,000-iteration case)
  and 6.1; Wycheproof X25519 (518 cases; all 31 all-zero shared secrets refused by the
  public type); wrong sizes; a failing DRBG.
- `crypto_ecdsa_test`, both limb widths where the arithmetic differs: the group law
  (2G = G + G, nG = O, (n-1)G = -G); point decoding (prefix, size, coordinates plus p
  that still reduce to points, off-curve); Wycheproof ECDH ecpoint sets (P-256 355,
  P-384 790); Wycheproof ECDSA (P-256 SHA-256 DER 484 and P1363 262, P-384 SHA-384 DER
  504 and P1363 280, P-256 with SHA-512 digests 554; valid counts checked too; 32-bit
  limbs run the DER sets and ECDH P-256, the rest at 64 bits only, to keep the ASan run
  under 15 minutes on a loaded machine); RFC 6979
  A.2.5 and A.2.6; key generation's rejection sampling with scripted candidates; hedged
  signatures differ and verify; strict DER; r and s of 0 and n refused. It runs as six
  ctest shards, `crypto_ecdsa_test_1` to `_6` (vtr_test's SHARDS: every case in one of
  them), and `crypto_rsa_test` as four: each fits well under a minute under ASan.
- `crypto_ed25519_test`, both limb widths: RFC 8032 7.1 (5 cases); Wycheproof Ed25519
  (210 cases); non-canonical encodings, x = 0 with the sign bit, S + L; every flipped
  bit; the wide reduction mod L at 2^512 - 1.
- `crypto_rsa_test`, both limb widths: Wycheproof PKCS#1 v1.5 (2048 SHA-256 259, 2048
  SHA-384 258, 3072 SHA-256 259, 4096 SHA-512 259) and PSS (2048 SHA-256 salts 32 and
  0, 2048 SHA-384, 3072 SHA-256, 4096 SHA-512 salt 64, and the misc set's 18 same-hash
  cases); key limits (sizes, even moduli, exponents 1, even, and over 64 bits); PSS with
  the wrong salt length or digest; crafted keys over prime moduli
  (`tools/crypto-vectors/rsa_crafted.py`) whose signatures verify except for the one
  check: e = 2, e = 1, a 2047-bit modulus, a 2049-bit PSS modulus with a nonzero top
  byte.
- `crypto_ct_test` also covers the DRBG, X25519, P-256 and P-384 ECDH, ECDSA and Ed25519
  signing and key generation. It found a real leak: clang -O2 turned the mask select
  into a secret-dependent conditional move; masks now pass through a volatile
  (`detail::mask_of`, no inline assembly in portable code).
- `crypto_verify_fuzz` (seed corpus `fuzz/corpus_verify/`): point and signature
  decoding, every verifier on random input (a forgery traps), sign-verify round trips.
- Public-key and DRBG mutations (`tools/mutate.py`, 65: 62 killed, 3 equivalent). The
  core (9): the final subtraction, the CIOS carry word, mod_add's carry and mod_sub's
  condition, the Newton inverse, R^2, less_mask, table_select's index, zero_mask. The
  constant-time check (4): a branch in select, secret-indexed tables in both curves'
  windows, a branch in the X25519 ladder. Curves, ECDH and ECDSA (18): b in the complete
  addition, both Z terms, the window's doublings, x and y >= p, the curve equation, the
  0x04 prefix, s's range, the digest reduction, the hedge, the key in the nonce, s
  without the digest, rejection sampling, DER sign, minimality, trailing bytes and the
  encoder's padding. X25519 (5): both clamping bits, a24, the all-zero result, peer
  sizes. Ed25519 (7): 2 Z1 Z2, x = 0 with the sign bit, non-canonical y, the sqrt(-1)
  branch, the wide reduction, S >= L, clamping. RSA (11): s >= n, the padding bytes, the
  modulus size, even and unit exponents, PSS's top byte, masked bits, separator, zeros,
  MGF1 counter and M' prefix. DRBG (8): update's second round, prediction resistance,
  the additional input under it, the update after generation, the reseed counter and
  interval, oversized requests, a failed reseed, personalization. Equivalent: ECDSA's r
  range check (r >= n never equals x mod n, and r = 0 needs a discrete log; kept as
  FIPS 186-5 asks), the X25519 ladder's final swap (bit 0 of a clamped scalar is 0, so
  it is a no-op; kept as RFC 7748 writes it), and decoding R in Ed25519 verification
  (the comparison is with an encoding, which only a canonical point matches; kept as
  RFC 8032 5.1.7 asks).
- `crypto_footprint_tls_minimal`: an X25519 + P-256 + DRBG composition
  (`examples/tls_keys.cpp`) links no P-384, Ed25519, RSA or AEAD code.
- Vectors are in `tests/vectors/`: the CAVP `.rsp` files as published (downloaded
  2026-12-11) and Wycheproof JSON converted with `tools/crypto-vectors/wycheproof.py`.
- Mutations (all killed; `tools/mutate.py`): a SHA-256 and a SHA-512 round constant, a
  SHA-384 IV word, the padding spill condition, the bit length, the partial-block
  buffering, HMAC's long-key hashing (above and at the block size) and outer hash,
  HKDF's chaining and output limit, `equal` skipping a byte, `wipe`; ChaCha20's quarter
  round and counter, Poly1305's clamp, reduction by 5, final subtraction of p, every
  final carry, the pad's carry, the partial-block terminator and buffering, the AEAD's
  aad padding and length, plaintext written before the tag check, and seal's size
  check. One equivalent mutant: open's explicit "shorter than a tag" check (without it
  the size wraps and the max_message check refuses it). AES-GCM (21, all killed): the
  S-box's affine constant, GF(2^8) reduction and inversion chain, ShiftRows' direction,
  MixColumns, a round constant, AES-256's extra SubWord, the portable carry-less
  multiply, the GHASH reduction and the reflected product's shift, the x86 GHASH middle
  term, both four-block counters, the data counter's start, the lengths in bits,
  plaintext before the tag check, path selection, seal's size check.

## Benchmarks

`crypto_bench`: SHA-256 and SHA-512 of 16 KiB, HMAC-SHA-256 of 64 bytes with the key
set up once, one HKDF-SHA-256 expansion; X25519 agreement, P-256 ECDSA signing and
verification, Ed25519 signing and verification, RSA-2048 PKCS#1 v1.5 verification.
None is measured yet: the machine's load was 23 to 42 on 2026-12-11 (other sessions'
builds), and the numbers wait for a quiet machine. The AEADs have no case here; they are
timed through `tls_bench` (a 16 KiB record sealed and opened with each suite), which has
no numbers yet either.
