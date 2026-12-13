"""Sheet "mcu": the RP2350B, its QSPI flash, core regulator, BOOTSEL, LEDs and pin map.

Sources (downloaded 2026-12-12, `pdftotext -layout`):
- [DS] RP2350 datasheet, release 9 (build 2026-11-19),
  https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf
  - Pins: section 14.8.2.2, Tables 1674 (GPIO), 1675 (QSPI), 1676 (XIN, XOUT), 1677 (RUN,
    SWCLK, SWDIO), 1678 (USB), 1679 (supplies; GND is the exposed pad). The RP2350 has
    no TESTEN pin (the RP2040 had one): the 80 pins are 48 GPIO, 6 QSPI, XIN, XOUT, RUN,
    SWCLK, SWDIO, USB_DP, USB_DM and 17 supply pins.
  - Package: section 14.2, Figure 149 (QFN-80 10 x 10 mm, e 0.4, b 0.2, L 0.4, D2 = E2 =
    3.4 mm) and Figure 150 (recommended land pattern).
  - Function select: section 9.4, Table 677. PIO GPIOBASE: section 11.7, Table 1070
    (only 0 and 16: one PIO block sees GPIO 0-31 or 16-47).
  - Core regulator: section 6.3.8, Figures 25, 26, 28 (inductor polarity: the dot is on
    the VOUT pad), 6.3.8.2 (component values; a second 4.7 uF on DVDD recommended).
  - XIN as a CMOS clock input with XOUT left open: sections 8.2.1 and 1.2.2 Table 2.
- [HW] Hardware design with RP2350, release 3 (build 2026-08-20),
  https://datasheets.raspberrypi.com/rp2350/hardware-design-with-rp2350.pdf
  sections 2.1 (regulator), 2.2.1 (100 nF per supply pin), 3.1 (flash, BOOTSEL through
  1 kohm), 5.1 (27 ohm USB series resistors); its RP2350A Minimal KiCad design R4
  (https://datasheets.raspberrypi.com/rp2350/Minimal-KiCAD.zip) for the netlist.
- [P2] Raspberry Pi Pico 2 datasheet, release 5 (build 2026-07-03),
  https://datasheets.raspberrypi.com/pico/pico-2-datasheet.pdf section 5.3 (ADC_AVDD
  from 3.3 V through 200 ohm into 2.2 uF).
- [W] Winbond W25Q128JV datasheet, revision I (2021-08-23),
  https://www.winbond.com/resource-files/W25Q128JV%20RevI%2008232021%20Plus.pdf
  section 3.3 (pin description, SOIC 208-mil), 10.1 (package code S).
- [L] Abracon AOTA-B201610S3R3-101-T datasheet, revision A (2024-09-13),
  https://abracon.com/datasheets/AOTA-B201610S3R3-101-T.pdf

The pin map and the reason for each choice are in `notes_mcu.md`.
"""

from design.common import C, NC, R, TP, footprint, kicad_symbol, own_footprint

# Sourcing: LCSC numbers checked against JLCPCB's parts search on 2026-12-12.
_RES = {  # value -> (MPN, LCSC), UNI-ROYAL 0402 1%
    "27": ("0402WGF270JTCE", "C25100"),
    "33": ("0402WGF330JTCE", "C25105"),
    "200": ("0402WGF2000TCE", "C25087"),
    "470": ("0402WGF4700TCE", "C25117"),
    "1k": ("0402WGF1001TCE", "C11702"),
    "2.2k": ("0402WGF2201TCE", "C25879"),
    "10k": ("0402WGF1002TCE", "C25744"),
}
_CAP = {  # value -> (MPN, LCSC, size, dielectric, voltage), Samsung
    "100n": ("CL05B104KO5NNNC", "C1525", "0402", "X7R", "16V"),
    "2.2u": ("CL05A225MQ5NSNC", "C12530", "0402", "X5R", "6.3V"),
    "4.7u": ("CL05A475MP5NRNC", "C23733", "0402", "X5R", "10V"),
    "10u": ("CL10A106KP8NNNC", "C19702", "0603", "X5R", "10V"),
}


def _lcsc_ds(code):
    return f"https://www.lcsc.com/datasheet/{code}.pdf"


def res(s, value, a, b):
    mpn, lcsc = _RES[value]
    return R(s, value, a, b, Manufacturer="UNI-ROYAL", MPN=mpn, LCSC=lcsc, Datasheet=_lcsc_ds(lcsc))


