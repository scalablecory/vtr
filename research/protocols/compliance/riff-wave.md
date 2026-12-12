# RIFF/WAVE uncompressed audio profile

2026-12-11. Scope: little-endian RIFF/WAVE PCM8/16/24/32 and IEEE float32/64;
matching-valid-bit WAVEFORMATEXTENSIBLE. Incremental preamble/trailer scanner,
caller-managed payload and known-size header writer. Missing fact and legacy
float fmt16 are tolerated on input. Sources/alternatives: decision 0061.

Scoped functional tests, five component gates, fuzzing, independent review and
22 compile-valid mutation checks pass; see the
[validation report](../../projects/smartvektor/wav-example.md). Status remains
partial solely for the new libraries' required first quiet performance baselines.

| # | Section | Level | Requirement | Status | Code | Test |
|---|---|---|---|---|---|---|
| 1 | RIFF chunks | MUST | little-endian lengths exclude headers/padding, enclosing bounds enforced | partial: quiet baseline pending | `reader` | "wav: unknown odd chunks and following payload are not consumed"; "wav: truncation chunk overflow and invalid formats are rejected" |
| 2 | fmt | MUST | channels, rate, alignment and byte rate agree | partial: quiet baseline pending | `reader` | "wav: truncation chunk overflow and invalid formats are rejected" |
| 3 | extensible fmt | MUST | subformat GUID, valid/container bits and channel mask agree | partial: quiet baseline pending | `reader` | "wav: extensible GUID valid bits mask and empty unknown chunks are bounded" |
| 4 | data | MUST | integral frames, variable preamble, duplicate-data rejection and trailer pad | partial: quiet baseline pending | `reader` | "wav: payload handoff validates trailer bounds padding and duplicates" |
| 5 | output | MUST | RIFF/fmt/data sizes, extensible fmt and float fact | partial: quiet baseline pending | `write_header` | "wav: all output formats parse in every split with bounded windows"; `smartvektor_wav_cli` |
| 6 | PCM encoding | MUST | offset-binary8, signed16/24/32 little-endian samples | partial: quiet baseline pending | `decode` | "audio-sample: every PCM16 code decodes against exact rational scale"; "audio-sample: all encodings roundtrip endpoints and signed PCM24" |
| 7 | float encoding | MUST | float32/64 with explicit nonfinite/range policy | partial: quiet baseline pending | `decode` | "audio-sample: rejects block faults before any output and clips only explicitly" |
| 8 | extensions | optional | compressed, RF64, RIFX, wavl, arbitrary valid-bit packing | not offered | none | none |
