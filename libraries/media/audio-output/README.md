# audio-output

Status: experimental (0.1.0). Decision 0296. [Usage guide](USAGE.md).

Names: target `vtr::audio-output`, include `<vtr/audio_output/...>`, namespace
`vtr::audio_output`.

Defines a hosted presentation boundary for clients that send interleaved float samples to
an audio endpoint. The request fixes sample rate and channel count exactly. The callback
receives a positive whole-frame span no longer than the negotiated maximum; callback spans
may vary. It runs serially on the endpoint thread and must be bounded, nonallocating and
nonlocking. Statistics are atomic snapshots. Stop prevents new callbacks and waits for the
one callback already in flight; its timeout bounds endpoint waits, not that callback.

`output.hpp` defines request, format, callback, lifecycle, stop outcomes and statistics.
`error.hpp` maps every component error through the VTR error domain. The deterministic
`testing/simulated_output.hpp` supports portable contract and recovery tests.

This is a hosted presentation service for clients. It does not define a general no-OS audio
I/O abstraction: the no-OS Momentum server has no presentation or device stack.

## Files

- `include/vtr/audio_output/output.hpp`: format, callback, lifecycle and statistics contract.
- `include/vtr/audio_output/error.hpp`: VTR error-domain mapping.
- `include/vtr/audio_output/backend_support/callback_gate.hpp`: atomic callback admission.
- `include/vtr/audio_output/testing/simulated_output.hpp`: deterministic contract endpoint.

## Ownership, cancellation, allocation

The caller owns callback context and keeps it alive through stop. The backend owns its
preallocated callback block and invokes no callback after stop returns. Open reports only
`no_device` and `unsupported_format`; invalid, state and I/O failures throw VTR errors.
Xrun counts are reported only by backends that can observe them.

## Not supported

Mixing, resampling, audio capture, endpoint selection, device enumeration, and a general
no-OS presentation or device I/O implementation.

Untrusted input: none.

Footprint gate: `audio_output_test`.

## Verification

`audio_output_test` checks all error mappings, negotiation outcomes, callback frame bounds,
variable blocks, counters and lifecycle failures. The first example and benchmark exercise
the portable contract with the deterministic endpoint. Linux integration is in
`hal/linux/audio-linux`.
