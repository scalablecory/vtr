"""Sheet "pi": the 40-pin header, the Pi-side translators, RUN, and the HAT+ ID EEPROM.

Pins per design/hardware/gpsdo-hat-protocol.md, "Header pins". Every HAT-to-Pi line is
driven by a translator whose Pi side is powered from +3V3_PI, so the HAT never drives an
unpowered Pi (HAT+ STANDBY: 5 V on, 3.3 V off). Notes: notes_pi.md.
"""

from __future__ import annotations

import symbols as symlib
from design.common import NC, footprint, kicad_symbol
from design.parts_power import C, R, decouple

P = symlib.Pin
IN, BIDI, PIN = symlib.IN, symlib.BIDI, symlib.PIN

TI = "Texas Instruments"

# Header pin -> net. Pi side nets are local (HDR_GPIOnn); HAT side nets are interfaces.md's.
GND_PINS = (6, 9, 14, 20, 25, 30, 34, 39)
UNUSED = (3, 5, 26, 32, 33, 35, 36, 38, 40)   # GPIO 2, 3, 7, 12, 13, 19, 16, 20, 21

# HAT to Pi (translator 1, B -> A): (bit, HAT-side net, header pin, GPIO, series resistor)
HAT_TO_PI = [
    (1, "GNSS_PPS", 12, 18, None),
    (2, "ENS_PPS", 16, 23, None),
    (3, "OCXO_PPS", 13, 27, None),
    (4, "OCXO_10M_GATED", 29, 5, "33"),   # 10 MHz near the header: series-terminated
    (5, "ENS_10M_GATED", 31, 6, "33"),
    (6, "ATTN_H", 15, 22, None),
    (7, "PI_RXD_H", 10, 15, None),
    (8, "PI_SPI_MISO_H", 21, 9, None),
]
# Pi to HAT (translator 2, A -> B): (bit, HAT-side net, header pin, GPIO)
PI_TO_HAT = [
    (1, "PI_TXD_H", 8, 14),
    (2, "PI_SPI_MOSI_H", 19, 10),
    (3, "PI_SPI_SCK_H", 23, 11),
    (4, "PI_SPI_CS_N_H", 24, 8),
    (5, "PI_GPCLK_H", 7, 4),
    (6, "MARKER_H", 11, 17),
    (7, "SWCLK_H", 22, 25),
    (8, "RUN_REQ", 37, 26),     # to the RUN NMOS gate
]


def _axc8t245(d):
    # SN74AXC8T245PW. Source: https://www.ti.com/lit/ds/symlink/sn74axc8t245.pdf (SCES875C,
    # January 2024), Table 4-1 "Pin Functions", PW column: VCCA 1, DIR1 2, A1 to A8 3 to 10, DIR2 11,
    # GND 12 and 13, B8 to B1 14 to 21, OE 22, VCCB 23 and 24. Footprint: KiCad's
    # TSSOP-24_4.4x7.8mm_P0.65mm (pads 1 to 24, no exposed pad on PW).
    try:
        d.symbol("SN74AXC8T245PW")
        return "SN74AXC8T245PW"
    except KeyError:
        pass
    pins = [P("1", "VCCA", PIN, "T"), P("23", "VCCB", PIN, "T"), P("24", "VCCB", PIN, "T"),
            P("2", "DIR1", IN, "L"), P("11", "DIR2", IN, "L"), P("22", "OE", IN, "L")]
    pins += [P(str(2 + i), f"A{i}", BIDI, "L") for i in range(1, 9)]
    pins += [P(str(22 - i), f"B{i}", BIDI, "R") for i in range(1, 9)]
    pins += [P("12", "GND", PIN, "B"), P("13", "GND", PIN, "B")]
    return d.drawn_symbol(symlib.SymbolSpec("SN74AXC8T245PW", pins=pins,
                                            datasheet="https://www.ti.com/lit/ds/symlink/sn74axc8t245.pdf",
                                            description="8-bit dual-supply bus transceiver, Ioff, TSSOP-24"))


def _translator(s, d, value):
    return s.part("U", _axc8t245(d), footprint("Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm"), value,
                  Manufacturer=TI, MPN="SN74AXC8T245PWR", LCSC="C882718",
                  Datasheet="https://www.ti.com/lit/ds/symlink/sn74axc8t245.pdf")


