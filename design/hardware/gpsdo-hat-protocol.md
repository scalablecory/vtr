# GPSDO HAT: the host protocol

Item D-3 of `plan/adhoc/gpsdo-hat.md`. How the HAT's RP2350 and the Raspberry Pi talk:
which signals and links, the text sentences added to the receiver's NMEA, the binary
frames, and what the cross-timestamp messages mean. The pins are in the hardware
profile, `design/hardware/gpsdo-hat.md`. Status: draft, decided on the branch under the
owner's delegation (2026-12-12); the codec is item L2.

## Links
| Link | Direction | Carries | Why |
|---|---|---|---|
| UART | both | Receiver NMEA, forwarded whole; the HAT's `$PVTR` sentences; text commands from the Pi | gpsd, chrony and any NMEA reader work unchanged, and proprietary sentences are ignored by readers that do not know them |
| SPI, with an attention line | Pi master, HAT slave; attention HAT to Pi | Binary frames: per-second records, cross-timestamps, stability tables, configuration, firmware update | Full-rate binary data without disturbing the NMEA stream; works on the Pi 3B, 4B and 5 (the 3B has one full UART only) |
| PPS lines | HAT to Pi GPIO | GNSS PPS, OCXO PPS, ensemble PPS | `pps-gpio` on the Pi, and the Pi's own timestamps of the same edges the HAT reports on |
| Pi clock | Pi GPIO to HAT | The Pi's clock output (GPCLK) | Measured by the HAT: the Pi's oscillator as an ensemble member, and the scale of the cross-timestamps |
| Marker | Pi GPIO to HAT | An edge the Pi raises at a time it brackets in its own counter | A labelled correspondence between the Pi's counter and ensemble time (below) |

The UART is 115200 baud, 8N1, by default, changeable to 230400, 460800 or 921600 by
command. The SPI runs in mode 0 at up to 10 MHz.

### Why a separate binary link
Mixing binary frames into the UART would break readers that expect NMEA only, and
NMEA's 82-character sentences are a poor fit for stability tables and firmware images.
The text sentences carry what a plain NMEA consumer can use. The binary link carries
everything, so the Pi's daemon (item U6) reads only SPI.

