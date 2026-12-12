# Audio contract verification model

These are **test-only adapters** around the independently shipped experimental
`signal-filter` section kernel. They are not a complete streaming scheduler or a
calibrated ZO preset. No application links these adapters.

`frame_filter.hpp` handles caller-backed typed state, frame admission and atomic
float32 conversion. `stream_driver.hpp` handles progress, explicit lifecycle and
bounded drain. `crossfade_filter.hpp` is an optional two-bank policy: its query
reports twice the state/scratch, while ordinary frames carry no transition bank.
`replace_reset` explicitly resets state; `transition_to` runs a cold-target fade,
uses old/new output exactly on its first/last frame and rejects overlapping
requests. Duration counts rendered frames, including drain, once per frame rather
than per channel. Empty/backpressured calls do not advance it.

Equal-valued transitions adopt the replacement table and preserve state. Completed
fades release the old table; terminal drain/reset cancels an unfinished target.
The active table remains borrowed until replacement/unbind. Coefficients must stay
immutable throughout their borrow. History projection is a separate kernel
primitive, with an excited-DC comparison that exposes the cold bank's settling dip.

`smartvektor_model_test.cpp` tests explicit caller-backed typed state/frame scratch,
frame-atomic float32 conversion, partial progress, EOF/tails, failure and selected
allocation constraints. Borrowed coefficient/state/scratch spans must stay alive
and immutable/exclusive as appropriate; the model is single-threaded. It has no
runtime coefficient designer, planar adapter, lookahead or automation queue.

One cross-component test additionally watches the public WAV/sample-conversion,
coefficient-preparation and cascade path for C/C++ allocation while processing
excited stereo blocks. The hosted [WAV example](../../examples/smartvektor-wav/README.md)
uses those public components; it does not link the private adapters here.

`reference.hpp` is generated at 80 decimal digits from hypothetical circuit values
by `research/projects/smartvektor/time_domain.py --emit-cpp`. The oracle's expanded
recurrence and the candidate's factored realization differ; the physical circuit
assumptions remain shared. Pinned generation/verification uses decision 0034.

Build/run through the repository wrapper:

```sh
python3 tools/check.py build smartvektor_model_test
python3 tools/check.py test smartvektor_model_test
python3 tools/check.py build -p linux-clang smartvektor_model_test
python3 tools/check.py test -p linux-clang smartvektor_model_test
python3 tools/check.py build -p linux-asan smartvektor_model_test
python3 tools/check.py test -p linux-asan smartvektor_model_test
python3 tools/mutate.py --spec tests/audio-model/mutations.json
```

The C allocation wrapping is for the hosted Linux test target; the positive controls
prove the instrumented routes execute in optimized builds. Full commands, observed
results, test-scope limits and independent review are in the
[baseline report](../../research/projects/smartvektor/software-verification.md)
and [refactor evidence](../../research/projects/smartvektor/code-refactor.md).