def cap(s, value, a, b="GND"):
    mpn, lcsc, size, diel, volt = _CAP[value]
    return C(s, value, a, b, size=size, dielectric=diel, voltage=volt,
             Manufacturer="Samsung Electro-Mechanics", MPN=mpn, LCSC=lcsc, Datasheet=_lcsc_ds(lcsc))


# GPIO -> net. Functions from [DS] Table 677 (F-number = FUNCSEL); see notes_mcu.md.
PIN_MAP = {
    0: "MCU_U0_TX",        # F2 UART0 TX
    1: "MCU_U0_RX",        # F2 UART0 RX
    2: "UART_SEL",
    3: "GNSS_BOOT",
    4: "MCU_U1_TX",        # F2 UART1 TX
    5: "MCU_U1_RX",        # F2 UART1 RX
    6: "GNSS_RESET",
    7: "ANT_EN",
    8: "SPI1_MISO",        # F1 SPI1 RX
    9: "TDC1_CS_N",        # SIO (SPI1 CSn pin, driven as a GPIO)
    10: "SPI1_SCK",        # F1 SPI1 SCK
    11: "SPI1_MOSI",       # F1 SPI1 TX
    12: "TDC2_CS_N",
    13: "DACC_CS_N",
    14: "DACF_CS_N",
    15: "TDC1_INT_N",
    16: "TDC2_INT_N",
    17: "ANT_FAULT_N",
    18: "SYN_INT_N",
    19: "SYN_RST_N",
    20: "GNSS_PPS",        # PIO input; the PIO group is GPIO 20-24
    21: "OCXO_PPS_PIO",    # PIO output
    22: "ENS_PPS_PIO",     # PIO output
    23: "PICK_ARM",        # PIO output
    24: "TDC_RSTIDX",      # PIO or SIO output
    25: "SYN_OE_N",
    26: "HDR_OCXO10M_EN",
    27: "HDR_ENS10M_EN",
    28: "XIN_SEL",
    29: "EXT_SEL",
    30: "PWR_SRC_ST",
    31: "LED_STATUS",
    32: "PI_SPI_MOSI_H",   # F1 SPI0 RX (slave)
    33: "PI_SPI_CS_N_H",   # F1 SPI0 CSn
    34: "PI_SPI_SCK_H",    # F1 SPI0 SCK
    35: "PI_SPI_MISO_H",   # F1 SPI0 TX
    36: "ATTN_H",
    37: "LED_LOCK",
    38: "I2C_SDA",         # F3 I2C1 SDA
    39: "I2C_SCL",         # F3 I2C1 SCL
    40: "USB_CC1_ADC",     # ADC0
    41: "USB_CC2_ADC",     # ADC1
    42: "V5_SYS_ADC",      # ADC2
    43: "PI3V3_ADC",       # ADC3
    44: "ANT_ISENSE_HI",   # ADC4
    45: "ANT_ISENSE_LO",   # ADC5
    46: "OCXO_PWR_EN",     # ADC6 pin used as a digital output
    47: "GNSS_PWR_EN",     # ADC7 pin used as a digital output
}

# Which sheet drives +3V3 and GND: `power`. Built alone, this sheet flags them so ERC
# sees a driver; with `power` present a second PWR_FLAG would clash with its regulator.
_SUPPLIES_FROM_POWER = ("+3V3", "GND")


