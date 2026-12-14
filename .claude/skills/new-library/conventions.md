# Conventions for new code

One way to do each recurring job. New components follow this table; an existing one is
converted when it is next opened for other work, not for its own sake. The tree holds
other variants (the 2026-12-13 workability review, AW-25, counted them); don't copy a
variant from a neighbour because it is nearby.

| Job | Convention |
|---|---|
| Errors | Decision 0096. An `enum class error` per library, in its namespace, with its `error_domain` and a tested mapping from each value to one `vtr::errc` and one kind. Failures throw that kind through `vtr::raise` with the library's value as the detail; outcomes are `std::optional`, an outcome enum or `std::expected` over outcomes only (item 12); line-rate input stays a value. Each public function that throws ends its comment with `Throws:` (item 13); the README has `### Errors` (item 14). Until 13j's E8 lands `vtr/core/failure.hpp` nothing throws: a failure is returned through `template <class T> using result = std::expected<T, error>;`, its comment saying which values are failures under item 4. Never `bool` plus an out-parameter or a `bool failed` field. |
| Configuration | A `<thing>_config` struct, copied into the object. A constructor that borrows instead says "must outlive" in its comment. |
| Configuration validation | `[[nodiscard]] bool valid() const noexcept` (or a free `valid(const X&)`) beside every public `*config` struct, saying which values it refuses, and tested; the constructor or `start()` refuses an invalid one (it throws `invalid_argument`, decision 0096; it returns the error until 13j's E8). No silent clamping. Checked by `check_release.py` (`config-valid`). |
| Statistics | Owned by the object, a `<thing>_stats` struct read by `stats() const`. Each counter's comment says what increments it. |
| Exhaustion and "a timer could not be armed" | Policy, not style: `plan/rules.md`. Arming a timer cannot fail (decision 0093). |
| Register access in drivers | Typed registers and fields (`.claude/rules/drivers.md`); a register with mixed access lists its fields. |
| Device model | `tests/<dev>_model.hpp`, type `<dev>_model`, options `<dev>_model::options`. Its header lists what is modelled, the fault switches and the independent check (QEMU, a datasheet table). |
| Test fixture type | `fixture`. |
| Test, benchmark and fuzz file names | Derived from the component name, dashes as underscores: `tests/<name>_test.cpp` or `tests/<name>_<topic>.cpp` (checked by `check_release.py`, `test-files`), `benchmarks/<name>_bench.cpp`, `fuzz/<input>_fuzz.cpp`. Never `tests/test.cpp`: a file name in a log must identify the component. |
| Fuzz seed corpus | `fuzz/<target>_corpus/` for each target (`libraries/net/http/fuzz/` has five). One target alone may use `fuzz/corpus/`. |
| Mutation specs | `tests/mutations.json`, a list run by `tools/mutate.py --spec` (`libraries/net/http2/tests/mutations.json`). |
| Python test drivers | `argparse`; an unknown flag fails. |
| Type names | snake_case, as the standard library. |
| Public names | Unused anywhere else in the tree: `tools/check.py list NAME` before naming a public type, header or test. |
