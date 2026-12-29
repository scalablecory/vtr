# crypto tests

The evidence behind the Verification summary in `../README.md`. The mutations of the
accelerated AES-GCM paths, of the public keys Ed25519 refuses, of dropped answers
(`crypto_dropped_*`: `crypto_dropped.cpp`), of `crypto_overlap_test.cpp`,
`crypto_box_test.cpp` and `crypto_keys_test.cpp` are in `mutations.json`. The older ones
are listed in prose under "Mutations not in mutations.json" below: they have not yet been
written as `tools/mutate.py` specs.

Vectors are in `tests/vectors/`: the CAVP `.rsp` files as published and Wycheproof JSON
converted with `tools/crypto-vectors/wycheproof.py`. The CAVP files are NIST's, in the
public domain. The `wycheproof_*` files are derived from Project Wycheproof (now
C2SP/wycheproof), licensed under the Apache License 2.0: its text is
`tests/vectors/LICENSE-wycheproof`, and the conversion is the only change.

## crypto_hash_test

The NIST CAVP byte-oriented files for SHA-256, SHA-384 and SHA-512 (ShortMsg, LongMsg and
Monte Carlo; SHA-384's and SHA-512's LongMsg trimmed to their first 32 cases to keep the
tree small), the CAVP HMAC file's SHA-2 sections (900 cases, truncated tags), and the
Wycheproof HMAC and HKDF sets for each hash (including modified tags and oversized HKDF
output); FIPS 180-4 examples, RFC 4231 case 6; incremental input split at every
position, finish-and-continue, padding at the block boundaries.

## crypto_argon2_test

BLAKE2b: RFC 7693's digest of "abc" and its self-test (four sizes, with a key and
without); every length from 0 to 300 at three sizes, with a key and without, against
Python's `hashlib` (one SHA-256 over all of its results); a message cut at every position,
with a look at the result between. Argon2id (`argon2id.rsp`): the tag of RFC 9106 5.3,
four answers of the reference implementation (up to 64 MiB), and ten of a second, slow
implementation, `tools/crypto-vectors/argon2_model.py`, at costs with an odd memory, up to
seven lanes, segments of more than 128 blocks and results of 4 to 128 bytes. The memory is
zero afterwards and no block behind it is touched; every refusal, with the result
unchanged; every part of the question changes the key. The stack is searched behind one
hash for the message, the compression's words and the half of the result that is not given
out, and behind one `argon2id` for the words, H_0 and the key. In steps of any size the
result is the same; the memory is zeros after wiping in steps and after a run that was
left in the middle; H_0 is gone when its object is.

## crypto_pbkdf2_test

RFC 7914's two answers for SHA-256, up to 80,000 rounds; from Python's `hashlib` (OpenSSL)
a password over a block with a key that ends within the second one, and SHA-512; nothing
written beside the key; steps of six sizes against the whole, with the number of steps; no
rounds, and a result asked for too early. The stack is searched for the key and its two
rounds, and a block that is gone for the key.

## crypto_password_test

Lines from the test of Argon2's reference implementation; salts and results of every size
that is read, and one more on each side; the password itself, other forms, a line cut at
each place and one changed in each part, all refused; costs over the bound. The KiB gone
through for a name that nobody has, a wrong password and eight lines of a lower cost; when
an answer is `outdated()`; the caller's memory one block short; the typed password
searched for on the stack.

## crypto_passphrase_test

A locked file against one made by `argon2_model.py` and pyca/cryptography; other words,
another name, every flipped bit and every shorter length refused, each for its reason; the
halves of two files put together open under neither passphrase; the bound on the memory
and on the work at its last value and one over, the default one among them, and costs that
no file can have; the lowest cost that `make` takes, and OWASP's pairs; two boxes of the
same words; the forms in the caller's memory and room, with the content and the file at
every place in it, and the room unchanged by every refusal; the words, H_0 and the key
searched for on the stack, when the file opens and when it does not.

## crypto_passphrase_memory_test

A program with an `operator new` of its own: each allocation of `make` and `open` refused
in turn, and what Argon2 gives back to the heap is zeros, whether the file opened or not.

## crypto_lock_names

