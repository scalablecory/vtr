# Changelog

## Unreleased

- `with_room`, in a header of its own: an effect that makes something louder gets the room
  that it can need, or what the music needs (`remembers`, `sinks`, `gives_way`, `chosen`,
  or a way of the program's own). `room` and `with_less` of a filter, and `needed_by` for
  a whole sound (decision 0264). Its hazard: a way that learns is late.
- `chain::running<0>()`: by its place too.
- `chain::turned`: how far a band that is held back is down now, for a display.
- `chain::running`: what runs for an effect, to read more of it than that.
- `changing_sections::changing`: whether filters that were asked for are still on their way,
  for an effect that is made of more than sections.
  Usage guide unchanged: this and `running` are for the author of an effect and its display.
- `config_of`: a `held_band` as `audio-dynamics` takes it, for a cascade of your own.

## 0.1.0 — 2026-12-24

Experimental. The first version (decision 0247 items 1, 12, 13, 16, 17 and 19): filters, a
gain, a compressor and a held band by name, `chain` for a sound that plays, `chain_for`
for the form of a file, `apply` for a sound in memory. Settings change without a click.
`player` plays sounds in memory and fades between them. `loudness_of` and `true_peak_of`
measure a whole sound. `duck` makes room for a voice. `limiter` holds a ceiling, `to_rate`
changes the sample rate, and `player` takes sounds of any rate, or with `same_rate` of its
own (items 23 to 25 and 27). Its hazards: your own effects run on the audio thread, a
chain that is louder than full scale, a chain is a type, a compressor with a time of 0
follows the wave, a limiter holds only what comes before it, the default player links 60
KB, a fade between two like sounds gets louder.
