# security + storage: agent-workability notes

Slice: `libraries/security/` (crypto, x509, x509-crypto, tls, tls-stream) and
`libraries/storage/` (block, partition, fat, exfat, sd) at 730e3108. About 44,000 lines.
Paths are relative to the checkout. Nothing was built or run.

## Coverage

Read in full:
- crypto: `README.md`, `CMakeLists.txt`, `include/vtr/crypto/{secret,bytes,concepts,ecdsa}.hpp`,
  `detail/{declassify,mp,ecdsa_impl,ec,rsa}.hpp`.
- tls: `include/vtr/tls/{connection,client,authenticate}.hpp`, `tests/harness.hpp`.
- x509: `include/vtr/x509/{certificate,path}.hpp`. x509-crypto: `verifier.hpp`.
- tls-stream: `CMakeLists.txt`.

Read in part:
- tls: `README.md` (1-110), `server.hpp` (1-260, 586-693), `key_schedule.hpp` (1-150, 230-343),
  `provider.hpp` (1-200), `CMakeLists.txt` (1-56).
- tls-stream `stream.hpp` (1-230). x509 `error.hpp` (1-90), `src/path.cpp` (30-140), README API section.
- crypto tests: `ct_test.cpp` (1-120), `ecdsa_test.cpp` (1-130).
- fat `fat.hpp` (1-420, 730-905); exfat `exfat.hpp` (1-330, plus a line diff of 716-884 against fat 730-900);
  `name.hpp` of both (diffed only); test preambles of both (diffed, first 140 lines).
- block `memory_device.hpp` (1-150); partition `partition.hpp` (1-150); sd `README.md` (1-45), `card.hpp` (1-130).

Not opened (only grepped or listed): tls `record.hpp`, `handshake.hpp`, `wire.hpp`, `ticket.hpp`,
`quic.hpp`, `suites.hpp`, `alert.hpp`, `src/*.cpp`, `tests/peer_test.cpp` body, `rogue.hpp`;
crypto `src/*.cpp` and the curve headers (`weierstrass`, `curve25519`, `ed25519`); x509 `der`,
`hostname`, `src/certificate.cpp`; fat/exfat `check.hpp`, `format.hpp`; sd `sd.hpp`, `sim_card.hpp`;
block `slice.hpp`; partition `build.hpp`, `crc32.hpp`; READMEs of block, partition, fat, exfat,
x509-crypto, tls-stream beyond their section headings; all benchmarks and most fuzz targets.

## Summary

- This slice is well above average for comments that carry contracts. File-header comments in
  tls, crypto, x509, sd and fat state ownership, ordering, error meanings and spec clauses, and
  the samples I checked against code were almost all accurate.
- Best: crypto's constant-time knowledge is at the code (`detail/mp.hpp:10-15`, `detail/ec.hpp:7-11`,
  `detail/declassify.hpp`), and tls's check-to-alert tables (`client.hpp:12-42`, `server.hpp:19-36`).
- Worst: exfat is a fork of fat. About 150 lines of sector cache, the UTF-8/UTF-16 converters, six
  public structs and the whole test fixture are copied, and the copies have started to diverge.
- Two different mappings from X.509 algorithms to crypto verifiers exist; the one named for the job
  (`x509-crypto`) is used only by x509's tests. Production TLS uses `tls/provider.hpp`.
- Secret-handling has two near-identical wiped-bytes types with opposite copy rules, and
  variable-time functions are marked only by a comment, not by name.
- tls `detail::core` is the real public API (`receive`, `write`, `close`) and shares about 20 mutable
  fields with client and server through `this->`; the lifecycle of the stored secrets is spread over
  three files with no single statement.
- Only sd's README has a `## Files` section. crypto (39 files) and tls (13 headers) rely on the
  `## API` list, which works for public headers but says nothing about `detail/` and `src/`.
- About 60 review ids (`P10C-9`, `P12S-20`) sit in code and CMake; most are suffixes to a real
  explanation, about ten narrate what the code used to do.