`lock` with content and name in the wrong order, without their names, or with one of them
left out does not compile, for `box` and `passphrase_box`; nor does a `to_lock` that was
kept, or a weak cost that is only one more pair of braces. `check_password` does not
either without the names of its two texts, with a `login` that was kept, or as the value
of a `bool` (`crypto_lock_names.cpp`, 21 wrong calls, and case 0 with the right ones).

## crypto_aead_test

RFC 8439's ChaCha20 block, encryption and Poly1305 examples; the Wycheproof
ChaCha20-Poly1305 set (325 cases; those with nonces other than 96 bits cannot be
expressed through the type and are marked invalid there); 150 Poly1305 edge cases
checked against OpenSSL (`tools/crypto-vectors/poly1305_edges.py`: largest r, s all
ones, accumulators constructed at p - 2 to 2^130 - 2, a carry through two full limbs,
every length 0 to 80), whole and in 7-byte pieces; in-place seal and open; wrong sizes
and every flipped bit of ciphertext, tag, aad and nonce refused.

## crypto_overlap_test

The result of `seal` and of `open` at every place around the input, for each cipher: right
when the two begin together or do not touch, false with no byte changed otherwise. The
same for a result over the nonce or the associated data. Content of no bytes anywhere.

## crypto_box_test

RFC 8439 2.8.2's example as a box, both ways, with its nonce from the source; another key,
another name, every flipped bit and every shorter length refused; content of no bytes; a
new nonce for each box; a source that says no; content over the cipher's limit. In the
caller's buffer: the content and the box at every place in it and outside, what lies
behind the result left alone, and the whole of it when the box is refused; a buffer one
byte too small; a name inside and just behind the result.

## crypto_keys_test and crypto_predictable_*

Each key type: its bytes are the source's, a move leaves it whole, `from_bytes` refuses
another size, zeros and, for ECDSA, 0, n and n + 1, and takes 1 and n - 1; a source that
says no, or gives only zeros; the bytes gone when the key is. An Ed25519 key signs as RFC
8032 7.1's test 2. ECDSA signs with bytes straight from a source: two signatures of one
text differ and verify. `hmac::verify` with RFC 4231's second case, every flipped bit,
every shorter tag and an empty secret. Text, bytes and the array without a zero as input;
every byte and every character through `hex` and `from_hex`; the errors' texts and kinds.
On stacks of their own: a new key, a kept one, a signature's fresh bytes, and the right
tag when a wrong one was sent.

`crypto_predictable_*` (`crypto_predictable.cpp`): a source that says it repeats itself
does not compile where it would make a key, a nonce or a signature.

## crypto_aes_gcm_test

On the portable path and on the host's accelerated one (x86-64 here; AArch64 under
qemu-user with `linux-aarch64`): FIPS 197 appendix C; the CAVP ECB known answers for 128-
and 256-bit keys (GFSbox, KeySbox, VarKey, VarTxt: 689 cases); the CAVP GCM encrypt and
decrypt files' sections with 96-bit IVs and 128-bit tags (750 each, the decrypt ones with
forged tags refused and nothing written); the Wycheproof AES-GCM cases the types can
express (133 of 316); a 1,000-byte message against pyca/cryptography; GHASH against
SP 800-38D's bitwise algorithm; the two paths against each other on 300 random inputs; in
place, every flipped bit, wrong sizes; path selection only with both features. Text of 0
to 300 octets with 300 to 0 of additional data, and additional data alone, under both key
sizes, apart and in place, against the portable path and a SHA-256 of pyca/cryptography's
outputs: every edge of the groups of four blocks. A seal and an open on stacks of their
own, searched afterwards for the key stream, the round keys and H to H^4: evidence for GCC
14 at -Og and Clang 20 at -O2, the builds that run it, not a guarantee for others (not
under the sanitizers, which move locals).

## crypto_ct_test and crypto_ct_planted

