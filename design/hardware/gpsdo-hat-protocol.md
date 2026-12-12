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
| `$PVTRX` | Once a second when the Pi clock is measured | UTC second; the Pi-clock count at the ensemble PPS edge, as an integer count and a fraction of a cycle (6 decimals) |
| `$PVTRC` | Pi to HAT, and the HAT's reply | A command name and its arguments; the reply repeats the name with `OK` or an error |

Text commands cover what a terminal user needs: baud rate, which outputs are enabled,
the antenna cable delay, enter or leave survey, save configuration. The full
configuration is in the binary link.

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
or an unknown version is dropped and counted. An unknown type gets an `error` reply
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

## Cross-timestamps: "PPS was at your clock X"
The HAT measures every rising edge of the Pi's clock output against its own timebase.
For each ensemble PPS edge it reports the Pi-clock count at that instant: an integer
count of Pi-clock cycles since the HAT started counting, plus the fraction of the
current cycle (unsigned 32-bit, units of 2^-32 cycle). The Pi's interrupt handler
timestamps the same edge with its own counter. The difference between the two, over
many seconds, is the interrupt latency, measured edge by edge, instead of noise on
the Pi's estimate of the PPS.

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