## Text sentences (UART)
Proprietary sentences start `$PVTR` (NMEA's form for a proprietary sentence is `$P`
followed by a three-letter manufacturer code; `VTR` is not a registered code, so a
reader that knows another device's `VTR` sentences could misread these: none is known).
Each is a complete sentence with its checksum, written between receiver sentences,
never inside one. Times are UTC, as NMEA's are.

| Sentence | When | Fields |
|---|---|---|
| `$PVTRT` | Once a second, after the receiver's sentences for that second | UTC time and date of the second's PPS edge; mode (W warm-up, A acquire, L lock, H holdover, R recovery); offsets from ensemble time of the GNSS PPS, OCXO PPS and ensemble PPS edges, in ns with 3 decimals; ensemble time uncertainty, 1 sigma, ns |
| `$PVTRS` | Every 10 s and on any change | Mode; GNSS state (fix, satellites used, receiver reset count); holdover estimate (expected error after 1 h, ns); OCXO temperature; control codes (coarse, fine); alarms |
| `$PVTRX` | Once a second when the Pi clock is measured | UTC second; the Pi-clock count when that second began in ensemble time, as an integer count and a fraction of a cycle (6 decimals) |
| `$PVTRC` | Pi to HAT, and the HAT's reply | A command name and its arguments; the reply repeats the name with `OK` or an error |

Text commands cover what a terminal user needs: baud rate, which outputs are enabled,
the antenna cable delay, enter or leave survey, save configuration. The full
configuration is in the binary link.

### Text field formats
Fixed by the codec (item L2, `libraries/time/hatproto`, `vtr/hatproto/text.hpp`):

- **Checksum and length.** NMEA's: the XOR of every character between `$` and `*`, as
  two hex digits (written upper case, read in either case), then CR LF; at most 82
  characters from `$` to LF. No field holds NMEA's reserved characters
  (`$ * , ! \ ^ ~`) or anything outside printable ASCII.
- **Time and date.** `hhmmss` (seconds 00 to 60; 60 is a leap second), then, in
  `$PVTRT` only, `dd,mm,yyyy` as three fields, as `ZDA` writes them (unambiguous, unlike
  `RMC`'s two-digit year).
- **Mode.** One letter: `W`, `A`, `L`, `H`, `R`.
- **Nanoseconds.** Decimal with exactly three decimals, rounded half away from zero from
  the scaled-nanosecond value, a `-` only when the rounded value is nonzero
  (`-0.000` is never written). The text range is below 10^7 ns (10 ms): a value whose
  magnitude rounds to 10^7 ns or more, and a value the HAT does not have (an edge not
  seen), is an empty field. The binary link carries the full range. This bound keeps the
  longest `$PVTRT` at exactly 82 characters.
- **`$PVTRT`**: `$PVTRT,hhmmss,dd,mm,yyyy,M,gnss,ocxo,ens,unc*CS`, the three edge
  offsets and the 1-sigma uncertainty in ns.
- **`$PVTRS`**: `$PVTRS,M,fix,sats,resets,holdover,temp,coarse,fine,alarms*CS`: fix as
  `GSA`'s (1 none, 2 2D, 3 3D); satellites used, two digits (00 to 99); receiver resets
  since start (0 to 65535); the holdover estimate in ns (empty if none); OCXO
  temperature in degrees Celsius with three decimals, -100.000 to 200.000 (empty without
  a sensor reading); the coarse and fine control codes in decimal; the HAT's alarm bits
  as eight hex digits (bit 0 antenna fault, 1 no GNSS PPS, 2 control at a rail,
  3 temperature out of range, 4 holdover past its budget). At most 76 characters.
- **`$PVTRX`**: `$PVTRX,hhmmss,count,0.ffffff*CS`: the Pi-clock count in decimal and
  the fraction of a cycle rounded to six decimals in its own field; a fraction that
  rounds to 1 carries into the count (`41` and 0.9999999998 is written `42,0.000000`).
- **`$PVTRC`**: `$PVTRC,NAME[,arg]...*CS`: the name is 1 to 16 of `A-Z` and `0-9`, then
  up to eight arguments, each possibly empty. The checksum is required. The HAT's reply
  repeats the name with `OK`, or with `ERR` and a reason. Commands: `BAUD,<rate>`
  (115200, 230400, 460800 or 921600), `OUTPUT,<PVTRT|PVTRS|PVTRX|OCXO10M|ENS10M>,<ON|OFF>`,
  `DELAY,<ns>` (how late the GNSS PPS is measured, the antenna's cable for the most part:
  decimal ns, 0 to 100000), `SURVEY,<START|STOP>`, `SAVE`. A terminal user needs a tool to
  append the checksum: `hatproto_say`, an example of `hatproto`. A line that is damaged is
  not answered, and neither is an answer that comes back from a terminal that echoes. The
  answer to `BAUD` still has the old rate, and everything after it the new one. The reasons
  are words for a person: `bad argument`, `unknown command`, and `this firmware cannot do it
  yet`, which is today's answer to `SURVEY`, `SAVE` and the two 10 MHz outputs. So a setting
  lasts until the board starts again.

## Binary frames (SPI)
Every frame:

| Bytes | Field |
|---|---|
| 2 | Sync, `0x56 0x54` |
| 1 | Protocol version, 1 |
| 1 | Type |
| 2 | Sequence number (the reply carries the request's) |
| 2 | Payload length, at most 1024 |
| n | Payload |
| 4 | CRC-32C over everything from the version byte to the end of the payload |

Multi-byte fields are little-endian. A transaction is full duplex: the Pi clocks out its
frame (or idle bytes, `0x00`) and reads whatever the HAT has queued. The HAT raises the
attention line while a frame is queued, so the Pi does not poll. A frame with a bad CRC
or an unknown version is dropped and counted. The receiver finds frames by the sync
bytes, checks the version as soon as it arrives, the length (at most 1024) once the
header is in, and the CRC once the whole frame is; after a refused candidate it searches
again from the byte after that candidate's sync, so a frame behind a false sync in noise
is still found. A false sync whose header claims a long payload holds the frames behind
it until that many bytes have arrived (at most 1036): after noise, the Pi clocks idle
bytes while the attention line stays raised. An unknown type gets an `error` reply
(type unsupported), so a newer Pi tool can ask an older HAT. Unknown keys inside a
`config` frame are skipped, so fields can be added without a new version.

### Units
- **Time of day**: TAI seconds since 1970-01-01 TAI (signed 64-bit), the timebase of
  decision 0032; UTC and GPS time are converted at the edges.
- **Offsets**: PTP's scaled nanoseconds, signed 64-bit in units of 2^-16 ns (about
  15 fs; range +/- 1.4e5 s).
- **Fractional frequency**: signed 64-bit in units of 2^-64.
- **Uncertainties**: unsigned, in the same units as the value.

### Types
| Type | Name | Direction | Payload |
|---|---|---|---|
| 0x01 | `hello` | both | Board revision, firmware version and slot, receiver firmware version, capability bits |
| 0x10 | `epoch` | HAT | The second's TAI label; mode; for each ensemble member: present, phase and frequency against ensemble time with uncertainties, weight; for each output edge (GNSS, OCXO, ensemble PPS): offset from ensemble time |
| 0x11 | `cross` | HAT | Cross-timestamps of the second (below) |
| 0x12 | `stability` | HAT | One member's table: the statistic (ADEV, MDEV, HDEV, TDEV, TOTDEV), taus, values, confidence intervals; sent on request |
| 0x13 | `receiver` | HAT | The receiver's timing data not in NMEA: quantization error of the next pulse (if the receiver reports it), survey state, receiver alarms |
| 0x20 | `config` | both | Get or set: a list of key, length, value |
| 0x30 to 0x33 | `fw_begin`, `fw_chunk`, `fw_commit`, `fw_status` | Pi, with HAT replies | The RP2350 update (item U4): image length, SHA-256 and version; chunks by offset; commit; progress and result |
| 0x40 | `gnss_bridge` | Pi | Enter or leave the receiver update mode (item U5), with or without boot download mode |
| 0x7e | `ack` | HAT | Success for a request with no other reply |
| 0x7f | `error` | HAT | Code: bad CRC, unknown type, bad argument, busy, update failed |

## Payload layouts
Fixed by the codec (item L2, `libraries/time/hatproto`). Every field is fixed-width and
little-endian; `i` is signed, `u` unsigned, `f64` an IEEE 754 binary64. Every list has an
explicit count, which the decoder checks against the remaining length. Rules for all
types:

- A payload is exactly its fields: a decoder refuses one that ends inside a field
  (`truncated`), has bytes after its last field (`trailing`), carries a count over the
  list's maximum or one the remaining length disagrees with (`bad_count`), or a field
  outside the range stated below (`bad_value`; flag bytes are 0 or 1, reserved bits 0).
  Encoders refuse the same values, so every accepted payload has exactly one encoding
  (the fuzz target checks that decode then encode gives back the same bytes).
- A field added to any type but `config` needs a new type or protocol version; `config`
  grows by keys, which an older peer skips.
- Statistics (ADEV and the rest) are binary64: they span many decades and are estimates,
  so the fixed-point units above would lose the small ones (an ADEV of 1e-16 in 2^-64
  units keeps three digits). Times and frequencies stay fixed-point.

**`hello` (0x01)**, both directions, 14 + n bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | u16 | Board revision (0 from the Pi) |
| 2 | 3 x u16 | Firmware version: major, minor, patch (the Pi sends its tool's) |
| 8 | u8 | Firmware slot running: 0 (A) or 1 (B); 0 from the Pi |
| 9 | u32 | Capability bits: 0 Pi clock measured (`cross`), 1 marker, 2 stability tables, 3 receiver quantization error, 4 firmware update, 5 GNSS bridge; unknown bits are kept |
| 13 | u8 | n, receiver firmware version length, at most 48 |
| 14 | n | Receiver firmware version, printable ASCII (0x20 to 0x7e) |

**`epoch` (0x10)**, HAT, 43 + 38 m bytes (at most 347):

| Offset | Size | Field |
|---|---|---|
| 0 | i64 | TAI second |
| 8 | u8 | Mode: 0 warm-up, 1 acquire, 2 lock, 3 holdover, 4 recovery |
| 9 | u8 | Edges seen: bit 0 GNSS PPS, 1 OCXO PPS, 2 ensemble PPS (the offsets below are meaningful only with their bit) |
| 10 | i64 | GNSS PPS offset from ensemble time, scaled ns |
| 18 | i64 | OCXO PPS offset |
| 26 | i64 | Ensemble PPS offset |
| 34 | u64 | Ensemble time uncertainty, 1 sigma, scaled ns |
| 42 | u8 | m, member count, at most 8 |
| 43 | 38 m | Members |

Member record (38 bytes): u8 id (0 GNSS, 1 OCXO, 2 Pi clock, 3 RP2350 crystal; others
carried unchanged), u8 present (0 or 1), i64 phase against ensemble time (scaled ns),
u64 its uncertainty, i64 fractional frequency (2^-64), u64 its uncertainty, u32 weight
in 2^-31 (0x80000000 is 1; at most 1).

**`cross` (0x11)**, HAT, 50 + 24 k bytes (at most 242):

| Offset | Size | Field |
|---|---|---|
| 0 | i64 | TAI second |
| 8 | u8 | Flags: bit 0 ensemble PPS count meaningful, 1 GNSS PPS count meaningful, 2 Pi frequency meaningful |
| 9 | u64 + u32 | Pi-clock count at the ensemble PPS edge: cycles, fraction (2^-32 cycle) |
| 21 | u64 + u32 | Pi-clock count at the GNSS PPS edge |
| 33 | i64 | Pi clock's fractional frequency against ensemble time, 2^-64 |
| 41 | u64 | Its uncertainty |
| 49 | u8 | k, marker count, at most 8 |
| 50 | 24 k | Markers |

Marker record (24 bytes): u32 marker sequence number (marker edges since start), i64
ensemble time of the edge after the frame's TAI second in scaled ns (0 to under 1 s),
u64 + u32 Pi-clock count (cycles, fraction).

**`stability` (0x12)**: the Pi's request is 2 bytes, u8 member id and u8 statistic (0
ADEV, 1 MDEV, 2 HDEV, 3 TDEV, 4 TOTDEV). The HAT's table is 3 + 32 p bytes (at most
995): u8 member id, u8 statistic, u8 p (at most 31), then p points of u64 tau in ns
(above 0, increasing), f64 value, f64 lower and f64 upper bound of the confidence
interval (finite, 0 <= lower <= value <= upper; TDEV in seconds, the others
dimensionless).

**`receiver` (0x13)**, HAT, 30 bytes: i64 TAI second; u8 flags (bit 0: the
quantization error is reported); i64 quantization error of the next pulse, scaled ns;
u8 survey state (0 off, 1 surveying, 2 fixed position, 3 failed); u32 seconds surveyed;
u32 survey position accuracy, mm; u32 receiver alarm bits (0 antenna open, 1 antenna
short, 2 jamming, 3 spoofing; unknown bits kept).

**`config` (0x20)**, both directions, 2 + entries (at most 1024):

| Offset | Size | Field |
|---|---|---|
| 0 | u8 | Operation: 0 get (Pi; keys with empty values; no keys asks for all), 1 set (Pi), 2 values (HAT: the reply to get and set), 3 save (Pi; no entries; answered by `ack`) |
| 1 | u8 | Entry count |
| 2 | ... | Entries: u16 key, u8 length (0 to 255), value |

Keys: 0x0001 UART baud (u32: 115200, 230400, 460800, 921600); 0x0002 outputs (u32 bits:
0 OCXO 10 MHz, 1 ensemble 10 MHz, 2 `$PVTRT`, 3 `$PVTRS`, 4 `$PVTRX`); 0x0003 antenna
cable delay (i64 scaled ns); 0x0004 survey mode (u8: 0 off, 1 survey-in, 2 fixed
position); 0x0005 minimum survey time (u32 s); 0x0006 survey accuracy limit (u32 mm);
0x0007 fixed position (3 x i64, ECEF x, y, z in mm); 0x0008 nominal Pi clock (u32 Hz, 0
for none). A known key whose value has the wrong size or range refuses the whole frame
(`error`, bad argument), applied all or nothing; an unknown key is skipped.

**Firmware update** (Pi requests, item U4): `fw_begin` (0x30), 42 bytes: u32 image
size (above 0), 32 bytes SHA-256, 3 x u16 version. `fw_chunk` (0x31), 6 + n bytes: u32
offset in the image, u16 n (1 to 1018, so a full chunk fills a 1024-byte payload), n
bytes. `fw_commit` (0x32): empty. `fw_status` (0x33): empty from the Pi; the HAT's reply
is 6 bytes, u8 state (0 idle, 1 receiving, 2 verifying, 3 committed, 4 failed), u32
image bytes received, u8 result (0 ok, 1 size mismatch, 2 hash mismatch, 3 flash
failed, 4 chunk offset out of order or outside the image).

**`gnss_bridge` (0x40)**, Pi, 2 bytes: u8 enter (1) or leave (0), u8 boot download
mode (0 or 1).

**`ack` (0x7e)**, HAT, 1 byte: the type of the request acknowledged. **`error`
(0x7f)**, HAT, 2 bytes: u8 code (1 bad CRC, 2 unknown type, 3 bad argument, 4 busy, 5
update failed) and the type of the request refused.

## Cross-timestamps: "PPS was at your clock X"
The HAT measures a hundred rising edges a second of the Pi's clock output against its own
timebase, and knows how many cycles lie between them. For each second it reports the
Pi-clock count at the instant at which the second began in ensemble time: an integer
count of Pi-clock cycles since the HAT started counting, plus the fraction of the
current cycle (unsigned 32-bit, units of 2^-32 cycle). A pulse on one of the PPS lines came
at that count plus its offset in the same second's `epoch` or `$PVTRT`, times the clock's
frequency. The Pi's interrupt handler timestamps the same edge with its own counter. The
difference between the two, over many seconds, is the interrupt latency, measured edge by
edge, instead of noise on the Pi's estimate of the PPS.

There is no report for a second in which the clock could not be counted without doubt. If
it stopped, or the HAT missed more than about 40 ms of it, the count begins again at 0: a
count that is smaller than the one before is a new count, and needs its label again.

The count is unlabelled: the HAT does not know which of the Pi's counter values a
given Pi-clock edge belongs to. Two ways fix the label:
- **Fixed ratio.** On the Pi 3B and 4B, GPCLK0 can be taken from the crystal (19.2 MHz
  on the 3B, 54 MHz on the 4B) through the divider's integer mode (MASH 0); Linux's
  clocksource, the Arm architected counter, counts the same crystal at the same rate
  (research item R2, `r2-pi` sources in the hardware profile). The two counts then
  differ by a constant offset at a known ratio. The Pi sets GPCLK0 to 100 kHz (divider
  192 on the 3B, 540 on the 4B), so one cycle (10 us) is longer than the spread of its
  interrupt latency: the PPS interrupt then names the cycle unambiguously, and the HAT's
  fraction gives the phase within it. Fractional (MASH) modes drop pulses and are not
  used.
- **Marker.** The Pi reads its counter, raises the marker GPIO, and reads its counter
  again. The HAT timestamps the marker edge in ensemble time and in Pi-clock counts and
  reports both in the next `cross` frame. The Pi then knows the edge lies between its
  two counter readings: a labelled correspondence, whose width is the GPIO write's
  bracket (hundreds of ns on the 3B and 4B, more on the 5, whose GPIO is across PCIe
  in RP1). With the fixed ratio, one marker labels every later count. Without it (the
  Pi 5, whose clock output comes from RP1's crystal), markers sent each second still
  tie the Pi's counter to ensemble time with an uncertainty the Pi measures itself.

On the Pi 5 the header's clocks come from RP1's 50 MHz crystal, which also clocks its
Ethernet timestamp unit (`/dev/ptp0`). So GPCLK0 (the crystal divided by an integer)
measures the Pi 5's PTP hardware clock exactly: the HAT reports that clock's frequency
and phase against ensemble time, which is what a PTP grandmaster on the Pi 5 needs. The
Pi 5's system counter (the BCM2712's 54 MHz crystal) is reached only through the
marker and through the kernel's PTP clock cross-timestamps.

A `cross` frame holds:
- the TAI second;
- the Pi-clock count and fraction at the ensemble PPS edge, and at the GNSS PPS edge;
- for each marker edge seen in the second, the marker's sequence number (the count of
  marker edges since start), its ensemble time and its Pi-clock count;
