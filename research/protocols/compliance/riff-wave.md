# RIFF/WAVE uncompressed audio profile

2026-12-11. Scope: little-endian RIFF/WAVE PCM8/16/24/32 and IEEE float32/64;
matching-valid-bit WAVEFORMATEXTENSIBLE. Incremental preamble/trailer scanner,
caller-managed payload and known-size header writer. Missing fact and legacy
float fmt16 are tolerated on input. Sources/alternatives: decision 0061.

| # | Section | Level | Requirement | Status | Code | Test |
|---|---|---|---|---|---|---|
| 1 | RIFF chunks | MUST | little-endian lengths exclude headers/padding, enclosing bounds enforced | partial: gates pending | `reader` | "wav: unknown odd chunks and following payload are not consumed"; "wav: truncation chunk overflow and invalid formats are rejected" |
| 2 | fmt | MUST | channels, rate, alignment and byte rate agree | partial: gates pending | `reader` | "wav: truncation chunk overflow and invalid formats are rejected" |
| 3 | extensible fmt | MUST | subformat GUID, valid/container bits and channel mask agree | partial: gates pending | `reader` | "wav: extensible GUID valid bits mask and empty unknown chunks are bounded" |
| 4 | data | MUST | integral frames, variable preamble, duplicate-data rejection and trailer pad | partial: gates pending | `reader` | "wav: payload handoff validates trailer bounds padding and duplicates" |
| 5 | output | MUST | RIFF/fmt/data sizes, extensible fmt and float fact | partial: gates pending | `write_header` | "wav: all output formats parse in every split with bounded windows"; `smartvektor_wav_cli` |
| 6 | PCM encoding | MUST | offset-binary8, signed16/24/32 little-endian samples | partial: gates pending | `decode` | "audio-sample: every PCM16 code decodes against exact rational scale"; "audio-sample: all encodings roundtrip endpoints and signed PCM24" |
| 7 | float encoding | MUST | float32/64 with explicit nonfinite/range policy | partial: gates pending | `decode` | "audio-sample: rejects block faults before any output and clips only explicitly" |
| 8 | extensions | optional | compressed, RF64, RIFX, wavl, arbitrary valid-bit packing | not offered | none | none |