Decision 0045's constant-time check: the hashes, HMAC, HKDF, `equal`, ChaCha20-Poly1305,
AES-GCM (portable, and AES-NI where the host has it), the DRBG, X25519, P-256 and P-384
ECDH, ECDSA and Ed25519 signing and key generation, `box`, `hmac::verify`, and keys
through `hex` and `from_hex` run under valgrind memcheck with keys and messages marked
undefined; a secret-dependent branch or memory index is an error. The only exemption is
`detail::declassify` at a public decision (an AEAD's accept or reject). It compiles the
library's sources again with that hook active, with the same flags, and again at -O2, -O3
and -Os, and at -O3 with 32-bit limbs. Registered on the non-sanitizer presets; a skip
without valgrind.

`crypto_ct_planted` is the control: a secret-indexed load and a secret branch with a side
effect must fail it (an early-exit comparison does not: clang -O2 makes it a branchless
vector compare).

The check found a real leak: clang -O2 turned the mask select into a secret-dependent
conditional move; masks now pass through a volatile (`detail::mask_of`, no inline
assembly in portable code).

## crypto_mp_test

The Montgomery core at both limb widths against Python's integers
(`tools/crypto-vectors/mp_vectors.py`, 426 cases each: products, sums, differences,
powers and inverses for moduli of 64 to 4096 bits, operands at 0, 1, m-1 and random);
masks, selection, byte conversion; reduction by m = 2^64 - 59.

## crypto_drbg_test

The CAVP HMAC_DRBG SHA-256 sections, without and with prediction resistance (64 cases
each, four per parameter group); a failed instantiation; the reseed interval; a failed
reseed leaves the output untouched; requests over 2^19 bits refused; personalization;
moves.

## crypto_x25519_test

Both limb widths: RFC 7748 5.2 (with the 1,000-iteration case) and 6.1; Wycheproof
X25519 (518 cases; all 31 all-zero shared secrets refused by the public type); wrong
sizes; a failing DRBG.

## crypto_ecdsa_test

Both limb widths where the arithmetic differs: the group law (2G = G + G, nG = O,
(n-1)G = -G); point decoding (prefix, size, coordinates plus p that still reduce to
points, off-curve); Wycheproof ECDH ecpoint sets (P-256 355, P-384 790); Wycheproof ECDSA
(P-256 SHA-256 DER 484 and P1363 262, P-384 SHA-384 DER 504 and P1363 280, P-256 with
SHA-512 digests 554; valid counts checked too; 32-bit limbs run the DER sets and ECDH
P-256, the rest at 64 bits only, to keep the ASan run short); RFC 6979 A.2.5 and A.2.6;
key generation's rejection sampling with scripted candidates; hedged signatures differ
and verify; strict DER; r and s of 0 and n refused; keys of zeros, of (0, 0) and of
infinity, and no key, refused over 400 messages. It runs as six ctest shards,
`crypto_ecdsa_test_1` to `_6` (vtr_test's SHARDS: every case in one of them), and
`crypto_rsa_test` as four: each fits well under a minute under ASan.

## crypto_signing_test

At both limb widths: each of the generator table's 16 entries against the general
multiplication, which the vectors above check; the comb against it for 0 to 17, the order
and 9 on each side, 2^256 - 1, each single bit, runs of ones across the teeth's edges and
200 random scalars; P-384 has no table. The stack after a call
(`vtr/testing/own_stack.hpp`; not under a sanitizer): RFC 6979 A.2.5's signature leaves
neither the key, the nonce (as octets, limbs, recoded or in Montgomery form), its inverse
nor the K and V it came from, nor k G's projective coordinates or 1/z; a multiplication
not its result (x, y, z), the comb no table entry or its negative, and the conversion
neither 1/z nor the affine point; a P-256 agreement neither key, point, 1/z nor secret; an
X25519 agreement neither scalar, secret, 1/z nor the ladder's four last coordinates; an
Ed25519 signature neither key, prefix, nonce (nor its hash and that hash's reduced
halves), k G, 1/z nor the challenge times the key; the DRBG not its output; SHA-2 no
message schedule.

## crypto_ed25519_test

Both limb widths: RFC 8032 7.1 (5 cases); Wycheproof Ed25519 (210 cases, 29 of them
"acceptable": the 8 under a key of small order are refused, the 21 under one of mixed
order accepted); the eight points of small order, generated and shown to be eight
different ones, and the other encodings of them (y + p, x = 0 with the sign bit): as a
public key each refuses 400 messages under every R of small order with S = 0, which
without the check verified 83 of 400 for a key of zeros. A small-order R under a sound key
is accepted. Non-canonical encodings, x = 0 with the sign bit, S + L; every flipped bit;
the wide reduction mod L at 2^512 - 1.

## crypto_rsa_test

Both limb widths: Wycheproof PKCS#1 v1.5 (2048 SHA-256 259, 2048 SHA-384 258, 3072
SHA-256 259, 4096 SHA-512 259) and PSS (2048 SHA-256 salts 32 and 0, 2048 SHA-384, 3072
SHA-256, 4096 SHA-512 salt 64, and the misc set's 18 same-hash cases); key limits
(sizes, even moduli, exponents 1, even, and over 64 bits); PSS with the wrong salt length
or digest; crafted keys over prime moduli (`tools/crypto-vectors/rsa_crafted.py`) whose
signatures verify except for the one check: e = 2, e = 1, a 2047-bit modulus, a 2049-bit
PSS modulus with a nonzero top byte.

## Fuzz targets and footprint

- `crypto_aead_fuzz`: random records refused with nothing written; round trips; for
  ChaCha20-Poly1305 and both AES-GCM key sizes, the input choosing the path that seals;
  the portable and the accelerated path both open the record.
- `crypto_verify_fuzz` (seed corpus `fuzz/corpus_verify/`): point and signature
  decoding, every verifier on random input (a forgery traps), sign-verify round trips.
- `crypto_footprint_tls_minimal`: an X25519 + P-256 + DRBG composition
  (`crypto_tls_minimal_test.cpp`) links no P-384, Ed25519, RSA or AEAD code.

## Mutations not in mutations.json

Run with `tools/mutate.py` and recorded only as prose; not yet written as specs (about
115 mutations; each needs its exact text located in `src/`). Each was killed unless
listed under "Equivalent mutants".

- Public-key and DRBG (65: 62 killed, 3 equivalent). The core (9): the final
  subtraction, the CIOS carry word, mod_add's carry and mod_sub's condition, the Newton
  inverse, R^2, less_mask, table_select's index, zero_mask. The constant-time check (4):
  a branch in select, secret-indexed tables in both curves' windows, a branch in the
  X25519 ladder. Curves, ECDH and ECDSA (18): b in the complete addition, both Z terms,
  the window's doublings, x and y >= p, the curve equation, the 0x04 prefix, s's range,
  the digest reduction, the hedge, the key in the nonce, s without the digest, rejection
  sampling, DER sign, minimality, trailing bytes and the encoder's padding. X25519 (5):
  both clamping bits, a24, the all-zero result, peer sizes. Ed25519 (7): 2 Z1 Z2, x = 0
  with the sign bit, non-canonical y, the sqrt(-1) branch, the wide reduction, S >= L,
  clamping. RSA (11): s >= n, the padding bytes, the modulus size, even and unit
  exponents, PSS's top byte, masked bits, separator, zeros, MGF1 counter and M' prefix.
  DRBG (8): update's second round, prediction resistance, the additional input under
  it, the update after generation, the reseed counter and interval, oversized requests,
  a failed reseed, personalization.
- Hashes and ChaCha20-Poly1305 (all killed but one): a SHA-256 and a SHA-512 round
  constant, a SHA-384 IV word, the padding spill condition, the bit length, the
  partial-block buffering, HMAC's long-key hashing (above and at the block size) and
  outer hash, HKDF's chaining and output limit, `equal` skipping a byte, `wipe`;
  ChaCha20's quarter round and counter, Poly1305's clamp, reduction by 5, final
  subtraction of p, every final carry, the pad's carry, the partial-block terminator and
  buffering, the AEAD's aad padding and length, plaintext written before the tag check,
  and seal's size check.
- AES-GCM (21, all killed): the S-box's affine constant, GF(2^8) reduction and inversion
  chain, ShiftRows' direction, MixColumns, a round constant, AES-256's extra SubWord, the
  portable carry-less multiply, the GHASH reduction and the reflected product's shift,
  the x86 GHASH middle term, both four-block counters, the data counter's start, the
  lengths in bits, plaintext before the tag check, path selection, seal's size check.

## Equivalent mutants

- ECDSA's r range check: r >= n never equals x mod n, and r = 0 needs a discrete log;
  kept as FIPS 186-5 asks.
- The X25519 ladder's final swap: bit 0 of a clamped scalar is 0, so it is a no-op; kept
  as RFC 7748 writes it.
- Decoding R in Ed25519 verification: the comparison is with an encoding, which only a
  canonical point matches; kept as RFC 8032 5.1.7 asks.
- AEAD open's explicit "shorter than a tag" check: without it the size wraps and the
  `max_message` check refuses it.