## Findings

### 1. exfat is a copy of fat, and the copies diverge (high)

Evidence:
- Sector cache: `storage/fat/include/vtr/fat/fat.hpp:734-877` and
  `storage/exfat/include/vtr/exfat/exfat.hpp:719-860` (`memory`, `group`, `fast`, `write_back`,
  `sector`, `load`, `victim`). `diff <(awk 'NR>=730&&NR<=900' fat.hpp) <(awk 'NR>=716&&NR<=884' exfat.hpp)`
  gives 58 changed lines out of about 170; the real differences are FAT mirroring in `write_back`
  and one bounds check.
- That bounds check is a divergence: exfat's `sector()` refuses `lba >= volume_length` with
  `corrupt` (`exfat.hpp:799`); fat's `sector()` (`fat.hpp:813-836`) has no such check.
  I did not verify whether fat needs it; an agent fixing one copy has no signal the other exists.
- Types copied verbatim: `slot_pos` (`fat.hpp:199`, `exfat.hpp:188`), `open_mode` (`fat.hpp:245`,
  `exfat.hpp:234`), `cache_entry`, `kind`, `access`, `step` (`fat.hpp:278-287`, `exfat.hpp:273-282`),
  `volume_stats`, `may_write`, `repaired`, `fail_mount`, the head of `mount`.
- 48 function names are common to both headers, 23 fat-only, 29 exfat-only (name lists extracted
  with `rg -o` over both files).
- `to_utf16`/`to_utf8`: `fat/name.hpp:31,81` and `exfat/name.hpp:28,77` (61 differing lines over
  about 95).
- Test fixture: `fat/tests/fat_test.cpp:1-140` and `exfat/tests/exfat_test.cpp:1-140` differ in 72
  lines, mostly the namespace name (`struct fs`, `struct disk`, `wait`).
- exfat's header says so itself: "Stack depth: as in fat" (`exfat.hpp:40`).

Recommendation: extract a `sector_cache<D, N>` (with a write-back hook for FAT mirroring), the
UTF converters and the shared value types into one storage-internal component; share the test
fixture as a header. Until then, put a "mirrored in exfat.hpp, change both" line at each copied
block.

### 2. Two implementations map X.509 algorithms onto crypto; the obvious one is test-only (high)

Evidence:
- `security/x509-crypto/include/vtr/x509-crypto/verifier.hpp:39-110` (`basic_verifier`).
- `security/tls/include/vtr/tls/provider.hpp:129-300` (`covers`, `verify_certificate` per scheme),
  called through `tls/authenticate.hpp:44-50`.
- `rg -l 'x509_crypto|x509-crypto'` outside the library finds only `security/x509/tests/*` and
  two CMake files. tls depends on `core crypto x509` (`tls/CMakeLists.txt:5`), not on x509-crypto.
- Both decide the same questions separately (which hash a P-384 key may sign with, PSS salt rule).

Cost: an agent told to change certificate signature checking greps "x509" + "verifier", lands in
x509-crypto, changes it, passes x509's tests, and HTTPS is unchanged.

Recommendation: state in both file headers which one production uses, or build
`x509_signature_verifier` on `basic_verifier`.

### 3. Two wiped-secret types with opposite copy rules, and `tls::secret<H>` shadows `crypto::secret<N>` (medium)

Evidence: `crypto/secret.hpp:14-35` (`crypto::secret<N>`, copyable, "protocols copy keys");
`tls/key_schedule.hpp:30-57` (`tls::secret_bytes<N>`, move-only with `clone`, and
`template <crypto::hash H> using secret = secret_bytes<H::digest_size>`). Inside `vtr::tls`,
`secret<H> psk;` (`client.hpp:770`, `server.hpp:643`) is the tls one, while key shares return
`crypto::secret<N>` (`crypto/concepts.hpp:68`). The parameter kind differs (a hash type against a
size), so a wrong guess compiles only by accident, but a reader cannot tell which rule applies
without opening both.

