# Changelog: crypto

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `base64url` (`base64.hpp`), bytes as text for a URL or a header, such as a token.
Usage guide unchanged: none of its programs gives out a token.
- New: `pbkdf2` with HMAC over any hash of the library (RFC 8018), for protocols that name
  it, as PostgreSQL's sign-in does; `pbkdf2_block` is the same in steps, for a program
  that has other work to do.

Usage guide unchanged: a program that keeps a password takes `keep_password`, as the guide
says, and only a protocol asks for this one.

- New (decision 0282): `keep_password` makes the line that a program keeps for a user's
  password, in the form that Argon2's reference implementation writes, and
  `check_password` answers at a login: yes, no, or yes and kept at a lower cost than
  today's. A name that nobody has costs what a wrong password costs. `password_making` and
  `password_checking` are the same for a program that does the slow part in steps, with
  `argon2id_start` and `argon2id_run`; the library `passwords` does that on a loop. A cost
  whose lines no check would take is refused (`error::cost_too_high`), and the answer has
  no `has_value()`, which would be true for a wrong password, and does not become a
  `std::optional` or a `std::expected` by `=` or `return`.
- Known hazards (README): "The time of a "no" is only nearly the same." and "A line that
  was cut may look whole."
- New: `passphrase_box` locks a file with words that a person knows, and opens it on any
  computer. `make` refuses a cost with which words are soon tried, unless it is given as a
  `weak_cost`; a stranger's file costs no more than the caller allows; a file that stays
  shut says whether the words were wrong, the content is damaged or its end is missing.
  Beneath it `argon2id` (RFC 9106), `argon2_cost` and `blake2b` (RFC 7693).
- The example `crypto_backup` keeps its key with `secrets`: in one place for its user,
  from whatever folder it is started, on Windows for this user alone too. It says when
  it made one, and none for a file that is not there. The box is its user's alone to read.
- Changed: `box::lock` takes `{.name = "letter.txt", .content = text}`. With two
  arguments, name and content in the wrong order compiled, and the content was lost.
- The example `crypto_backup` says that it cannot read a directory; it said
  `std::bad_alloc`. It reads a file to its end, whatever size the system gives for it, and
  takes back the file that a full disk did not let it finish. A box opens in another
  folder, too, and `backup.key` is not locked. On Linux the key's file is its user's alone
  from the moment that it is there.
- New, for programs (decision 0242): `box` locks content under a key and a name, with a
  nonce that it draws itself. `box::key`, `ed25519::key`, `ecdsa_p256_sha256::key` and
  `ecdsa_p384_sha384::key` are private keys that are never empty, and signers are made of
  them. ECDSA also signs with bytes straight from a source. `hmac::verify` compares in
  constant time and refuses an empty secret. `hash`, `mac`, `sign` and `verify` take text;
  `hex`, `from_hex` and `as_text`. A source that says it repeats itself does not compile.
- `error` has `describe` and an error domain, and the new calls throw it (README, Errors).
- Known hazards (README): "A box does not say how old it is, and its key does not count."
  and, of the first version, "A nonce must never repeat under one AEAD key."
- Fix: a cipher's `seal` and `open` refuse a result that lies over what they still read:
  the content at another offset, and for `seal` the associated data or the nonce. They
  lost the content, or made a box that nobody can open, and answered `true`. In place,
  both beginning together, is as before.
- A usage guide (`USAGE.md`) and four examples whose output is tested.
- The constant-time check also runs at `-O3`, which CMake's `Release` uses.
- Fix: `ed25519::verify` refuses the public keys of small order. Under one, 32 zero bytes
  among them, a signature that anybody can write verified for a part of all messages: 83
  of 400 for a key that was never filled in. RFC 8032 allows such keys; Wycheproof's eight
  "acceptable" cases with one are refused now.
- `equal`, and the functions in `detail/` that answer whether something is valid, are
  `[[nodiscard]]`.
- P-256 key generation and signing multiply the generator by a comb with a table of 1,024
  bytes made by the compiler. Verification, ECDH and P-384 are as before.
- `wipe` writes words and is never inlined, which makes an image with TLS smaller and HMAC
  faster; SHA-2 wipes its message schedule once a call. Wiped now and not before: the
  temporaries that HMAC results were assigned from (the nonce of a signature and the
  DRBG's output among them), the working space of an inversion (a nonce's inverse), an
  Ed25519 nonce's reduced halves and the key times the challenge, and the projective
  result of every secret multiplication with its z and 1/z (P-256, P-384, X25519,
  Ed25519). New: `assign_secret`. The negative of the table entry a nonce's last digit
  chose is computed in place: an unoptimized build kept a copy of it on the stack.
- AES-GCM with the CPU's instructions: from 128 octets on, GHASH adds the products of four
  blocks with H^4 to H and reduces once, in vector registers, on x86-64 and AArch64. The
  accelerated paths no longer copy the round keys to the stack, where the copies were not
  wiped.

- Review fixes (`plan/reviews/2026-12-11-p10-crypto-x509.md`): a moved-from
  `hmac_drbg` refuses to generate and to reseed (it emitted HMAC_DRBG from K = V = 0,
  P10C-1); `rsa_pss::verify_digest` bounds the salt length before the length sum, which
  wrapped and read past the message for a salt near SIZE_MAX (P10C-3); a target that
  guarantees AES-NI and PCLMULQDQ (or ARMv8 AES) compiles no portable AES or GHASH and
  its keys hold no bitsliced round keys (P10C-8); the constant-time check also runs at
  -O2, -Os and with 32-bit limbs (P10C-7; `VTR_CRYPTO_LIMB32`); the AEADs document the
  nonce-reuse rule (P10C-9); tests for the DRBG interval clamp and the PSS length guard
  (P10C-14).

- Experimental, not reviewed for production use (decision 0045). New: SHA-256, SHA-384,
  SHA-512, HMAC and HKDF, the `hash` contract, constant-time `equal` and `wipe`.
- ChaCha20-Poly1305 (RFC 8439) and the `aead` contract.
- AES-128-GCM and AES-256-GCM: bitsliced portable AES and GHASH, AES-NI with PCLMULQDQ
  and ARMv8 AES with PMULL selected by a caller-supplied `cpu_features`.
- Public-key cryptography on one constant-time multiprecision core (64- or 32-bit limbs):
  X25519, ECDH on P-256 and P-384, ECDSA P-256/SHA-256 and P-384/SHA-384 with hedged
  RFC 6979 nonces, Ed25519, RSA PKCS#1 v1.5 and PSS verification; the `key_exchange`,
  `verifier` and `signer` contracts, `secret<N>` and `error`.
- HMAC_DRBG with SHA-256 (SP 800-90A), seeded from a `random::entropy_source`; the
  library now depends on `random`.
