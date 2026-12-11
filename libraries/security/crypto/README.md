# crypto

Status: experimental (0.1.0). Not reviewed for production use. Decision 0045.

Established cryptographic primitives, written from the standards, for the project's TLS
stack and anything else that needs them. Portable (no OS or hardware API), freestanding,
no allocation, no exceptions. Phase 10 adds the rest of decision 0045's set (AEADs, key
exchange, signatures, a DRBG); this is the first slice.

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
- `vtr/crypto/concepts.hpp`: the `hash` and `aead` contracts the TLS stack is written
  against.
- `vtr/crypto/bytes.hpp`: big- and little-endian loads and stores, `wipe` (stores the
  optimizer cannot drop), constant-time `equal`.

Example: `examples/digest.cpp` (a digest, an HMAC tag and an HKDF key).

Untrusted input: AEAD records and their associated data (from the wire, through TLS), fuzzed by `crypto_aead_fuzz` (forgeries refused with nothing written, round trips)
Footprint gate: `crypto_footprint`

## Ownership, cancellation, allocation

Nothing allocates or blocks. Hash and HMAC objects hold their state inline (SHA-256 112
bytes, SHA-512 216 bytes, an HMAC twice its hash) and wipe it in their destructors; the
compression functions wipe their message schedules. Digests are returned by value as
`std::array`; a caller that treats one as a secret (an HKDF PRK) wipes it. An AES-GCM
key object is 1,232 bytes on x86-64 (the round keys in both byte and bitsliced form, and H); it
wipes them in its destructor.

## Limits and frames

- Message lengths are counted in bytes in 64 bits: up to 2^61 - 1 bytes (the bit length
  must fit 64 bits for SHA-256; SHA-512's 128-bit field is written from the same count).
- `hkdf_expand` refuses more than 255 hash lengths of output (RFC 5869), leaving `out`
  untouched.
- No coroutines.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- The SHA-2 code is portable scalar code with no secret-dependent branches or indices;
  there is no SHA-NI or ARMv8 SHA path yet (the development machine has no SHA-NI).
- The portable AES is bitsliced (four blocks at a time, the S-box computed as an
  inversion in GF(2^8)) and the portable GHASH multiplies with integer products of
  operands with every fourth bit kept, so neither indexes a table by a secret. Both are
  slower than the accelerated paths; a target with neither instruction set pays that
  (benchmark numbers pending). Integer multiplication is assumed constant-time; that
  holds on x86-64 and the Cortex-A cores but not on some small cores (Cortex-M0's
  optional 32-cycle multiplier), where the constrained profile should prefer
  ChaCha20-Poly1305.

## Not supported

SHA-1, MD5, SHA-224, SHA-512/224 and SHA-512/256, SHA-3; bit-oriented (non-byte)
messages. AES-192; AES decryption and modes other than GCM; GCM nonces other than 96
bits and tags shorter than 128 bits (TLS 1.3 uses neither).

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
set up once, one HKDF-SHA-256 expansion. Not yet measured: the machine's load was 42 on
2026-12-11 (other sessions' builds); the numbers land with the AEAD benchmarks, on a
quiet machine.