Recommendation: one type; if the copy rule must differ, name them for it (`copyable_secret`).

### 4. Variable-time functions are marked by comment only (medium)

Evidence: `crypto/detail/mp.hpp:145` `bit_length` "(variable time)", `:279` `mont_pow` "for a public
exponent", `:295` `make_modulus` "Public data: variable time"; `detail/ec.hpp:197-198`
`ecdsa_verify_digest` "Public input: may branch"; `detail/rsa.hpp:4` "Public data only". They sit in
the same namespace as the constant-time functions with ordinary names. The only guard is
`tests/ct_test.cpp`, whose coverage is a hand-written list of operations (`ct_test.cpp:6-10,51-120`);
a new primitive or a new caller of `mont_pow` is checked only if someone adds it there.

Recommendation: suffix (`_vartime`) or a `public_` namespace for functions that may branch on
their inputs, and a line in the crypto README saying a new secret-handling function needs a
`ct_test.cpp` entry.

### 5. `detail::core` is the public API, and client/server share its fields without stated invariants (medium)

Evidence: `tls/connection.hpp:241-993`. `receive`, `write`, `update_key`, `close`, `provide`,
`set_quic` are public members of `vtr::tls::detail::core`. The derived classes write base state
directly: `this->suite_`, `suite_fixed_`, `phase_`, `rules_.ccs_allowed`, `app_read_`,
`plain_version_`, `transcripts_`, `limit_.enforce`, `ccs_pending_`, `quic_` (`client.hpp:190-209,
446-447,482,692,712-713,731-733`; `server.hpp:218-219,594,613-617`). Half of the field block
(`connection.hpp:975-992`) has no comment (`pos_`, `rec_`, `len_`, `pending_record_`, `app_read_`,
`ccs_pending_`).

The end-of-handshake sequence is written twice with different details: client
`finish_handshake` (`client.hpp:697-735`: wipes `c_hs_`, `s_hs_`, `master_`, sets
`ccs_allowed = false`) and server `finish` (`server.hpp:599-626`: wipes `c_hs_`, `c_ap_`, `master_`,
`res_master_`, resets `rules_`). Which secret lives from where to where is in the README
(`tls/README.md:104-108`) and a test, not at `stored_secret c_hs_, s_hs_, master_, res_master_;`
(`connection.hpp:952`).

Recommendation: a table at `connection.hpp:952` (secret, set by, wiped by, on which side); comments
on the output-cursor fields; a short "what Derived must do, in order, when the handshake ends"
block beside the existing `Derived implements` comment (`connection.hpp:236-240`).

### 6. Undocumented limit: the client's sent-extension bitmap holds types below 64 (medium)

Evidence: `client.hpp:330-335` builds `sent_` with `if (e.type < 64)`; `client.hpp:348-350` `sent()`
returns false for any type of 64 or more. The largest in use is quic_transport_parameters (0x39).
An agent adding an extension with a higher code point (ECH 0xfe0d, renegotiation_info 0xff01)
gets every server answer refused as `unsupported_extension` with nothing at the declaration
(`client.hpp:796`) saying why.

Recommendation: a comment at `sent_` and a `static_assert` over the `ext::` codes the client writes.

### 7. Constants mirrored across files and tools (medium)

- Test time 2026-06-01: `tools/crypto-vectors/tls_certs.py:10`, `tls/tests/harness.hpp:25`,
  `tls/fuzz/connection_fuzz.hpp:87`, `tls/examples/credentials.hpp:71`, `x509/tests/der_test.cpp:153`.
  Regenerating the certificates with another date breaks three literals.
- Seven-day ticket lifetime: `client.hpp:74` names `max_ticket_lifetime`; `server.hpp:636` and
  `server.hpp:112` write `604800` again (`rg -n 604800 libraries/security`).
