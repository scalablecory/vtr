# Pi sheet: header, translators, RUN, ID EEPROM

Sheet `sheet_pi.py`. Pins from `design/hardware/gpsdo-hat-protocol.md`, "Header pins";
the rules from the HAT+ specification (build 2024-12-05, 6df06cc).

## Header

| Pin | Net | Pin | Net |
|---|---|---|---|
| 1, 17 | +3V3_PI | 2, 4 | +5V_PI |
| 6, 9, 14, 20, 25, 30, 34, 39 | GND | 27, 28 | ID_SD, ID_SC |
| 8 (GPIO 14, TXD) | -> PI_TXD_H | 10 (GPIO 15, RXD) | <- PI_RXD_H |
| 19 (GPIO 10, MOSI) | -> PI_SPI_MOSI_H | 21 (GPIO 9, MISO) | <- PI_SPI_MISO_H |
| 23 (GPIO 11, SCLK) | -> PI_SPI_SCK_H | 24 (GPIO 8, CE0) | -> PI_SPI_CS_N_H |
| 15 (GPIO 22) | <- ATTN_H | 12 (GPIO 18) | <- GNSS_PPS |
| 16 (GPIO 23) | <- ENS_PPS | 13 (GPIO 27) | <- OCXO_PPS |
| 7 (GPIO 4, GPCLK0) | -> PI_GPCLK_H | 11 (GPIO 17) | -> MARKER_H |
| 29 (GPIO 5) | <- OCXO_10M_GATED (33 ohm) | 31 (GPIO 6) | <- ENS_10M_GATED (33 ohm) |
| 18 (GPIO 24) | <-> SWDIO_H (TXS0101, 1k) | 22 (GPIO 25) | -> SWCLK_H |
| 37 (GPIO 26) | -> RUN_N (NMOS) | 3, 5, 26, 32, 33, 35, 36, 38, 40 | not connected |

**Part.** HAT+ chapter 7 asks for 15 mm spacers at least, 16 mm ideal (Pi 5 Active Cooler).
The Pi's header body is 2.5 mm, so the HAT's socket needs a 13.5 mm body: SparkFun
PRT-16764 (2x20 female, 2.54 mm, 13.5 mm body, 9.8 mm tails; datasheet DS-16764), in stock
at SparkFun; nothing of that height is stocked by LCSC/JLCPCB (searched: only 8.5 mm bodies),
so it is hand-soldered (through hole). Alternatives: Pololu 2749 (16.1 mm overall with a
removable 0.3" spacer), or a standard 8.5 mm socket with an 11 mm stack (no Active Cooler).
**Unverified:** how deep the Pi's 5.84 mm pins sit in the 13.5 mm body (SparkFun's drawing
was not downloaded); the footprint is KiCad's PinSocket_2x20_P2.54mm_Vertical (1.0 mm
drill), whose drill must suit the part's tails.

## Translators (SN74AXC8T245, SCES875C)

A port = Pi side (VCCA = +3V3_PI), B port = HAT side (VCCB = +3V3). DIR and OE are
referenced to VCCA (Table 4-1) and tied:
- HAT to Pi: OE = L, DIR1 = L, DIR2 = L: B to A on bits 1 to 8 (Table 7-1).
- Pi to HAT: OE = L, DIR1 = H (+3V3_PI), DIR2 = L: A to B on bits 1 to 8.

Decoupling: one 100 nF on VCCA and one on VCCB per translator, as Figure 8-1 draws them
(VCCB's two pins, 23 and 24, are adjacent and share theirs).

OE is tied low rather than pulled up: a pulled-up OE would disable the device in operation.
Power-off isolation comes from the VCC isolation feature ("if either VCC input supply is below
100 mV, all level shifter outputs are disabled and placed into a high-impedance state") and
Ioff. During a supply ramp between 100 mV and the operating range the outputs are not
specified; the HAT+ standby case (Pi 3.3 V off) is the 0 V case and is covered.

All 16 bits are used, so no data input floats while both supplies are up. With the Pi off,
the Pi-to-HAT B outputs are high impedance with only the 288 kohm internal pull-downs:
PI_SPI_CS_N_H and PI_TXD_H have 10k pull-ups to +3V3 (chip select inactive, UART idle);
SWCLK_H, MARKER_H, PI_GPCLK_H and the SPI clock and data rest low.

The two 10 MHz outputs into GPIO 5 and 6 have 33 ohm series resistors (the research note's
"series-terminate"); the AXC's own output impedance at 3.3 V is not specified as a number.

## SWDIO (TXS0101, SCES638G)

A = Pi side (VCCA = +3V3_PI), B = HAT side (VCCB = +3V3), OE tied to VCCA: enabled while the
Pi's 3.3 V is up, high impedance (and Ioff on the A port) when it is not. 1 kohm in series
on the B side to SWDIO_H. The device's internal 10 kohm pull-ups load both sides.

**Open point:** the datasheet requires VCCA <= VCCB "at all times" in operation. Both are
nominally 3.3 V; the Pi's rail can sit tens of mV above the HAT's TLV757P (1 % accuracy).
Neither rail is guaranteed above the other, so swapping the sides does not help. It joins
the SWD turnaround as a bench item; the profile's choice of the TXS0101 stands until then.

## RUN

Pi GPIO 26 -> translator 2 bit 8 -> RUN_REQ -> 2N7002LT1G gate (100k to ground); drain =
RUN_N (open drain, pull-up on the mcu sheet). VGS(th) 1.0 to 2.5 V (2N7002L/D Rev. 11) with
3.3 V drive: on. Pi off or GPIO 26 at its reset pull-down: gate low, RUN_N released.

## ID EEPROM (CAT24C32, CAT24C32/D Rev. 28)

CAT24C32WI-GT3 (SOIC-8, HAT+ 3.3.1's recommended part: 16-bit addressing, WP protects the
whole array, no clock stretching). VCC = +3V3_PI (HAT+ ch. 3), A2..A0 = 000 -> 0x50.
3.9 kohm pull-ups on ID_SD and ID_SC to +3V3_PI; nothing else on those pins. WP: 1 kohm
pull-up to +3V3_PI (HAT+ 3.3: the part's internal WP pull-down is strong), a test point, and
an open solder jumper to ground to write the EEPROM. With the jumper closed the pull-up draws
3.3 mA from the Pi's rail.

## PI3V3_ADC

+3V3_PI / 2 through 100k/100k and 10 nF: 1.65 V nominal; 0 V when the Pi is off.

## Power flags

+5V_PI and +3V3_PI arrive on the header and are flagged here. VBUS and GND are flagged on
the power sheet (USB-C).

## Unverified

- The socket's contact depth and drill fit (above).
- TXS0101 VCCA <= VCCB margin (above) and SWD turnaround **(bench)**.
- KiCad's TSSOP-24 and SOT-23-6 footprints were not compared dimension by dimension with
  TI's PW and DBV drawings (both are JEDEC outlines KiCad generates).
