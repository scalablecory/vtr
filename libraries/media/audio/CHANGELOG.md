# Changelog

## 0.1.0 — 2026-12-24

Experimental. The first version (decision 0247 items 1, 12, 13, 16, 17 and 19): filters, a
gain, a compressor and a held band by name, `chain` for a sound that plays, `chain_for`
for the form of a file, `apply` for a sound in memory. Settings change without a click.
`player` plays sounds in memory and fades between them. `loudness_of` and `true_peak_of`
measure a whole sound. `duck` makes room for a voice. Its hazards: your own effects run on
the audio thread, a chain that is louder than full scale, a chain is a type, a compressor
with a time of 0 follows the wave, a fade between two like sounds gets louder.
