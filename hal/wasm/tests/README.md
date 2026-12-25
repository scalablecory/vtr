# wasm tests

The evidence behind the Verification summary in `../README.md`. Mutations are in
`mutations.json`; those of the browser tests are proven on the preset `wasm`.

A browser test is a page: it reports a text, which is compared with a file
(`tools/browser/run_page.py`, `vtr_browser_test` in `cmake/vtr-wasm.cmake`).

## wasm_module_test (hosts)

- The 128-bit product, of words at their limits and of 10,000 random pairs, against the
  compiler's own.
- `text_buffer`: a text of its whole size, a part of itself as the answer, no text; one byte
  too many panics both ways.

## wasm_probe_test

`probe.cpp` and `probe_test.html`:

- The constructors run once, before the first call and not again at the next.
- `memmove` over itself in both directions, `memcpy`, `memset`, `memcmp` with bytes above
  127, and `strlen`, called through pointers.
- Text of zero bytes, of the whole buffer in two-byte characters, one byte more, and a
  character that half fits.
- A panic's message and file; that the module then takes no call; a full stack; a file that
  is not there; an export that is not there, after which the module still answers.

## wasm_greeting_test

`examples/greeting.html` in a frame: the first greeting, then a name with an accent, no name
and a name that is too long, typed into its field.

## wasm_throws_refused, wasm_catches_refused

`throws.cpp`, linked as `vtr_wasm_module` links: the linker's error is the sentence that
names decision 0238.
