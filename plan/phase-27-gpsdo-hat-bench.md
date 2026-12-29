# Phase 27: The GPSDO HAT on the bench

The HAT of [phase 13e](phase-13e-gpsdo-hat.md) as a real board: ordered, populated, measured.
It follows phase 15's method and needs a Raspberry Pi to carry it.

**Reached when** its firmware passes its suites on the board and its stability is measured
against the twin's predictions.

## Items

### Bring-up on the bench (from phase 15) (from phase 13e)

Moved from phase 15 on 2026-12-17, one phase per hardware target: the HAT's own
bring-up. It follows phase 15's method (its introduction), and needs the owner's
go-ahead to send the files out and a Raspberry Pi to host the board (the Pi phases come
first, M13 to M16). The bench questions moved to phase 15's GPSDO HAT item on
2026-12-14 and came back with it.

- From phase 15, Microcontrollers:
  - [ ] The GPSDO HAT (phase 13e): order the board (sending the files needs the owner's
        go-ahead), populate it, and bring up its firmware. Answer the datasheet questions
        in its components' READMEs: AS6500, Si534x, the PIO timing, the LC99T's qErr sign
        and pulse, and the salvage OCXO's output and control range. Measure its stability
        against the twin's predictions.
        - From 13e's "For phase 15 (the bench)" (moved 2026-12-14): The datasheet
          questions in each component's README (AS6500, Si534x, the RP2350's PIO
          timing, the LC99T's qErr sign and pulse) stay open until the bench or the
          vendors answer. So do the OCXO's output type and control range on real
          salvage units.
- From phase 15, Precision time:
  - [ ] Precision time on real boards (phases 13 and 13k item 6):
        - PPS from a GNSS receiver over GPIO, and NIC timestamps;
        - real oscillators (crystal, TCXO, OCXO) measured and disciplined;
        - NMEA and UBX from a real receiver.
