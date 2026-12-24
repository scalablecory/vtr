# Scratch: 12m batch 6, part 2 (removed before the report)

Branch `security-apis`. Decision 0242 items 9, 10, 11, 14, 15, 16. Part 1 (`random`,
`crypto`, the four defects) ended at f62d43093.

## Order

1. A 60 s campaign of `crypto_aead_fuzz`, first (the lead, 2026-12-24).
2. `x509::read_pem` with its fuzz target, its refusals in words: CRLF, text before the
   first block, several certificates, an encrypted key ("this key is locked with a
   password"), a key where a certificate was meant. `certificate::dns_names()`.
3. `x509-linux`, `x509-windows`, `x509-system` (claimed; registry and indexes).
4. `x509-crypto`: `verify_chain_for`, `signed_by`, `own_certificate`, `fingerprint`.
5. Guides; the target programs come back with `git checkout 1de2b141d -- PATH`, in the
   commit of the headers that they name.
6. New examples on windows-clang; one gate, one mutation pass, the PEM campaign. Items 9
   and 13 measured on a TLS client.

## For the one self-review, after part 2, covering both

- `mutate.py` stops at 10 minutes without `--yes` and exits 3. In a loop over specs the
  shell hid that exit, and the job's notice said 0. The estimate was 114 s to 12 min.
- Target programs kept in `examples/` that name headers not written yet: tidy and
  `check_release` refuse them. It cost a failed gate of 11 min 20 s. They belong in the
  commit of their headers.
- `check.py test` counts a skipped test as `[FAIL]`: 8 of them had to be told from real
  failures by hand.
- One test name that a preset lacks (`crypto_aes_gcm_guaranteed_test` on windows-clang)
  stops the whole list, after the other presets have run.
- The overlap check in the headers cost +500 and +596 bytes; in the `.cpp` +267 and +292.
- `rewrap.py --fix` joins the README's one-line `Untrusted input:` and `Footprint gate:`.
- `cmake_tests.py` could not follow a new form of `_vtr_component`; only `usage.py check`
  said so.
- `<vector>` breaks the 32-bit freestanding builds: `__STDC_HOSTED__`.
- Mutant #40 survived until the room form was tested with cut boxes.
