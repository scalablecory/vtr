# 0264: Headroom is a stage of its own, behind any effect that boosts

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 13d (section 6)
- Governs: `libraries/media/audio/`, `hal/windows/audio-effect-windows/`,
  `examples/contour-windows/`, `examples/contour-wav/`, `examples/website/`

## Context

Contour raises the bass by up to 15 dB, and a program's sound is often at full scale
already. So `contour-windows` first turns everything down by as much as the loudest pitch
goes up (decision 0260 item 8): 12.0 dB at `orange`. The voices are that much softer, also
for a song that would have needed less. The owner listened to four ways out on a page of
their own songs and chose the one called Z there:

> "Contour should have Z as a mode optionally. this seems like something handled via
> another library though - Contour flows floating point into that, and that thing applies
> the -3dB + smooth reduction if more is needed. no need to "remember"." (the owner,
> 2026-12-26)

Z on the page: 3 dB down at the start; when more is needed, all of the sound sinks by
about 1 dB a second until it fits.

## Alternatives

- **`with_room(effect, way)`**, an effect that holds another, with four ways, what it had
  needed kept in the output's store, and a question that a program asks the running
  effect. It was built on this branch and taken out before any merge: the owner wants one
  way, nothing remembered, and a part that need not know who boosts. With it went the bass
  that gives way in place of the voices, a knob that chooses among names, and the room of
  now in `contour status`; nothing else used them. The commits are in the history
  (06b92f09b to 3a558f3f8, undone by 9d819917f).
- **A component of its own.** It would hold one header that needs `audio` and nothing
  else, as `limiter` does, and a program without it takes nothing from it either way.
- **Only the limiter.** `limiter` already brings anything below its ceiling, within
  milliseconds. With 9 dB over full scale at every beat it pumps, which is the sound that
  this is there to avoid.

## Decision

- **1. An effect like any other,** `headroom` in `audio`, which goes behind whatever
  boosts. It takes samples that may be over full scale and knows nothing of what made
  them:

  ```cpp
  audio::chain loud{audio::stereo(48000), contour::moving{.bass = 0.8}, audio::headroom{},
                    audio::limiter{}};
  ```

- **2. What it promises.** It begins `begins` down (3 dB) and stays there while the sound
  fits. When a peak goes over full scale, all of the sound sinks by `a_second` (1 dB a
  second) until that peak would have fitted, and stays. **Its level never comes up while
  something plays.** After 2 s of a pause (below -60 dB) it is at `begins` again. It adds
  no delay, and remembers nothing beyond that. It goes down by 24 dB at most: a boost
  seldom needs more, and 10 ms of rubbish from a broken program would else make everything
  after it inaudible. What needs more than 24 dB stays over full scale for as long as it
  lasts, and is the limiter's work. The page had no pause, since each of its songs began
  anew, and no end to the sinking; 2 s, -60 dB and 24 dB are Claude's.
- **3. What it costs: it does not hold the first peaks.** Until it has sunk far enough,
  samples over full scale go on to what follows: `limiter`, or on Windows the one that
  Windows has (decision 0254 item 10). At 3 dB, the middle one of 37 records with much
  bass is 4.7, 7.1 and 8.8 dB over at first with `yellow`, `orange` and `red`, so that
  takes 5 to 9 seconds. The owner heard this on the page, with a limiter of ours in the
  place of Windows'. The README names a chain that ends without a limiter as a hazard.
- **4. Both numbers are settings,** and at 0 and 0 it changes no bit, which is how a
  program with a fixed chain has it off. A changed setting begins anew, with a glide of
  0.2 s.
- **5. Contour needs no new form.** The library's `contour::moving` adds its boost with
  the voices at 0 dB, and never made room itself. That gain is `turned_down` in
  `contour-windows`, and in this mode it stands at 0 dB. So a turned knob changes the bass
  and not the voices, and the dip while a knob is turned (10 ms down, half a second, up
  again) is gone. The filters then go up to 1.45 dB over their new setting for some
  milliseconds, which `headroom` and the limiter take as any other peak.
- **6. Two modes in `contour-windows`,** a switch behind the knobs. The first is as
  before, bit for bit, and is the default. A listener types (proposed words):
  - `contour level steady`: there is always room for the loudest bass, and the level never
    changes;
  - `contour level loud`: everything begins louder, and gets a little softer when a song
    needs it.

  `contour status` says which one is set, not where the level is now. The effect writes
  nothing.
- **7. A change in the volatile part of the store is no setting.** Windows says for each
  change which of the output's three stores it was in. The mark that a sound has played is
  in the volatile one, and the effect no longer reads its settings anew for it.
- **8. Open: a tighter fixed room for the movement,** 16.2 and 17.3 dB in place of 18.5
  and 19.5 at `orange`. It waits for the owner, and concerns `steady` alone.

## Consequences

- Any boost has it: the guide's program puts a shelf in front.
- A record begins up to 9 dB louder than today and sinks for some seconds, by up to what
  the full room is now. So a loud record ends about where it is today, and a song that
  streams softer stays louder.
- With a strength below 1, `audio-effect` mixes the sound as it came behind the chain.
  Neither part is then over full scale once the level has sunk, so their mix is not
  either; it sinks a little more than the mix alone would need.
- Revisit it if Windows' own limiter sounds bad with the first beats: then `limiter` ends
  the chain on Windows, for 1.8 ms of delay.

## Evidence

Room needed at full level, in dB, still (2026-12-26, a measuring program of this session
over songs that are not in the repository; the website's two songs, and 37 with much
bass):

| | `orange` |
|---|---|
| the full room | 12.0 |
| the website's two songs | 10.7 and 11.7 |
| 37 songs, the middle one and the highest | 10.1 and 11.7 |

What is over full scale at first for the middle one, from 3 dB down: 4.7 at `yellow`, 7.1
at `orange`, 8.8 at `red`.

In the virtual machine (2026-12-26, `winvm.py`, the part "contour.exe: its loud level"): a
voice at -12 dB on the left, and on the right a 50 Hz note at -3 dB, struck each half
second, with bass 0.8. The voice was 3.0 dB down as it began, 8.7 when the beats had had
their room, and 3.0 again after a pause of 3 s in the same sound, as the effect computes.
With bass, movement and back turned while a tone played, it stayed 3 dB down.

The first beats, up to 5.7 dB over full scale, into Windows' own limiter, beside the
page's stand-in (`limiter` with a ceiling of -0.1 dB) for the same sound:

| | Windows' | the page's |
|---|---|---|
| the highest sample | -0.1 dB | -0.1 dB |
| the voice goes down with the first beat by, at most | 6.3 dB | 5.8 dB |
| how far down it still is 0.2 s after the blow | 3.8 dB | 1.4 dB |
| and 0.4 s after it | 0.4 dB | 0.5 dB |
| harmonics of the note, against it | -35.6 dB | -38.8 dB |

So Windows' limiter turns down as far and as fast, and comes back more slowly: beside each
beat the voices dip for about a third of a second, not a fifth. After 6 s, when the level
had sunk, both did nothing. One pitch and one level were tried, and nobody has listened to
Windows' one.
