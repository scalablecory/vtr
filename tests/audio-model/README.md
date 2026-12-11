# Audio contract verification model

This is a **test-only** model, not an installed DSP/math library, a complete
streaming scheduler, or a calibrated ZO preset. Reusable production primitives
still belong in independently shipped components. No application links this code.

`smartvektor_model_test.cpp` tests explicit caller-backed typed state/frame scratch,
frame-atomic float32 conversion, partial progress, EOF/tails, failure and selected
allocation constraints. Borrowed coefficient/state/scratch spans must stay alive
and immutable/exclusive as appropriate; the model is single-threaded. It has no
runtime coefficient designer, planar adapter, lookahead or automation queue.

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
[verification report](../../research/projects/smartvektor/software-verification.md).