- AEAD tag size 16: `connection.hpp:383,443,623`, `tls_stream/stream.hpp:197` as literals; the
  constraint is in `suites.hpp:73`.
- `x509::alert` (`x509/error.hpp:64-71`) repeats tls alert numbers and is converted with
  `static_cast<alert>(x509::to_alert(e))` (`tls/authenticate.hpp:88`).
- ECDSA DER size: `crypto/ecdsa.hpp:38` `max_signature_size` and `detail/ec.hpp:229` `der_max`.
- `max_spki = 91`, `120`, `44` (`provider.hpp:134,160,184`) have no derivation.
- File-header prose repeats named constants with their values: `sd/card.hpp:8,13,15-16,46` against
  `card.hpp:70-78`.

Recommendation: one named constant per fact; in prose name the constant, not its value.

### 8. Footprint gates match symbol-name substrings (medium, partly suspected)

Evidence: `crypto/CMakeLists.txt:108-111` (`--forbid "portable_" --forbid "clmul32" --require
"x86_ctr"`), `:125-129` (`--forbid "rsa_p" --forbid "rsa_public_op" ...`). Verified: the patterns
are internal function-name fragments. Suspected (footprint.py not read): a `--forbid` of a name that
no longer exists passes, so renaming `portable_*` or `rsa_public_op` turns the gate off without a
failure. Nothing at those functions says a gate depends on their names.

Recommendation: a comment at the named functions, or have each forbid pattern proven to match in a
control binary.

### 9. Cross-component test fixtures by include path (medium)

Evidence: `tls-stream/CMakeLists.txt:9,17-18` adds `libraries/security/tls/examples` to the include
path so `tests/rig.hpp:7` and `examples/stream_example.cpp:6` can `#include "credentials.hpp"`.
Changing tls's example credentials changes tls-stream's tests; nothing in
`tls/examples/credentials.hpp` is visible from a grep of its own component as having outside users
unless the agent searches the whole tree. Inside tls, `fixed_clock` exists three times
(`tests/harness.hpp:27`, `examples/credentials.hpp:70`, `fuzz/connection_fuzz.hpp:86`).

Recommendation: a `vtr/tls/testing/` header (as sd does with `vtr/sd/testing/sim_card.hpp`).

### 10. Orientation: README `## API` lists public headers; `detail/` and `src/` have no map (low to medium)

Evidence: section headings of all ten READMEs (`rg -o '^## .*'`): only `storage/sd/README.md:28`
has `## Files`. crypto's README names `detail/mp.hpp`, `weierstrass.hpp`, `curve25519.hpp`,
`rsa.hpp` in one paragraph (`crypto/README.md:54-59`) but not `detail/ec.hpp` (ECDH, ECDSA, RFC 6979,
the DER codec: the file an ECDSA task needs), `ecdsa_impl.hpp`, `ecdh_impl.hpp`, `ed25519.hpp`,
`aes.hpp`, nor which of `src/aes_gcm.cpp`, `aes_x86.cpp`, `aes_arm.cpp` holds what. File names
are otherwise predictable (one primitive, one header, one source), so the cost is one or two extra
opens. fat and exfat READMEs name each header once.

Recommendation: a `## Files` table in crypto and tls with one line per file including `detail/` and `src/`.

### 11. Review ids and history in code (low)