def build(d):
    s = d.sheet("pi", "Raspberry Pi header")

    # 2x20 female socket, 13.5 mm body, 9.8 mm tails: on the Pi's 2.5 mm header body it puts the
    # HAT 16 mm above the Pi (HAT+ specification, chapter 7: at least 15 mm, 16 mm ideal).
    # SparkFun PRT-16764, datasheet DS-16764 (link below). KiCad's Conn_02x20_Odd_Even
    # (pins 1 to 40) and PinSocket_2x20_P2.54mm_Vertical (pads 1 to 40).
    sym = kicad_symbol(d, "Connector_Generic", "Conn_02x20_Odd_Even")
    j = s.part("J", sym, footprint("Connector_PinSocket_2.54mm", "PinSocket_2x20_P2.54mm_Vertical"),
               "Pi header 2x20 13.5 mm", Manufacturer="SparkFun", MPN="PRT-16764", LCSC="-",
               Datasheet="https://cdn.sparkfun.com/assets/0/8/d/b/2/"
                         "DS-16764-2_X_20_Pin_Extended_GPIO_Header_-_Female_-_13.5mm_9.80mm.pdf")
    j["2"], j["4"] = "+5V_PI", "+5V_PI"
    j["1"], j["17"] = "+3V3_PI", "+3V3_PI"
    for p in GND_PINS:
        j[str(p)] = "GND"
    for p in UNUSED:
        j[str(p)] = NC
    j["27"], j["28"] = "ID_SD", "ID_SC"
    j["18"] = "HDR_GPIO24"   # SWDIO
    s.pwr_flag("+5V_PI")
    s.pwr_flag("+3V3_PI")

    # Translator 1, HAT to Pi: A = Pi side (VCCA = +3V3_PI), B = HAT side (VCCB = +3V3).
    # Function table (Table 7-1): OE = L, DIR1 = L, DIR2 = L -> B to A on all eight bits. The
    # control pins are referenced to VCCA and tied to GND. Ioff and the VCC isolation feature
    # ("if either VCC input supply is below 100 mV, all ... outputs are disabled and placed into
    # a high-impedance state") keep both sides off when either supply is off.
    u1 = _translator(s, d, "SN74AXC8T245 HAT>Pi")
    u1.connect(VCCA="+3V3_PI", VCCB="+3V3", GND="GND", OE="GND", DIR1="GND", DIR2="GND")
    for bit, net, pin, gpio, rser in HAT_TO_PI:
        u1[f"B{bit}"] = net
        hdr = f"HDR_GPIO{gpio:02d}"
        j[str(pin)] = hdr
        if rser:
            u1[f"A{bit}"] = f"{hdr}_SRC"
            R(s, rser, f"{hdr}_SRC", hdr)
        else:
            u1[f"A{bit}"] = hdr
    # One 0.1 uF per supply (SCES875C Figure 8-1): VCCB's pins 23 and 24 are adjacent and
    # share one.
    decouple(s, "+3V3_PI", "100n")
    decouple(s, "+3V3", "100n")

    # Translator 2, Pi to HAT: OE = L, DIR1 = H (VCCA), DIR2 = L -> A to B on all eight bits.
    u2 = _translator(s, d, "SN74AXC8T245 Pi>HAT")
    u2.connect(VCCA="+3V3_PI", VCCB="+3V3", GND="GND", OE="GND", DIR1="+3V3_PI", DIR2="GND")
    for bit, net, pin, gpio in PI_TO_HAT:
        hdr = f"HDR_GPIO{gpio:02d}"
        u2[f"A{bit}"] = hdr
        j[str(pin)] = hdr
        u2[f"B{bit}"] = net
    decouple(s, "+3V3_PI", "100n")
    decouple(s, "+3V3", "100n")
    # With the Pi off the B outputs float (288 kohm internal pull-downs only): keep the SPI
    # chip select inactive and the UART line idle.
    R(s, "10k", "PI_SPI_CS_N_H", "+3V3")
    R(s, "10k", "PI_TXD_H", "+3V3")

    # RUN: Pi GPIO 26 through translator 2 to an NMOS whose drain pulls RUN_N low (open drain;
    # the pull-up is on the mcu sheet). 2N7002LT1G, onsemi https://www.onsemi.com/download/
    # data-sheet/pdf/2n7002l-d.pdf (2N7002L/D Rev. 11, June 2024): SOT-23 case 318 style 21,
    # 1 gate, 2 source, 3 drain; VGS(th) 1.0 to 2.5 V. KiCad's 2N7002 (G 1, S 2, D 3) and SOT-23.
    # Gate pulled down: off while the Pi or its 3.3 V is off.
    sym = kicad_symbol(d, "Transistor_FET", "2N7002")
    q = s.part("Q", sym, footprint("Package_TO_SOT_SMD", "SOT-23"), "2N7002",
               Manufacturer="onsemi", MPN="2N7002LT1G", LCSC="C16338",
               Datasheet="https://www.onsemi.com/download/data-sheet/pdf/2n7002l-d.pdf")
    q.connect(G="RUN_REQ", S="GND", D="RUN_N")
    R(s, "100k", "RUN_REQ", "GND")

    # SWDIO: TXS0101DBV, auto-direction. Source: https://www.ti.com/lit/ds/symlink/txs0101.pdf
    # (SCES638G, August 2026), Table 4-1 "Pin Functions", DBV column: VCCA 1, GND 2, A 3, B 4,
    # OE 5, VCCB 6. KiCad's TXS0101DBV has these numbers; footprint SOT-23-6. A = Pi side
    # (VCCA = +3V3_PI, which must be <= VCCB), OE tied to VCCA: enabled while the Pi is
    # powered, outputs off when it is not; Ioff on the A port. 1 kohm in series on the HAT side.
    sym = kicad_symbol(d, "Logic_LevelTranslator", "TXS0101DBV")
    u3 = s.part("U", sym, footprint("Package_TO_SOT_SMD", "SOT-23-6"), "TXS0101",
                Manufacturer=TI, MPN="TXS0101DBVR", LCSC="C132604",
                Datasheet="https://www.ti.com/lit/ds/symlink/txs0101.pdf")
    u3["V_{CCA}"] = "+3V3_PI"
    u3["V_{CCB}"] = "+3V3"
    u3.connect(GND="GND", A="HDR_GPIO24", B="SWDIO_TXS", OE="+3V3_PI")
    R(s, "1k", "SWDIO_TXS", "SWDIO_H")
    decouple(s, "+3V3_PI", "100n")
    decouple(s, "+3V3", "100n")

    # ID EEPROM: CAT24C32WI-GT3 (32 kbit, two address bytes, no clock stretching), powered from
    # +3V3_PI per HAT+. Source: https://www.onsemi.com/download/data-sheet/pdf/cat24c32-d.pdf
    # (CAT24C32/D Rev. 28, July 2025), pin configuration (SOIC W): A0 1, A1 2, A2 3, VSS 4, SDA 5,
    # SCL 6, WP 7, VCC 8. KiCad's 24LC32 symbol has the same numbers. A2..A0 = 000 -> 0x50.
    # WP: high = protected. HAT+ 3.3 asks for a 1 kohm pull-up (the part's WP pull-down is
    # strong) and a test point; the solder jumper grounds WP to allow writing.
    sym = kicad_symbol(d, "Memory_EEPROM", "24LC32", "CAT24C32")
    e = s.part("U", sym, footprint("Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm"), "CAT24C32",
               Manufacturer="onsemi", MPN="CAT24C32WI-GT3", LCSC="C81193",
               Datasheet="https://www.onsemi.com/download/data-sheet/pdf/cat24c32-d.pdf")
    e.connect(A0="GND", A1="GND", A2="GND", GND="GND", VCC="+3V3_PI", SDA="ID_SD", SCL="ID_SC", WP="ID_WP")
    R(s, "3.9k", "ID_SD", "+3V3_PI")
    R(s, "3.9k", "ID_SC", "+3V3_PI")
    R(s, "1k", "ID_WP", "+3V3_PI")
    decouple(s, "+3V3_PI", "100n")
    sym = kicad_symbol(d, "Jumper", "SolderJumper_2_Open")
    jp = s.part("JP", sym, footprint("Jumper", "SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm"),
                "WP write enable", in_bom=False)
    jp["A"], jp["B"] = "ID_WP", "GND"
    kicad_symbol(d, "Connector", "TestPoint")
    tp = s.part("TP", "TestPoint", footprint("TestPoint", "TestPoint_Pad_D1.0mm"), "ID_WP",
                in_bom=False)
    tp["1"] = "ID_WP"

    # PI3V3_ADC: +3V3_PI / 2 for the MCU's ADC.
    R(s, "100k", "+3V3_PI", "PI3V3_ADC")
    R(s, "100k", "PI3V3_ADC", "GND")
    C(s, "10n", "PI3V3_ADC", "GND")