- the HAT's estimate of the Pi clock's frequency against ensemble time, with
  uncertainty.

## What the Pi does with it (item D-4)
The Pi's daemon reads the binary link and feeds chrony: the ensemble PPS edge, with
the latency the cross-timestamps measured removed, through chrony's socket reference
clock; the receiver's time of day from NMEA labels the second. A PTP hardware clock
driver in the kernel is the alternative; the choice is D-4's.

## Header pins (the same on the Pi 3B, 4B and 5)
| Signal | GPIO (header pin) | Notes |
|---|---|---|
| UART TX, RX | 14, 15 (8, 10) | The Pi 3B needs `disable-bt` for the full UART here |
| SPI0 MOSI, MISO, SCLK, CE0 | 10, 9, 11, 8 (19, 21, 23, 24) | |
| Attention | 22 (15) | HAT to Pi |
| GNSS PPS | 18 (12) | `pps-gpio`'s default pin |
| Ensemble PPS | 23 (16) | |
| OCXO PPS | 27 (13) | |
| Pi clock (GPCLK0) | 4 (7) | GPCLK1 and 2 are reserved by Linux on some boards |
| Marker | 17 (11) | Pi to HAT |
| OCXO 10 MHz | 5 (29) | Gated; off unless enabled |
| Ensemble 10 MHz | 6 (31) | Gated; off unless enabled |
| SWDIO, SWCLK | 24, 25 (18, 22) | OpenOCD `bcm2835gpio` (3B, 4B) and `linuxgpiod` (5) with these pins set in the config |
| RP2350 RUN | 26 (37) | Open drain from the Pi |
| ID EEPROM | 0, 1 (27, 28) | 24C32-class at 0x50, 3.9 kohm pull-ups, nothing else on these pins |

Every signal the HAT drives into the Pi goes through a buffer powered from the Pi's
3.3 V, so the HAT never drives a Pi pin that is unpowered: the HAT+ specification's
standby state has 5 V on and 3.3 V off, and the HAT stays powered from 5 V.

## Open points
- The receiver's upgrade protocol is not public (its guide needs a Quectel account),
  and Quectel's tools are Windows programs. The update path is therefore transparent:
  an analog switch the RP2350 controls connects the receiver's UART to the Pi's UART
  pins, so any tool at any baud rate works (decision D11 as revised).
