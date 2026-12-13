# time

Timekeeping algorithms: how time is represented, measured, estimated and steered, for the
GPSDO and its NTP and PTP servers. Each library's README cites the decision records
behind it; the designs are `design/hardware/gpsdo.md` and
`design/hardware/gpsdo-hat-protocol.md`. Not the `time` library (`libraries/core/time`:
clocks, durations and timers), which every library uses.

| Library | What it is for |
|---|---|
| [`timebase`](timebase/README.md) | Exact time representation: device time, timescales, protocol formats, maps between clock domains |
| [`stability`](stability/README.md) | Time-stability statistics (Allan and related deviations) computed exactly with integers |
| [`robust`](robust/README.md) | Streaming statistics for filtering measurements and judging clock sources |
| [`estimation`](estimation/README.md) | Clock state estimation: Kalman filters in UD form and their models |
| [`servo`](servo/README.md) | Control for disciplining: PI controllers and loop gains, independent of what is steered |
| [`oscillator`](oscillator/README.md) | Oscillator stability now, the choice of oscillator per averaging time, a frequency model (offset, aging, temperature) |
| [`gpsdo`](gpsdo/README.md) | The GPS-disciplined oscillator: PPS captures to a disciplined oscillator, holdover, a judged GNSS source |
| [`clocksim`](clocksim/README.md) | The simulated twin of the GPSDO's physics, against which every algorithm above is tested |
| [`nmea`](nmea/README.md) | NMEA 0183 and the receiver's proprietary sentences |
| [`hatproto`](hatproto/README.md) | The GPSDO HAT's host protocol: SPI frames and `$PVTR` sentences, used by both ends |

## How they depend on each other

`a <- b` means b depends on a; everything also uses `core/` (`core`, `wide`, `fmath`,
`linalg`):

```text
timebase    <- gpsdo
stability   <- oscillator, gpsdo
robust      <- gpsdo
estimation  <- servo, oscillator, clocksim, gpsdo
servo       <- gpsdo
nmea, hatproto: nothing in the area
```

Outside the area, `ntp` (`libraries/net/`) uses `timebase` and `estimation`.

## Shared conventions

- **Exact where it can be.** Times and the integer statistics are exact (`wide`); a
  conversion that must round rounds to nearest and says so.
- **Floating point is tested against a higher-precision reference** (`long double`,
  mpmath through `tools/reference/`), and its results must not change with FMA: these
  are the `linux-fma` preset's numeric tests.
- **Independent of hardware.** Every algorithm takes samples and time as values; the
  HAT's drivers (`hal/ti`, `hal/sciosense`, `hal/skyworks`, `hal/rp2350`) and its
  firmware (`platforms/rp2350-gpsdo-hat`) supply them.
- **Twin first.** A disciplining, holdover or integrity algorithm is tested against
  `clocksim` with fixed seeds before any hardware exists.