def build(d):
    s = d.sheet("mcu", "RP2350B")

    # The RP2350B. KiCad's MCU_RaspberryPi:RP2350B checked pin by pin against [DS]
    # Tables 1674-1679: all 80 numbers and names match, and pin 81 (GND) is the
    # exposed pad, which KiCad's QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm numbers 81
    # (3.4 x 3.4 mm, as D2/E2 in [DS] Figure 149; pads 0.2 x 0.8 mm at 4.95 mm against
    # 0.22 x 0.78 mm at 4.90 mm in Figure 150).
    kicad_symbol(d, "MCU_RaspberryPi", "RP2350B")
    u = s.part("U", "RP2350B", footprint("Package_DFN_QFN", "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm"),
               "RP2350B", Manufacturer="Raspberry Pi", MPN="RP2350B", LCSC="C42415655",
               Datasheet="https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf",
               Note="stepping A4 (JLCPCB lists A4 stock)")
    for gpio, net in PIN_MAP.items():
        name = f"GPIO{gpio}/ADC{gpio - 40}" if gpio >= 40 else f"GPIO{gpio}"
        u[name] = net

    # Supplies, all from +3V3; decoupling per [HW] 2.2.1, 100 nF per supply pin.
    u["IOVDD"] = "+3V3"           # pins 5, 15, 24, 29, 41, 50, 60, 76
    u["QSPI_IOVDD"] = "+3V3"
    u["USB_OTP_VDD"] = "+3V3"
    u["VREG_VIN"] = "+3V3"
    u["GND"] = "GND"              # exposed pad
    u["VREG_PGND"] = "GND"        # layout: its own return to the pad, [DS] 6.3.8.1
    for _ in range(8):
        cap(s, "100n", "+3V3")    # one per IOVDD pin
    # USB_OTP_VDD and QSPI_IOVDD (pins 68 and 69, adjacent) share one, as C12 in the
    # Minimal design ([HW] 2.2.1).
    cap(s, "100n", "+3V3")
    cap(s, "10u", "+3V3")         # bulk, as C19 in the Minimal design

    # ADC_AVDD through an RC filter, as Pico 2 ([P2] 5.3: 200 ohm into 2.2 uF).
    u["ADC_AVDD"] = "MCU_ADC_AVDD"
    res(s, "200", "+3V3", "MCU_ADC_AVDD")
    cap(s, "2.2u", "MCU_ADC_AVDD")
    cap(s, "100n", "MCU_ADC_AVDD")

    # Core regulator, [DS] 6.3.8 Figure 25 and [HW] 2.1: CIN 4.7 uF at VREG_VIN, the
    # polarity-marked 3.3 uH from VREG_LX to DVDD, COUT 4.7 uF, VREG_FB from COUT, and
    # VREG_AVDD through 33 ohm + 4.7 uF.
    cap(s, "4.7u", "+3V3")        # CIN, VREG_VIN to VREG_PGND
    u["VREG_AVDD"] = "MCU_VREG_AVDD"
    res(s, "33", "+3V3", "MCU_VREG_AVDD")
    cap(s, "4.7u", "MCU_VREG_AVDD")
    u["VREG_LX"] = "MCU_VREG_LX"
    u["VREG_FB"] = "MCU_DVDD"
    u["DVDD"] = "MCU_DVDD"        # pins 10, 32, 51
    kicad_symbol(d, "Device", "L")
    # Pin 1 = the polarity dot = DVDD (VOUT), as the orientation indicator in [DS]
    # Figure 26 and L1 pad 1 (+1V1) in the Minimal design R4. Pin 2 = VREG_LX.
    lx = s.part("L", "L", own_footprint("L_Abracon_AOTA-B201610S3R3-101-T"), "3.3u",
                Manufacturer="Abracon", MPN="AOTA-B201610S3R3-101-T", LCSC="C42411119",
                Datasheet="https://abracon.com/datasheets/AOTA-B201610S3R3-101-T.pdf",
                Note="pin 1 = polarity dot = DVDD side; orientation matters ([DS] 6.3.8.3)")
    lx["1"], lx["2"] = "MCU_DVDD", "MCU_VREG_LX"
    cap(s, "4.7u", "MCU_DVDD")    # COUT, at the inductor and VREG_FB
    cap(s, "4.7u", "MCU_DVDD")    # second DVDD capacitor, [DS] 6.3.8 (away from LX/COUT)
    for _ in range(3):
        cap(s, "100n", "MCU_DVDD")  # one per DVDD pin
    # Nets fed only through passives: declare them driven for ERC.
    for net in ("MCU_DVDD", "MCU_VREG_AVDD", "MCU_ADC_AVDD"):
        s.pwr_flag(net)

    # QSPI flash, wired straight to the QSPI pins ([HW] 3.1).
    kicad_symbol(d, "Memory_Flash", "W25Q128JVS")
    f = s.part("U", "W25Q128JVS", footprint("Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm"), "W25Q128JVSIQ",
               Manufacturer="Winbond", MPN="W25Q128JVSIQ", LCSC="C97521",
               Datasheet="https://www.winbond.com/resource-files/W25Q128JV%20RevI%2008232021%20Plus.pdf")
    # [W] 3.3: 1 /CS, 2 DO(IO1), 3 /WP(IO2), 4 GND, 5 DI(IO0), 6 CLK, 7 /HOLD(IO3), 8 VCC.
    f["1"], u["~{QSPI_SS}"] = "MCU_QSPI_SS", "MCU_QSPI_SS"
    f["2"], u["QSPI_SD1"] = "MCU_QSPI_SD1", "MCU_QSPI_SD1"
    f["3"], u["QSPI_SD2"] = "MCU_QSPI_SD2", "MCU_QSPI_SD2"
    f["5"], u["QSPI_SD0"] = "MCU_QSPI_SD0", "MCU_QSPI_SD0"
    f["6"], u["QSPI_SCLK"] = "MCU_QSPI_SCLK", "MCU_QSPI_SCLK"
    f["7"], u["QSPI_SD3"] = "MCU_QSPI_SD3", "MCU_QSPI_SD3"
    f["4"], f["8"] = "GND", "+3V3"
    cap(s, "100n", "+3V3")        # flash VCC (C2 in the Minimal design)

    # BOOTSEL: QSPI_SS to ground through 1 kohm and a tact switch ([HW] 3.1, R6 + SW1).
    res(s, "1k", "MCU_QSPI_SS", "MCU_BOOTSEL")
    kicad_symbol(d, "Switch", "SW_Push")
    sw = s.part("SW", "SW_Push", footprint("Button_Switch_SMD", "SW_SPST_TS-1088-xR020"), "BOOTSEL",
                Manufacturer="XUNPU", MPN="TS-1088-AR02016", LCSC="C720477",
                Datasheet=_lcsc_ds("C720477"))
    sw["1"], sw["2"] = "MCU_BOOTSEL", "GND"

    # Clock: the XIN mux output is a 3.3 V CMOS clock; XOUT stays open ([DS] 8.2.1).
    u["XIN"] = "MCU_XIN"
    u["XOUT"] = NC

    # USB through 27 ohm series resistors at the chip ([HW] 5.1).
    u["USB_DP"] = "MCU_USB_DP"
    u["USB_DM"] = "MCU_USB_DM"
    res(s, "27", "USB_DP", "MCU_USB_DP")
    res(s, "27", "USB_DM", "MCU_USB_DM")

    # Debug and reset from the Pi. RUN has an internal pull-up ([DS] Table 1677); the
    # Minimal design adds only a button. Here RUN is a line from the Pi's open-drain
    # NMOS, so it gets a 10 kohm pull-up and 100 nF (1 ms) against noise and to extend
    # power-on reset.
    u["SWCLK"] = "SWCLK_H"
    u["SWDIO"] = "SWDIO_H"
    u["RUN"] = "RUN_N"
    res(s, "10k", "+3V3", "RUN_N")
    cap(s, "100n", "RUN_N")
    # Test points: SWD and RUN for a probe when no Pi is attached, and XIN to check the
    # clock the mux selected. (They also give ERC a passive on XIN and SWCLK, which have
    # only input pins on this sheet.)
    for net in ("SWCLK_H", "SWDIO_H", "RUN_N", "MCU_XIN"):
        TP(s, net).fields.update(Manufacturer="-", MPN="-", LCSC="-", Datasheet="-",
                                 Note="bare copper pad, nothing placed")

    # I2C pull-ups (I2C1 on GPIO 38/39).
    res(s, "2.2k", "+3V3", "I2C_SDA")
    res(s, "2.2k", "+3V3", "I2C_SCL")

    # LEDs: GPIO high lights. Low-Vf colours so 3.3 V leaves headroom: about 1.9 mA
    # (yellow, Vf 2.4 V) and 2.4 mA (yellow-green, Vf 2.1 V) through 470 ohm.
    kicad_symbol(d, "Device", "LED")
    led_fp = footprint("LED_SMD", "LED_0603_1608Metric")
    for net, colour, mpn, lcsc in (("LED_STATUS", "yellow", "KT-0603Y", "C2287"),
                                   ("LED_LOCK", "yellow-green", "KT-0603YG", "C2289")):
        res(s, "470", net, f"MCU_{net}_A")
        led = s.part("D", "LED", led_fp, f"{net} {colour}", Manufacturer="Hubei KENTO Elec",
                     MPN=mpn, LCSC=lcsc, Datasheet=_lcsc_ds(lcsc))
        led["A"], led["K"] = f"MCU_{net}_A", "GND"

    if not any(x.name == "power" for x in d.sheets):
        for net in _SUPPLIES_FROM_POWER:
            s.pwr_flag(net)