Evidence: `rg -n 'P1[0-9][A-Z]*-[0-9]+' -g '*.hpp' -g '*.cpp' -g CMakeLists.txt` over the slice: about 60
hits (fat 14, tls 15, x509 10, exfat 9, crypto 8). Most follow a full explanation and cost nothing.
The ones that narrate the past instead of the rule: `block/memory_device.hpp:64` ("the narrower
model this device had before the storage review"), `fat/tests/fat_test.cpp:458,1061` ("used to
walk", "used to free"), `exfat/tests/exfat_test.cpp:1065`, `crypto/tests/drbg_test.cpp:178`,
`tls/tests/quic_test.cpp:599` ("had no test"), `tls_stream/stream.hpp:1` ("(phase 10)"), and
section banners named only by ids (`tls/tests/connection_test.cpp:1069,1170`,
`sd/tests/sd_test.cpp:539`).

Recommendation: keep the sentence, drop the id or move it to the end in parentheses; never use an
id as the only description.

### 12. Long functions (low)

From a brace-count script over the slice (functions of 90 lines or more): `fat/check.hpp:177` (198
lines), `tls/server.hpp:182` `on_client_hello` (183), `sd/testing/sim_card.hpp:100` (165),
`exfat/format.hpp:146` (135), `tls/server.hpp:453` (134), `fat/check.hpp:376` (116),
`sd/card.hpp:422` `identify` (110), `exfat/check.hpp:235` (109), `fat/format.hpp:164` (106),
`fat/fat.hpp:1466` `scan_step` (100). `on_client_hello` is the one an agent will edit most; its
steps match the file header's negotiation list, so splitting it along that list is cheap.

## Wrong or stale comments and docs

| path:line | says | code does |
|---|---|---|
| `security/crypto/include/vtr/crypto/bytes.hpp:1-2` | "constant-time comparison and selection" | the file has `equal` only; selection is `detail/mp.hpp:121` `select` and `:357` `table_select` |
| `security/tls/include/vtr/tls/connection.hpp:133-136` | "The size of a signature scheme's CertificateVerify input ..." placed above `server_signature_context` | the comment describes `max_signed_content` on the next line; the `33` there is the context string's length, unnamed |
| `security/crypto/README.md:267-273` | benchmark numbers "not yet measured ... land with the AEAD benchmarks" | still pending at this commit; the README has a Benchmarks section with no numbers |
| `security/tls-stream/include/vtr/tls_stream/stream.hpp:1` | "(phase 10)" | plan reference, no meaning for a reader of the code |

Checked and found accurate: fat and exfat "Stack depth" function lists (`fat.hpp:28-29`,
`exfat.hpp:40-41`) against the member names; `server.hpp:143` "tickets are at most 512 bytes"
against `max_ticket` (`server.hpp:129`); `stream.hpp:14` "max_record (5 + 2^14 + 256)" against
`record.hpp:60-64`; tls README "eight modes" against `fuzz/connection_fuzz.hpp:147`; five rows of the
client's alert table (`client.hpp:14,29-30,39-42`) against `client.hpp:434,489,668,679,763`; the
crypto README API list against the headers (`from_private`, `from_seed`, `implementation`,
`reseed_counter`); sd README `## Files` against the directory.

## Public-API comment coverage

Estimates from the headers read; "usable" means a caller could use it without the body.

| component | has a comment | usable without the body | basis |
|---|---|---|---|
| crypto (public headers read: 5 of 16) | about 90% | about 85% | `concepts.hpp` and `ecdsa.hpp` state encodings, failure meanings, aliasing; `secret.hpp` accessors bare but obvious |
| crypto `detail/` (mp, ec, rsa) | about 90% | about 90% | nearly every function has preconditions ("a, b < m", "r may alias") and a spec clause |
| tls connection/client/server | about 75% of members | about 90% with the file header | accessors `resumed`, `hello_retried`, `key_share_group`, `failed`, `read_closed` bare; config fields all commented; contracts are in the 50-line headers |
| x509 (certificate, path) | about 95% | about 90% | every field of `certificate` and `verify_options` commented |
| x509-crypto | 100% | 100% | one type, header explains each mapping |
| fat / exfat `volume` | 10 of 12 public coroutines (`open`, `mkdir` bare in both) | about 75% | struct fields about 80% commented; `read`/`write` lease rules stated; error-per-operation not listed |
| sd `card` | about 80% | about 90% with the file header | |
| block, partition | about 85% | about 85% | read in part only |

## Inconsistencies between components

| job | variants | suggested standard |
|---|---|---|
| Error and result type | per-library `enum class error` + `result<T>` alias (`fat.hpp:53-71`, `exfat.hpp:61-80`, `x509/error.hpp:11-61`); `partition` has `error` but spells `std::expected<mbr, error>` (`partition.hpp:147`); tls uses `alert` as the error; crypto mixes `bool`, `std::expected<T, crypto::error>` and `bool` + out-parameter (`key_schedule.hpp:277`); sd uses `io::error` | `error` enum + `result<T>` alias per library; `bool` only for verify-style predicates |
| Result that returns a lease | `io::completion<std::size_t>` (block, tls-stream `stream.hpp:171`); `task<std::pair<result<std::size_t>, vtr::lease>>` (`fat.hpp:607`, `exfat.hpp:614`) | `io::completion` |
| Counters | `stats()` returning `*_stats` (fat, exfat, sd, block, tls `connection_stats`); tls server adds `server_counters()` returning `server_stats` (`server.hpp:157`) | `stats()`; a second struct gets a second noun, not a second verb |
| Include directory for a hyphenated library | `vtr/tls_stream/` (underscore) and `vtr/x509-crypto/` (hyphen); namespaces `vtr::tls` and `vtr::x509_crypto` | underscore in the include path, same word as the namespace |
| Secret container | `crypto::secret<N>` copyable; `tls::secret_bytes<N>` move-only | one (finding 3) |
| Byte order helpers | `vtr::load_le32` from `core/endian.hpp` (fat, exfat, partition); `vtr::crypto::load_be32` redefined in `crypto/bytes.hpp:11-44` although crypto depends on core; tls calls `crypto::load_be32` (`server.hpp:642`) | `core/endian.hpp` |
| README file map | `## Files` (sd only); `## API` by header (security); prose (fat, exfat, block, partition) | `## Files` everywhere |
| Test fixtures shared across components | `include/vtr/sd/testing/` (installed header); `tls/examples/credentials.hpp` reached by include path | the `testing/` header |
| Same name, different thing | `tls::x25519`, `tls::ed25519`, `tls::ecdsa_secp256r1_sha256` (provider entries, `provider.hpp:76,131,181`) against `crypto::x25519`, `crypto::ed25519`; `tls::secret` against `crypto::secret` | suffix the tls ones (`x25519_group`, `ed25519_scheme`) |

## Duplicated helpers

| helper | copies |
|---|---|
| Sector cache (about 150 lines) | `fat/fat.hpp:734-877`, `exfat/exfat.hpp:722-860` |
| `to_utf16`, `to_utf8` | `fat/name.hpp:31,81`; `exfat/name.hpp:28,77` |
| `slot_pos`, `open_mode`, `cache_entry`, `kind`/`access`/`step` enums | `fat.hpp:199,245,278-287`; `exfat.hpp:188,234,273-282` |
| fat/exfat test fixture (`disk`, `fs`, `wait`, `text`) | `fat/tests/fat_test.cpp:30-174`; `exfat/tests/exfat_test.cpp:32-182` |
| Block-device driver loop for tests (`wait`/`drive`) | `fat_test.cpp:54`, `exfat_test.cpp:56`, `fat_bench.cpp:25`, `exfat_bench.cpp:26`, `block_test.cpp:32`, `block_bench.cpp:30` |
| Hex decode | `crypto/tests/vectors.hpp:98`, `tls/tests/vectors.hpp:87`, `tls/tests/interop_peer.cpp:84`, `tls/examples/credentials.hpp:54`, `tls/fuzz/connection_fuzz.hpp:125` |
| `fixed_clock` | `tls/tests/harness.hpp:27`, `tls/examples/credentials.hpp:70`, `tls/fuzz/connection_fuzz.hpp:86` |
| Big/little-endian load and store | `core/endian.hpp:14-40`, `crypto/bytes.hpp:11-44` |
| X.509 algorithm to crypto verifier | `x509-crypto/verifier.hpp:43-109`, `tls/provider.hpp:129-300` |
| DER Ecdsa-Sig-Value decode | `crypto/detail/ec.hpp:257-289` (used); `x509/src/certificate.cpp:809` `decode_ecdsa_signature` (callers: x509 tests and fuzz only) |
| ASCII case folding of host names | `tls/connection.hpp:217` (in `session_binding`), `tls/server.hpp:171-180` (`same_name`), `x509/src/path.cpp:12` and `x509/src/hostname.cpp:9` (`iequal`, twice inside x509) |
| One-shot digest | `tls/provider.hpp:121-126` `detail::digest<H>` against `H::hash(m)` used at `crypto/detail/ecdsa_impl.hpp:17` |

## Good exemplars

- `security/crypto/include/vtr/crypto/detail/mp.hpp:1-18` and the per-function lines below it
  (`:97`, `:224-227`, `:262`): what is constant time, what is assumed, which arguments are public,
  aliasing, ranges. `:57-60` gives the reason for the `volatile` (a real leak the check found).
- `security/crypto/include/vtr/crypto/detail/declassify.hpp:1-7` with its call sites
  (`detail/ec.hpp:43,56,88,152,168,178`): every place a secret-derived value becomes public is
  named and greppable, each with the reason.
- `security/tls/include/vtr/tls/client.hpp:12-42` and `server.hpp:19-36`: each check with its
  alert, in one table. An agent changing an alert knows the full set and where the rule comes from.
- `security/tls/include/vtr/tls/connection.hpp:6-50`: the step protocol, including the
  `consumed == 0` re-presentation rule (`:26-29`), which no signature could express.
- `security/crypto/include/vtr/crypto/concepts.hpp:33-45`: the AEAD contract with the nonce hazard
  and what a repeat reveals, at the concept every AEAD must meet.
- `storage/fat/include/vtr/fat/fat.hpp:11-33`: write ordering, what a power cut leaves, and why
  the `*_step` functions are not coroutines (a stack overflow at -O0). This is the reason an agent
  would otherwise "simplify" away.
- `security/tls/tests/harness.hpp:98-131`: bounded pump ("a spin fails the test"), one fixture for
  all state-machine tests; `storage/sd/README.md:28-34` `## Files`.

## Suggested rules or checks

1. `new-library` skill: before writing a second library of a family (a second file system, a
   second verifier adapter), list what the first one already has and extract it; a copied block of
   more than about 30 lines needs a `mirrored in <path>` comment on both sides. A cheap lint:
   flag identical function bodies of 15 or more lines across `libraries/` headers.
2. Crypto naming rule: a function that may branch on or index by its inputs carries `_vartime`
   (or lives in a `public_` namespace); everything else in `crypto::detail` is constant time by
   default. A new secret-handling entry point adds a case to `tests/ct_test.cpp` in the same commit.
3. One wiped-bytes type for the tree; the secrets rule in CLAUDE.md gains "state at the member
   declaration who sets a stored secret and who wipes it".
4. README template: `## Files` is required once a component has more than about five source files,
   and it covers `detail/` and `src/`.
5. Comment rule: a review or plan id may follow an explanation, never replace it, and never
   describes what the code used to do (that belongs in `plan/history.md` or the commit).
6. Comment rule: prose names a constant, not its value; a literal that repeats a named constant in
   another file is a defect (`604800`, the tag size, the test epoch).
7. Lint: a `detail` namespace may not hold members that the README documents as API; either the
   class moves out of `detail` or the README points at the derived type's inherited members.
8. Footprint gates: every `--forbid` pattern is proven to match in a control binary (as
   `crypto_ct_planted` does for the constant-time check), so a rename cannot disable it silently.
9. Test helpers used by more than one component live in `include/vtr/<name>/testing/`, not in
   another component's `examples/` or `tests/` reached by include path. Candidates now: hex decode,
   `fixed_clock`, the block-device `wait` loop, TLS test credentials.
