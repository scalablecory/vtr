# Tools: D. footprint.py and image sizes

## D. footprint.py and image sizes

*13 done: [in full](../done/tools.md).*

- [ ] **D31.** `footprint.py diff --symbols` truncates names and folds a coroutine's
  `.resume` and `.destroy` together: show the suffixes and whole names. (From the 12g
  close-(i) self-review, 2026-12-24.)

- [x] D1. footprint.py diff builds a base once and reuses it: (done: plan/done/tools.md)
  - [ ] The targets of a diff without naming them: every image of a preset, every preset
    of an image (`--all-presets`), or a file of witnesses.
- [ ] **D4.** Diff two chosen states: `diff --base REV --head REV TARGET`, both built in
  scratch worktrees (a feature's cost from before its first commit); `--patch FILE` on
  the head and `--base-patch FILE` on the base (a synthetic "feature removed" baseline);
  a `--mutant` mode, so a zero-cost claim (delete the call, rebuild, compare) repeats in
  one command. (From the 12g T1 boundary-chain self-review, 2026-12-21: the T1
  pay-for-use worker applied and reverted a patch by hand three times; also 12g
  event-log wiring, 2026-12-15.)
- [ ] **D5.** `footprint.py diff` keeps, optionally, what it measured: inputs, hashes,
  compile provenance (revision plus any dirty patch, compiler and configuration, actual
  dependency inputs), every physical section before temporary cleanup (`--workdir` today
  names a directory removed afterward), padding and unwind apart, a complete
  allocated-section size map with signed deltas, zero-sized labels apart, literal
  equality told apart from no positive allocated cost, each program's `frames.py diff`
  line, GCC's numbered local constants (`C.2507.0`) treated as equal, and a binary older
  than its sources refused. Extend this command; no capture.py. (From the counted-parts
  self-review, 2026-12-20; also adjacent receive, 2026-12-20: 17 ELFs and six manifests
  kept by hand; parser experiments, 2026-12-20: split code grew 112 text and 16 unwind
  bytes while padding shrank 128; native TCP close, 2026-12-20; selected source-wait,
  2026-12-21: raw baselines deleted despite `--workdir`; selected exchange-source,
  2026-12-21: four default pairs matched, 32 GCC and 29 Clang sections; native capacity,
  2026-12-21: `.eh_frame` shrank four bytes and two zero-sized labels were renamed; HTTP
  source-bindings, 2026-12-21: a refused build left a stale binary measured.)
- [ ] **D6.** Growth no symbol accounts for is named: the padding a section grew by (the
  bytes between symbols before and after, and the aligned symbol whose gap changed most)
  and unsized `.rodata` contributions per input section. (From tools batch 5,
  2026-12-15: qemu-aarch64 `.text` +2,108 against symbols +864 was +1,312 of padding
  before the 2 KB-aligned `vtr_a64_vectors`, found with `llvm-nm -S`; also HTTP/3
  follow-ups, 2026-12-22: 4.6 KB of hello_web's growth had no symbol.)
- [ ] **D7.** Aliases counted once: symbols that share an address and size count once in
  `footprint.py` and `readme_image.py`, and `diff --symbols` labels its totals as
  name-summed, apart from section sizes and distinct-address code bytes (the existing
  `check --alias` validates shared addresses but not the totals). (From the minimal
  no-fetch self-review, 2026-12-19: GCC's two constructor aliases name one 99-byte
  implementation; also 12g T1 race-child, 2026-12-21: an alias added +91 bytes on paper,
  0 of `.text`.)
- [ ] **D8.** Where several symbols share an address, a regex matches against all of
  their names (a hole in `--atomics-only-in` gates). (From the Windows PC's StorVSC, heap
  round 2 and over-aligned frames notes, 2026-12-22.)
- [ ] **D9.** Which programs link some code, before building any to diff: `footprint.py
  links SYMBOL IMAGE...`, the built binaries that link a symbol (tools/footprint/
  linkers.py SYMBOL_REGEX), and `footprint.py witnesses OPTION`, the programs with and
  without an option. (From the web::h3 batch self-review, 2026-12-22; also tools batch 5,
  2026-12-15: the dual connector is in `hello_web_events6`, not `hello_web`; 12g T1
  boundary-chain, 2026-12-21: two +0 builds of images that never linked it; 12g arena,
  2026-12-16.) And `diff` says beside a +0 when no function of the changed files is linked in
  that image. (Hyper-V lanes 1 to 4, 2026-12-31: the fourth such +0.)
- [ ] **D10.** One line per image: `.text`, Berkeley text, data, bss and `.efi` size, with
  `--against REF` for before and after in one table, and a `diff --summary` of the section
  deltas and the ten largest symbol changes only (`footprint.py report BINARY...` prints
  section sizes per binary today). (From the 12d Intel NICs self-review, 2026-12-14, as
  tools/footprint/sizes.py; also 12d web-app router, 2026-12-14; 13j E6, 2026-12-14, as
  tools/size/image_sizes.py `--compare`; tools batch 5, 2026-12-15; 12g (i3) lists and
  bitmaps, 2026-12-16.)
- [ ] **D11.** Attribution: a library's share of an image from the link map
  (tools/footprint/by_library.py), text bytes per namespace, `footprint.py report
  --component NAME` (a component's text by object and symbol), `diff --group` subtotals
  by feature; `map_sizes.py` promoted from `research/cxx-exceptions-rtti-noos/` to
  `tools/footprint/`. (From the 13j E4 self-review, 2026-12-13; also 13j E5, 2026-12-13;
  12d web-app router, 2026-12-14; 12d json, 2026-12-15; 12g /now JSON, 2026-12-16.)
- [ ] **D12.** Names folded so a diff is short: `diff --by-template` groups a diff's
  symbols by template (a doubled instance, QUIC's second `tls::server`, shows as one
  line), and `--fold-renames` pairs symbols that differ only in a config-namespace suffix.
  (From the web::h3 batch self-review, 2026-12-22; also 12g page-heap chunks,
  2026-12-16.)
- [ ] **D14.** `footprint.py diff` ignores the throwaway-credential arrays each configure
  regenerates (`web_app::credentials::intermediate`, `leaf`). (From the network-headers
  split self-review, 2026-12-14.)
- [ ] **D15.** `footprint.py bss IMAGE [--top N] [--match RE]`: the largest static
  objects. (From tools batch 5, 2026-12-15: the 0113 record took every figure from `nm`
  by hand.)
- [ ] **D16.** `footprint.py absent NAMESPACE -p PRESET IMAGE` reads the `.efi` and the
  `.map` as well; on an ELF, `footprint.py check IMAGE --forbid REGEX` does it already.
  (From tools batch 5, 2026-12-15: the `parse` worker ran `nm` on three files.)
- [ ] **D17.** A runtime and link-selection report taking a preset, target, binary and map
  paths and an expected capacity: the generated option order and final GC selection,
  whole-archive ranges, wrap providers, archives, retained members, capacity symbols and
  sections. Symbol presence alone does not prove coverage. (From the M5 trace-lifetime
  self-review, 2026-12-19; also no-GC probe, 2026-12-19.)
- [ ] **D18.** A code-size proxy without an image build: compile one image source (as
  `hello.cpp`) against an overriding include directory and report its symbols, so a
  prototype's cost reads in seconds. (From tools batch 5, 2026-12-15, 12d's analysis.)
- [ ] **D19.** tools/footprint/symbols.py: an image's symbol-table size, raw and
  front-coded. (From the exception-traces research self-review, 2026-12-14.)
- [ ] **D22.** `footprint.py diff --changed`: diff only the images whose sources include a
  header the branch changed. (From the RTC time-quality self-review, 2026-12-16.)
- [ ] **D23.** tools/size/stack_usage.py: per-function stack frames at a preset's flags,
  to back READMEs' stack claims. (From the charconv review self-review, 2026-12-15.)
- [ ] **D24.** tools/footprint/runtime_bytes.py. (From the 13j E6 self-review,
  2026-12-14.)
- [ ] **D25.** `check.py list --footprint NAME`: the footprint tests that measure a
  component, generated ones (`vtr_library(FOOTPRINT ...)`) included, and whether each
  has a byte budget or only require and forbid lists. (From the 11b held-response
  self-review, 2026-12-21.)
- [ ] **D26.** `footprint.py same --bytes`: compare two images byte for byte (`--same`
  compares sections and symbols only). (From the 11b app buffer waits self-review,
  2026-12-21.)
- [ ] **D27.** No gate passes `--max-text` yet: a budget on a program that opts out of
  the `raise` hook (hello-web's images, an example's), set from its measured `.text` plus
  a margin. (From the 12d error-handler self-review, 2026-12-14; needs the images built.)
- [ ] **D29.** `footprint.py targets [-p PRESET]`: the image and program names `diff`
  accepts, and `diff` refuses any other before it builds, with the names nearest to it.
  (From the M5 HTTP-versions self-review, 2026-12-23; also 12r every core of an image,
  2026-12-29.)

Done:

- [ ] **D32.** `footprint.py diff --symbols --group NAME=RE`: one total per symbol group,
  such as the hot and the cold paths, instead of summing the matched symbols by hand.
- [ ] **D33.** `footprint.py diff` prints the call and inlining changes of its largest
  changed symbols on the first run: three of five 4-to-5-minute diffs bought what one
  `--disasm` read would have shown. (12g hwnet, 2026-12-24.)
- [ ] **D34.** `footprint.py diff --symbols` tags each line with its section (text,
  rodata, data, bss): half of hello_web's +72 KB was one `.bss` static, found only from
  the section totals. (12g display, 2026-12-24.)
- [ ] **D36.** `footprint.py diff --section NAME` gives a named section's bytes (`.vtrn`, the
  name table), and the diff prints where the base build's images are kept. (From the 12g
  leftovers 3 self-review, 2026-12-27.)
- [ ] **D35.** `footprint.py diff` warns, or fails, when the sources it builds change
  during its run: a diff spoiled by an edit mid-build was taken for the batch's cost. (11
  h2 fixes, 2026-12-25.)
