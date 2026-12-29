# Phase 13k's wireless items: CYW43xx Wi-Fi, WPA2/WPA3, Bluetooth, and the ESP32 emulator

Groundwork for [phase 13k](../plan/done/phase-13k-hardware-ready.md) items 19 (Wi-Fi), 20
(Bluetooth) and 22 (ESP32), so that each worker starts with the facts, the model it must
build and the open questions, not a week of driver reading. As in
[drivers-13f.md](drivers-13f.md), each section is a starting point: the worker reads the
cited lines itself before relying on a fact, and its decision record settles what this
note leaves open. The SDIO bus underneath item 19 is 13f's item and is not repeated here:
its commands, CCCR, FBR, CIS and model are in drivers-13f.md, "SDIO bus and function
protocol".

- **Observed:** 2026-12-13, at main `71ceaaeb`. Linux master `0c2bc7e7`; raspberrypi/linux
  `rpi-6.12.y` `02212865`; RPi-Distro/firmware-nonfree `trixie` `323b1ec6`;
  RPi-Distro/bluez-firmware `pios/trixie` `924fde7d`; RPi-Distro/pi-bluetooth `6d8eeb2f`;
  BlueZ `a083e526`; hostap (w1.fi cgit, master of that date); espressif/qemu
  `esp-develop` `093b0c34` (QEMU 9.2.2 base, release `esp-develop-9.2.2-20261109`);
  georgerobotics/cyw43-driver `fa9627e6`; Infineon/wifi-host-driver `bd99da7b`. The host
  kernel is 7.0.0-44-generic (Ubuntu 24.04).
- **Sources:** cited where used, as `file:line` at the revisions above. Linux paths are
  under drivers/net/wireless/broadcom/brcm80211/ (brcmfmac, ISC licence), drivers/bluetooth/
  (GPL-2.0) and drivers/net/wireless/virtual/mac80211_hwsim_main.c (GPL-2.0). The device
  trees are raspberrypi/linux's arch/arm/boot/dts/broadcom/ and arch/arm64/boot/dts/broadcom/.
  Infineon's public documents (the CYW43438 and CYW43455 datasheets, 002-14796 and
  002-15051) describe pins, power and the host interfaces' electrical side; they do not
  describe the backplane, the SDPCM/BCDC protocol, the ioctl set or the firmware's events.
  **No public specification of the FullMAC protocol exists**: every protocol fact in
  section 1 comes from drivers, which are research references and never copied (13k's
  Method).
- **Reproduced:** partly. Read first-hand: the source lines cited; the version strings of
  five firmware images (`strings` on the RPi-Distro blobs, section 2.1); the host's kernel
  configuration (module present, not loaded; `/dev/vhci` mode 0600 root). Run: one probe of
  clang-20's Xtensa target (section 4.3). Not run: hostapd, `mac80211_hwsim`, btvirt, the
  Espressif QEMU. Sizes are estimates. Clause numbers of IEEE 802.11-2020 marked
  "(check)" are recalled, not read in this session.

Not read, and to be read by the worker first: the two Infineon datasheets (only their
product pages and mirrors were located); IEEE 802.11-2020 itself (free through the IEEE
GET program: confirm); the Wi-Fi Alliance WPA3 Specification (free with registration);
Bluetooth Core 5.4 Vol 4 Parts A and E.

## Top findings

1. **The firmware's own supplicant is not the path to rely on.** Raspberry Pi OS turns off
   both the in-firmware WPA2 handshake (FWSUP) and in-firmware SAE, and lets
   wpa_supplicant do both, to fix failed connections to WPA2/WPA3 mixed networks
   (firmware-nonfree `debian/rpi-brcmfmac.conf`, `feature_disable=0x282000`). The
   firmware images differ in what they offer at all (section 2.1). Plan a **host
   supplicant**: the 4-way handshake over the data channel, SAE through the firmware's
   external-SAE events where the image has `extsae`.
2. **One chip ID covers three parts.** The 43430 chip ID with revision 1 is the
   CYW43438 / 43436s family (A1 silicon); revision 2 and up is the 43436 (B0 silicon).
   Raspberry Pi maps the Pi 3B to the **43436s** firmware image, not Cypress's 43430
   image, and the Zero 2 W to either, by revision (section 1.3).
3. **`mac80211_hwsim` can be used without root after one root step.** Once the module is
   loaded with `radios=0`, an unprivileged process in its own user and network namespace
   can create radios in that namespace (`HWSIM_CMD_NEW_RADIO` is `GENL_UNS_ADMIN_PERM`,
   and the radio's wiphy joins the caller's namespace), run hostapd there, and even
   become the wireless medium itself (`HWSIM_CMD_REGISTER`). The owner must load the
   module and install hostapd (section 2.5).
4. **Phase 10's crypto lacks five pieces** a station needs: SHA-1 with HMAC and PBKDF2
   (excluded by decision 0045), the 802.11 PRF and KDF, AES-CMAC, AES key unwrap (which
   needs AES decryption, also excluded), and hash-to-curve (SSWU). P-256 group arithmetic
   exists, but only in `detail/` (section 2.3).
5. **The Pi 5's Bluetooth UART is not a PL011** but a `brcm,bcm7271-uart` (8250
   family); its Wi-Fi is on the BCM2712's own SDHCI (`sdio2`), not the Arasan. The PL011
   stream in `hal/arm` has no RTS/CTS flow control, which the 4B and Zero 2 W need at
   3 Mbaud; the Pi 3B has no flow-control pins at all and runs at 921,600 baud
   (section 3.1).
6. **Espressif's QEMU models no GPIO matrix and, on the ESP32-C3, not even the output
   and input registers** (only the strap register); the UART, timers, interrupt matrix
   and a pseudo-Ethernet are modelled. It is GPL-2.0, not upstream, and based on QEMU
   9.2.2, a second QEMU to pin beside 11.1.4. **Port the ESP32-C3 first**: RV32IMC fits
   decision 0041's toolchain and multilib, and the fork boots an ELF with `-kernel`
   without Espressif's ROM. clang-20's Xtensa target knows no ESP32 CPU (section 4).

## 1. CYW43xx Wi-Fi (item 19)

### 1.1 What each board has

| Board | Wi-Fi part (chip ID, rev) | SDIO host | WL_ON | Firmware Raspberry Pi maps it to |
|---|---|---|---|---|
| 3B | CYW43438 (43430, rev 1) | Arasan `mmcnr`, GPIO 34-39 | firmware GPIO expander line 1 `WL_ON` | `brcmfmac43436s-sdio.bin`, `.txt` from `brcmfmac43430-sdio.txt`, CLM `cyfmac43430-sdio.clm_blob` |
| Zero 2 W | 43436s (43430, rev 1) or 43436 (43430, rev >= 2) | Arasan `mmcnr`, GPIO 34-39 | not in the DT (a lead: the boot firmware asserts it) | rev 1: `brcmfmac43436s-sdio.bin`; rev >= 2: `brcmfmac43436-sdio.bin` with its CLM |
| 4B | CYW43455 (0x4345, rev 6) | Arasan `mmcnr`, GPIO 34-39 | firmware GPIO expander line 1, via `wifi_pwrseq` | `cypress/cyfmac43455-sdio.bin` (standard or minimal) and CLM |
| 5 | CYW43455 | BCM2712 `sdio2` (`brcm,bcm2712-sdhci`, DDR50) | GPIO 28 regulator `wl_on_reg` | as the 4B |

Sources: bcm2710-rpi-3-b.dts:152-188 (`mmcnr`, `expgpio` line names `BT_ON`, `WL_ON`),
bcm2710-rpi-zero-2-w.dts:149-160, bcm2711-rpi-4-b.dts:278-310, bcm2712-rpi-5-b.dts:68-73,
350-353 and 424-440, bcm2712.dtsi:396-401. The firmware map is the symlink set in
firmware-nonfree `debian/added-firmware/brcm/` (for example
`brcmfmac43430-sdio.raspberrypi,3-model-b.bin -> brcmfmac43436s-sdio.bin`,
`brcmfmac43430b0-sdio.raspberrypi,model-zero-2-w.bin -> brcmfmac43436-sdio.bin`,
`brcmfmac43455-sdio.raspberrypi,5-model-b.bin -> ../cypress/cyfmac43455-sdio.bin`); the
43455's revision mask is from brcmfmac sdio.c:653 (`0xFFFFFDC0`, revisions 6 and up).
None of the four DT nodes has an out-of-band interrupt: **the card interrupt is in-band
on DAT1**, which 13f's SDIO item adds to the `sd` concept.

Consequences for vtr: the 3B and 4B need the firmware's GPIO property (set the expander
line) through the mailbox; `hal/bcm2835`'s `firmware` does not offer it today
(`hal/bcm2835/README.md`). The Pi 5 needs the BCM2712 SDHCI's "cfg" register block
(bcm2712.dtsi:398-400) and DDR50 on top of `hal/sdhci`.

### 1.2 The SDIO backplane transport

On 13f's `sdio::bus` and `sdio::function` (new libraries/storage/sdio):

- **Functions:** F0 is the CCCR; F1 is the backplane (block size 64,
  bcmsdh.c:44); F2 carries frames (block size 512, bcmsdh.c:45; the 43455 keeps 512, its
  F2 watermark is 0x60 and its MESBUSYCTRL 0x50 | enable, sdio.c:54-56). Broadcom adds
  vendor CCCR bytes: 0xF0 card capabilities, 0xF1 card control (bit 1 WLAN reset), 0xF2
  separate-interrupt control (sdio.h:33-49). The IDs: vendor 0x02d0, device 0xa9a6
  (43430), 0x4345 and 0xa9bf (43455) (include/linux/mmc/sdio_ids.h:56-78).
- **F1 registers** (sdio.h:75-128): the backplane window address in 0x1000A, 0x1000B and
  0x1000C (bits 15-8, 23-16 and 31-24 of the window); chip clock CSR 0x1000E; pull-ups
  0x1000F; frame byte counts 0x10019-0x1001C; MESBUSYCTRL 0x1001D; wake-up 0x1001E; sleep
  CSR 0x1001F (KSO bit 0, DEVON bit 1).
- **The window:** a backplane address splits into a 32 KiB window base
  (`& 0xffff8000`) written to the three F1 bytes, and an offset (`& 0x7FFF`) used as the
  CMD52/CMD53 address on F1, with bit 15 (`0x08000`) set for a 32-bit access
  (sdio.h:122-128). A transfer may not cross a window boundary; the driver caches the
  current window and rewrites it only on change.
- **Clocks:** write chip clock CSR with FORCE_HW_CLKREQ_OFF | FORCE_ALP (0x20 | 0x01),
  then request ALP (0x08) or HT (0x10) and poll for ALP_AVAIL (0x40) or HT_AVAIL (0x80)
  (sdio.c:177-191, 3894). Each poll is bounded (a device wait has a bound).
- **Cores:** the chip-common core sits at backplane 0x18000000 (soc.h:9). Each core has
  an AXI wrapper with IOCTL at +0x408 (bit 0 clock, bit 1 force gated clock) and
  RESET_CTL at +0x800 (bit 0 reset), RESET_ST at +0x804 (include/linux/bcma/bcma_regs.h:29-43).
  A core reset is: hold reset with clock and FGC set, release reset, then drop FGC,
  each step read back (brcmfmac chip.c:434, `brcmf_chip_ai_resetcore`). The core list comes
  from the enumeration ROM (EROM) that chip-common's register points to; the model must
  serve one.
- **ARM and RAM:** the 43430 has a Cortex-M3 with a SOCRAM core at backplane 0, and bank 3
  remap disabled for it (chip.c:1290-1301); the 43455 has a Cortex-R4 with tightly
  coupled RAM at 0x198000 (chip.c:710-716). To halt: `set_passive` (chip.c:1379); to
  start: `set_active` with the reset vector, which for the R4 is first written to
  backplane address 0 (sdio.c:3905-3918, `brcmf_sdio_buscore_activate`), and the SDIO
  core's interrupt status is cleared.
- **Interrupts:** the SDIO device core raises the card interrupt; the host reads and
  clears the core's `intstatus` over the backplane, and reads `tohostmailboxdata` for
  HMB_DATA bits: NAK handled, device ready, flow control, firmware ready (0x0008),
  firmware halted (0x0010), and the protocol version in bits 23-16 (sdio.c:254-283).
  `SDPCM_PROT_VERSION` is 4 (sdio.c:290).

### 1.3 Chip and revision probing

Read the 32-bit chip-common ID register at 0x18000000 through the window: bits 15-0 chip
ID, 19-16 revision, 31-28 interconnect type (0 SB, 1 AI; chipcommon.h:222-230,
chip.c:979-999). Then walk the EROM for the cores. The decision table (brcmfmac
sdio.c:649-654, its firmware-name map; firmware-nonfree's symlinks):

| ID | Revision | Part | Firmware family |
|---|---|---|---|
| 43430 (0xA9A6) | 0 | 43430A0 (not on these boards) | refuse |
| 43430 | 1 | CYW43438 / 43436s (A1) | 43436s image (`43430a1-roml` in its version string) |
| 43430 | >= 2 | 43436 (B0) | 43436 image (`43436b0-roml`) |
| 0x4345 | >= 6 | CYW43455 (C0) | cyfmac43455 image |
| 0x4345 | 9 | 43456 | refuse (not on these boards) |

The board is known from the boot path (the mailbox's board revision), so the probe
confirms rather than discovers; a mismatch between the board's expected part and the
probed one is an error, not a guess. The revision numbers for the Pi boards' parts are
inferred from these maps and are on the "To verify" list.

### 1.4 Firmware, CLM and NVRAM loading (under item 8's record)

Order (sdio.c:3399-3438, firmware.c:435-452, common.c:103-194):

1. Halt the ARM (`set_passive`), clocks to ALP.
2. Write the firmware image to RAM from `rambase` by CMD53 through the window, and read
   it back if verifying (sdio.c:3361-3378). The image's first word is the reset vector.
3. NVRAM: parse the text file (key=value lines, comments, whitespace), strip it to
   NUL-separated pairs, pad to a multiple of 4 plus one, and append a length token:
   `(~n << 16) | n` with `n` the padded length in words. Write it at the end of RAM
   (`rambase + ramsize - length`). The MAC address may be inserted (`macaddr=`).
4. Release the ARM (`set_active`), then wait for HT clock and for HMB_DATA FWREADY, with
   a bound.
5. Enable F2, wait for its I/O Ready (bounded), set the F2 watermark.
6. CLM: the `clmload` iovar in chunks of at most 1400 bytes, each with a header of flag
   (DL_BEGIN 0x0002 on the first, DL_END 0x0004 on the last, handler version 1 in bits
   15-12), type DL_TYPE_CLM 2 and length; then read `clmload_status`
   (fwil_types.h:185-194).

The NVRAM `.txt` files are GPL-2 (Linaro, Raspberry Pi; firmware-nonfree
`debian/copyright`:613-617); the 43430/43455 images and CLM blobs are under Cypress's
redistribution licence, "solely for use in connection with Cypress integrated circuit
products" (copyright:2157); the 43436 and 43436s images under a Synaptics licence. All
of this is item 8's record: none of it enters the repository.

### 1.5 The FullMAC command and event protocol

- **SDPCM frame** (sdio.c:1330-1351): a 4-byte hardware header (length, then its ones'
  complement) and an 8-byte software header: sequence number (byte 0), channel (bits
  11-8: 0 control, 1 event, 2 data, 3 glom), next length, data offset (byte 3), flow
  control mask, credit window (the highest sequence the device accepts), reserved. A
  frame is padded to the F2 block size. The host may send only while its sequence is
  within the device's credit window; the device's credit arrives in every received
  header. Glom (channel 3) super-frames carry several frames; a first version can
  refuse glom by not enabling `bus:txglom` and still must parse a glom descriptor if
  the firmware sends one (to verify).
- **BCDC control** (bcdc.c:25-60): a 16-byte header of command (32-bit), length, flags
  (bit 0 error, bit 1 set, bits 15-12 interface, bits 31-16 request ID) and status, then
  the payload. Commands are numbered ioctls (fwil.h): GET_VERSION 1, UP 2, DOWN 3,
  SET_INFRA 20, SET_AUTH 22, GET_BSSID 23, SET_SSID 26, SET_KEY 45, DISASSOC 52, SET_PM
  86, GET_REVINFO 98, SET_WSEC 134, GET_BSS_INFO 136, GET_VAR 262, SET_VAR 263,
  SET_WSEC_PMK 268. An iovar is GET_VAR or SET_VAR with a NUL-terminated name and its
  value; `bsscfg:` names add an interface index.
- **BCDC data** (bcdc.c:48-60): a 4-byte header (flags with protocol version 2 in bits
  7-4, priority, interface in flags2, data offset in words) before an Ethernet frame.
- **Events** (fweh.h:202-250): an Ethernet frame of type 0x886C with a Broadcom header
  (subtype 32769, OUI 00:10:18, user subtype 1), then a big-endian message: version,
  flags, event type, status, reason, auth type, data length, peer address, interface
  name and index, then data. The event mask is the `event_msgs` iovar (and
  `event_msgs_ext` for numbers above 127).
- **A station needs** (from cfg80211.c and common.c call sites): `cur_etheraddr`, `ver`,
  `cap`, `clmload`, `country`, `event_msgs`, `mpc`, UP; scanning by `escan` with
  ESCAN_RESULT (69) events; join by `join` (or SET_SSID) with `wpa_auth`, `wsec`, `mfp`,
  `sup_wpa` (0 for a host supplicant), `wpaie` (the RSN element to send), and
  SET_INFRA/SET_AUTH; then events SET_SSID (0), AUTH (3), ASSOC (7), LINK (16), DEAUTH
  (5), DEAUTH_IND (6), DISASSOC_IND (12); keys by SET_KEY or `wsec_key` after the
  handshake; `assoc_info`, `assoc_req_ies`, `assoc_resp_ies` for the elements the
  handshake must check. External SAE, where present: events EXT_AUTH_REQ (187) and
  EXT_AUTH_FRAME_RX (188), the `mgmt_frame` iovar to send authentication frames and
  `auth_status` to report the result with the PMK and PMKID (brcmfmac cyw/core.c:17-226).
- **Event numbers and iovar layouts differ between firmware vendors and versions**
  (brcmfmac's `fwvid` split: Broadcom, Cypress and Synaptics images). Every layout the
  driver relies on is a "To verify" entry, tied to a firmware version string.

### 1.6 What the protocol model must reproduce

A simulated chip behind 13f's `sim_sdio` function, written from section 1.2 to 1.5, so
the driver is tested without the part:

- **Backplane:** F1 window registers, 32-bit access flag, window-crossing refusal;
  chip-common ID (each row of 1.3), an EROM listing the cores, wrapper IOCTL and reset
  registers with read-back, a clock CSR whose ALP and HT become available after N polls
  (and never, for the bounded-failure test); RAM of the part's size at its `rambase`.
- **Boot:** accept a "firmware" (any bytes), check the NVRAM length token at the end of
  RAM, refuse a bad token (the real chip hangs: the model reports FWHALT), and on
  `set_active` start the simulated firmware, which raises FWREADY in HMB_DATA.
- **Frames:** SDPCM in both directions with sequence numbers and a credit window
  (the model can withhold credit), F2 block padding, glom if enabled; malformed headers
  from the device side for the fuzz target (length and complement disagree, offset past
  the frame, channel 15, sequence gaps).
- **Firmware:** a BCDC command processor with the iovars of 1.5 and their error
  statuses; a CLM loader that checks the chunk flags; a scan that returns configured
  BSS entries as ESCAN_RESULT events; a join state machine (open, WPA2-PSK, SAE) that
  emits the events in the order the real firmware does (the order is itself a "To
  verify" item); EAPOL frames carried on the data channel to and from a peer.
- **The peer:** an in-process AP (the vtr test side's own 4-way and SAE responder,
  using the standards' vectors) for ctest, and, on Linux, a bridge to hostapd over
  `mac80211_hwsim` (section 2.5).
- **Faults:** firmware trap (SDPCM shared area trap flag, sdio.c:296-300), a command
  never answered, a lost card interrupt, a card removed.

The fuzz target takes SDPCM frames from the device side (headers, BCDC responses,
events, data headers, glom descriptors).

### 1.7 Risks

- The protocol is documented only by drivers; layouts drift across firmware versions
  and vendors (Broadcom, Cypress, Synaptics). Pin each image by its version string in
  the model and in the README.
- The 43436 image (`9.88.4.121`, built 2026-11-19) carries no feature list in its version
  string, unlike the others; what it offers is known only at run time (`cap`).
- The Pi 3B uses a CLM blob from Cypress's 43430 image with Synaptics' 43436s firmware;
  whether they agree is unknown.
- Power: the 3B and 4B switch WL_ON through the firmware's GPIO expander; vtr has no
  call for it yet.
- SDIO at 50 MHz (high speed) and DDR50 on the Pi 5 need the speed-mode item of 13f.

### 1.8 To verify on hardware (draft)

1. Chip-common ID and revision on each board (43430 rev 1 on the 3B; rev 1 or >= 2 on
   the Zero 2 W; 0x4345 rev 6 on the 4B and 5).
2. The EROM core list and the core revisions; SOCRAM size (43430) and TCM base 0x198000
   (43455).
3. The NVRAM token format and placement, accepted by each image.
4. ALP and HT poll counts at power-up; the FWREADY delay after `set_active`.
5. The F2 watermark and MESBUSYCTRL values on the 43455; 64/512 block sizes.
6. That the boot firmware leaves WL_ON asserted on the 3B and Zero 2 W, and the
   expander line number on the 3B and 4B.
7. In-band DAT1 interrupts on the Arasan and on the BCM2712 SDHCI.
8. The event order of a join (SET_SSID, AUTH, ASSOC, LINK) per image.
9. The `cap` string of each image, and `extsae` and `mfp` in it (section 2.1).
10. The layouts of `wsec_key`, `escan`, `join`, `mgmt_frame` and `auth_status` per image.
11. CLM load status per image; the Pi 3B's mixed CLM.
12. The Pi 5's SDIO DDR50 at 1.8 V signalling.

## 2. WPA2 and WPA3 personal (item 19's last bullet)

### 2.1 What each firmware image offers

From the version strings of the images Raspberry Pi ships (read first-hand with
`strings`; the feature words are the firmware's build options):

| Image (used on) | Version | `idsup` (4-way in firmware) | `idauth` | `mfp` | `extsae` (host SAE) | `sae` (SAE in firmware) |
|---|---|---|---|---|---|---|
| brcmfmac43436s-sdio.bin (3B, Zero 2 W rev 1) | 7.45.96.s1, 2023-06-14 | yes | yes | yes | yes | no |
| brcmfmac43436-sdio.bin (Zero 2 W rev >= 2) | 9.88.4.121, 2026-11-19 | ? | ? | ? | ? | ? |
| cyfmac43430-sdio.bin (Cypress, unused by RPi on these boards) | 7.45.98, 2021-07-19 | yes | yes | no | no | no |
| cyfmac43455-sdio-standard.bin (4B, 5) | 7.45.265, 2023-08-29 | no | no | yes | yes | no |
| cyfmac43455-sdio-minimal.bin (4B, 5, alternative) | 7.45.241, 2021-11-01 | yes | yes | yes | no | no |

"?" means the string names no features; only the run-time `cap` iovar answers. brcmfmac
reads `sae ` (with the space), `idauth` and `sae_ext` from `cap`, and `sup_wpa` and
`mfp` as iovars (feature.c:38-49, 334-343); the version-string words and the `cap` words
need not match exactly (to verify).

What this means:

- **WPA2-PSK** works on every image with a host supplicant (`sup_wpa` 0, EAPOL on the
  data channel, keys installed after the handshake). The in-firmware path (`idsup`)
  exists on some images but not on the 43455 standard image, and Raspberry Pi turns it
  off everywhere (firmware-nonfree `debian/rpi-brcmfmac.conf`).
- **WPA3-SAE** needs `extsae` for a host SAE: present on the 43436s and 43455 standard
  images, absent on the 43455 minimal image and Cypress's 43430 image. No shipped image
  has in-firmware SAE. **PMF** (required by WPA3) needs `mfp`: absent on Cypress's
  43430 image, which is one more reason the 3B runs the 43436s image.
- So: a host supplicant for both; SAE frames through EXT_AUTH_REQ, `mgmt_frame` and
  `auth_status`; the composition names the image and the driver refuses WPA3 when
  `cap` lacks `extsae` or `mfp`.

### 2.2 The host supplicant's work on a FullMAC part

- **4-way handshake** (802.11-2020 12.7.6, check): receive M1 (ANonce), derive the PTK,
  send M2 (SNonce, the RSN element, MIC), receive M3 (verify the MIC, the RSN element
  against the beacon's, unwrap the GTK and IGTK KDEs with the KEK), send M4, install
  the pairwise, group and integrity keys in the firmware. Replay counters, retries with
  a bound, and the group-key handshake (12.7.7, check) for rekeying.
- **Key derivation:** PMK = PBKDF2-HMAC-SHA1(passphrase, SSID, 4096, 32) for PSK (AKM 2
  and 6); PTK = PRF-384 (HMAC-SHA1, AKM 2) or KDF-SHA256 (AKM 6 and 8) over the
  addresses and nonces; EAPOL-Key MIC HMAC-SHA1-128 (key descriptor version 2) or
  AES-128-CMAC (version 3, and AKM 8 with version 0); key data wrapped with AES key wrap
  (RFC 3394).
- **SAE** (12.4, check): commit (scalar and element on group 19, P-256) and confirm,
  anti-clogging tokens, the password element by **hunting and pecking** (a
  constant-time loop of at least 40 iterations with quadratic-residue blinding) or by
  **hash-to-element** (H2E: the PT from HKDF-SHA256 and the simplified SWU map of
  RFC 9380, then PWE = val · PT). H2E is the defence against the Dragonblood timing and
  cache attacks; hunting and pecking is still needed for APs without H2E. Then the
  4-way handshake with the SAE PMK (AKM 8). Groups 20 (P-384) are optional.
- **PMF:** the firmware with `mfp` protects management frames once given the IGTK;
  SA Query handling by the firmware is to verify.

### 2.3 What phase 10's crypto has, and what is missing

From `libraries/security/crypto/README.md` and its headers:

| Need | In `crypto` | Gap |
|---|---|---|
| SHA-256, HMAC-SHA256, HKDF-SHA256 | `sha256`, `hmac<H>`, `hkdf_extract`, `hkdf_expand` | none |
| SHA-1, HMAC-SHA1, PBKDF2-HMAC-SHA1 | no: decision 0045 excludes SHA-1 ("No SHA-1 or MD5") | a scoped amendment to 0045: SHA-1 for 802.11 key derivation only |
| 802.11 PRF and KDF | no | small, on `hmac<H>` (a supplicant library, not `crypto`) |
| AES-128-CMAC (RFC 4493) | no | planned in phase 13c's foundations item |
| AES key wrap and unwrap (RFC 3394) | no; AES decryption is "Not supported" | unwrap needs the inverse cipher |
| P-256 point add, scalar multiply, encode, decode, on-curve | yes, internal: `detail/weierstrass.hpp` | a public group API (scalar arithmetic mod n, negation, constant-time select) |
| Square root and Legendre symbol mod p | `mp::mont_pow` exists (p = 3 mod 4: both are one exponentiation) | wrappers, constant time |
| SSWU map to P-256 (RFC 9380 6.6.2) | no | new, with RFC 9380's vectors |
| Random scalars | `hmac_drbg` | none |
| AES-CCM (CCMP) | no | not needed by the station (firmware encrypts); needed by a test peer that carries data frames (13c's AES-CCM item) |
| BIP-CMAC-128 | no | not needed while the firmware has `mfp` |

### 2.4 Test vectors the standards publish

- IEEE 802.11-2020 Annex J (check the numbering in the text): the PRF vectors, the
  pass-phrase-to-PSK vectors, CCMP and BIP vectors, and **J.10, the SAE vector** (cited
  by hostapd's src/common/common_module_tests.c:260, which checks both the hunting-and-
  pecking PWE and the H2E PT against it). 802.11-2024 adds J.12 and J.13 (PASN, not
  needed).
- RFC 6070 (PBKDF2-HMAC-SHA1), RFC 2202 (HMAC-SHA1), RFC 4493 (AES-CMAC), RFC 3394
  section 4 (key wrap), RFC 5869 (HKDF, already used), RFC 9380 appendix J
  (P256_XMD:SHA-256_SSWU_RO_ and _NU_; H2E uses SSWU with its own seed derivation, so
  only the map itself is checked by these).
- RFC 7664 (Dragonfly) describes the exchange SAE derives from; as recalled it carries
  no test vectors (check).
- hostapd's module tests (BSD licence) list the same vectors with their sources
  (src/crypto/crypto_module_tests.c: RFC 3394 at :510-594, RFC 6070 at :1402, RFC 4231,
  RFC 5869). The vectors are facts; the code is not copied.

### 2.5 hostapd over `mac80211_hwsim`, unprivileged

Read in the kernel source (not run):

- `mac80211_hwsim` is a module (here: present, not loaded). Loading it needs root.
  Its `radios` parameter defaults to 2 (mac80211_hwsim_main.c:51-52); `radios=0` creates
  none.
- `HWSIM_CMD_NEW_RADIO`, `HWSIM_CMD_DEL_RADIO` and `HWSIM_CMD_REGISTER` carry
  `GENL_UNS_ADMIN_PERM` (:7212-7237) and the family is `netnsok` (:7257). Generic
  netlink checks that flag as CAP_NET_ADMIN **in the user namespace that owns the
  caller's network namespace** (net/netlink/genetlink.c:1188-1190). A new radio's wiphy
  is placed in the caller's namespace (:5754-5758) and its netgroup (:6144), so radios in
  different namespaces do not hear each other. `HWSIM_ATTR_DESTROY_RADIO_ON_CLOSE` ties
  a radio's life to the socket that made it.
- nl80211's commands hostapd uses (start AP, keys, stations, frame registration) are
  `GENL_UNS_ADMIN_PERM` too; the regulatory commands (`SET_REG`, `REQ_SET_REG`) need
  init-namespace admin (nl80211.c:20636-20649), so the test's hostapd.conf sets no
  `country_code`.
- `HWSIM_CMD_REGISTER` makes the caller the medium for its namespace: every frame a
  radio sends goes to it, and it delivers frames with `HWSIM_CMD_FRAME` (wmediumd's
  interface).

So the test is: `unshare` a user and network namespace (works here:
`kernel.apparmor_restrict_unprivileged_userns` is 0), create one radio, run hostapd on it
(WPA2-PSK, then SAE with `sae_pwe` 0, 1 and 2), and register as the medium. The vtr side
is the simulated CYW43 firmware of 1.6 with its air side bridged to the medium: it sends
and receives raw 802.11 frames (probe, authentication, association, EAPOL data), and its
host side is the real vtr driver and supplicant. That the medium can inject a station's
frames with no second radio is a design to prove in the first test (a second radio with
the installed wpa_supplicant 2.10 is the fallback, and also the harness's own check).
The test skips, not fails, when the module is absent.

**What the owner would have to enable** (system changes, so the owner's to make):
1. `modprobe mac80211_hwsim radios=0`, and to keep it, a modules-load.d entry with an
   options line for `radios=0` (radios=0 keeps NetworkManager from seeing two idle
   radios);
2. hostapd: the Ubuntu package, or a per-user build under ~/.local/opt (BSD; it needs
   the libnl-3 and libnl-genl-3 development headers, not installed here, and OpenSSL's
   or its internal crypto for SAE).
Nothing else needs root.

### 2.6 Risks

- The supplicant is a security-critical parser of EAPOL-Key frames and RSN elements: it
  ships a fuzz target (key frames, KDEs, RSN and RSNX elements, SAE commit and confirm
  bodies).
- Constant time: the hunting-and-pecking loop and the SAE scalar operations must be
  constant time; the crypto library's `declassify` test hooks extend to them.
- SHA-1 enters the tree (0045 amendment); its use must stay confined to 802.11.
- The firmware's EAPOL timing (it may time out the handshake while the host computes
  PBKDF2's 4096 iterations on a Cortex-A53: compute the PMK before joining, and cache
  it per SSID).

### 2.7 To verify on hardware (draft)

1. A WPA2-PSK join with `sup_wpa` 0 on each image; key installation by `wsec_key`.
2. SAE through `extsae` on the 43436s and 43455 standard images, H2E and hunting and
   pecking, against a WPA3 AP.
3. PMF: IGTK installation, SA Query, protected deauthentication.
4. The handshake timeout the firmware applies, against the PMK computation time.
5. WPA2/WPA3 transition-mode networks.

## 3. Bluetooth (item 20)

### 3.1 What each board has

| Board | BT UART | Pins and flow control | Speed Raspberry Pi uses | BT power |
|---|---|---|---|---|
| 3B | PL011 `uart0` | GPIO 32, 33; no RTS/CTS | 921,600 | expander line 0 `BT_ON` |
| Zero 2 W | PL011 `uart0` | GPIO 30-33, RTS/CTS | 3,000,000 | GPIO 42 |
| 4B | PL011 `uart0` | GPIO 30-33, RTS/CTS | 3,000,000 | expander line 0 |
| 5 | `uarta`, `brcm,bcm7271-uart` at 0x7d50c000 (8250 family, `reg-shift` 2, 96 MHz clock) | GPIO 24 RTS and its group, RTS/CTS | 3,000,000 | GPIO 29 |

Sources: bcm2710-rpi-3-b.dts:121-128 and 190-194, bcm2710-rpi-zero-2-w.dts:119-138 and
232-237, bcm2711-rpi-4-b.dts:59-60 and 257-260, bcm271x-rpi-bt.dtsi (compatible
`brcm,bcm43438-bt`, `max-speed` 3000000), bcm2712-rpi-5-b.dts:357-381, bcm2712.dtsi:204-209;
the speeds from pi-bluetooth's `btuart` (four UART pins: 3,000,000 with flow control;
two: 921,600 without; the mini UART: 460,800). The patch files (bluez-firmware
`debian/firmware/`): BCM43430A1.hcd, BCM43430B0.hcd, BCM4345C0.hcd, BCM4345C5.hcd and
SYN43430A1.hcd, SYN43430B0.hcd, under Cypress and Synaptics licences.

### 3.2 The protocol

- **H4** (Core Vol 4 Part A, check): a one-byte indicator before each packet: 0x01
  command, 0x02 ACL, 0x03 SCO, 0x04 event, 0x05 ISO. Commands are opcode (16-bit LE) and
  length; events code, length; ACL handle and flags (16-bit), length (16-bit).
- **Bring-up** (btbcm.c:215-290, hci_bcm.c:178-215 and the setup at :585-630):
  1. power on (shutdown line high), the controller at 115,200 baud;
  2. HCI Reset (0x0C03), then Read Local Version (0x1001): the LMP subversion names the
     part (btbcm.c:495-518: 0x2209 BCM43430A1, 0x410c BCM43430B0, 0x6119 BCM4345C0,
     0x6606 BCM4345C5) and so the HCD file;
  3. optionally raise the speed: 0xFC45 (UART clock to 48 MHz, above 3 Mbaud only) and
     0xFC18 Update Baud Rate (2 bytes zero, 32-bit rate), then change the host UART;
  4. 0xFC2E Download Minidriver, wait 50 ms, then send the HCD file, which is a sequence
     of HCI commands (opcode, length, parameters; in practice Write RAM 0xFC4C chunks and
     a final Launch RAM 0xFC4E), each answered by Command Complete; wait 250 ms;
  5. the controller is back at its default speed: set the host to 115,200 again, HCI
     Reset (then 100 ms), Read Local Version again, and raise the speed again;
  6. the address: a default BD_ADDR (for example AA:AA:AA:AA:AA:AA on the 43430A1,
     btbcm.c:27-32 and 119-133) means unprogrammed; set one with 0xFC01 Write BD_ADDR.
     Where the Pi gets its BD_ADDR (the firmware's property, derived from the serial) is
     item 8's and 20's question.
- Every step has a bound; a command answered by Command Status with an error, or not at
  all, fails the bring-up with the opcode named.

### 3.3 A simulated controller, and Linux peers

- **vtr's own model** (needed in any case): an H4 byte stream controller that answers
  Reset, Read Local Version (configurable subversion per part), Read BD_ADDR, the vendor
  commands of 3.2 (Download Minidriver, Write RAM, Launch RAM with its "speed falls back"
  effect, Update Baud Rate, Write BD_ADDR), and refuses with "unknown command" otherwise;
  faults: a dropped byte, a wrong indicator, a Command Complete for the wrong opcode, no
  answer, a corrupted HCD (short command). The fuzz target is the event parser (H4
  framing and event bodies) from the controller side.
- **btvirt** (BlueZ emulator, LGPL-2.1-or-later): `btvirt -s` serves virtual
  controllers as H4 over Unix sockets (`bt-server-bredrle`, `-le`, ...; emulator/main.c:46-60,
  184-187 and 318-349; server.c:113-200, the H4 reader), and `-t` over TCP port 45550. It needs no `/dev/vhci`
  and no root. Its controller answers Reset and Read Local Version (emulator/btdev.c:716-
  742, 791-792) and answers vendor commands with Command Status "unknown command"
  (btdev.c:9513-9589), so **it cannot test the patch download**, but it is a real peer for
  the standard bring-up and later for 13c's L2CAP, ATT and GATT. Not installed here: it is
  built from BlueZ's source with its testing tools enabled, or from a distribution
  package (which one carries it is unverified).
- **On QEMU:** QEMU's `-serial unix:PATH` can connect the raspi3b or raspi4b PL011 that
  the image uses for Bluetooth to btvirt's socket, an end-to-end H4 test on the board
  model (QEMU models no flow control or baud rate; to prove).
- **`/dev/vhci`** (hci_vhci) is the opposite direction: a userspace program acts as the
  controller for the Linux kernel's host stack. It is what 13c plans for BLE with BlueZ;
  here it is `crw-------` root, so 13c needs the owner to grant access (a udev rule or
  ACL). Item 20 does not need it.

### 3.4 Risks

- The 3B has no flow control: 921,600 baud without RTS/CTS relies on the host draining
  the PL011's small receive FIFO in time (interrupt latency on the single core).
- `hal/arm`'s PL011 stream has no RTS/CTS (`hal/arm/README.md`, "Not supported"); the 4B
  and Zero 2 W need it at 3 Mbaud. The Pi 5 needs an 8250-family driver: `hal/riscv` has
  an NS16550 (`hal/riscv/include/vtr/riscv/ns16550.hpp`) that could be extracted to a
  portable place rather than copied.
- The HCD files are vendor blobs (item 8's record).

### 3.5 To verify on hardware (draft)

1. LMP subversion per board; which HCD each needs (43430A1 vs 43430B0 vs 4345C0/C5, and
   the SYN variants on Synaptics parts).
2. Power-on delay after the shutdown line; the default speed 115,200.
3. The 50 ms and 250 ms waits around the download; the speed fallback after Launch RAM.
4. 3 Mbaud with RTS/CTS on the 4B, Zero 2 W and 5; 921,600 without on the 3B; the PL011
   clock that the divisors assume.
5. The default BD_ADDR per part, and where the board's real address comes from.

## 4. ESP32 (item 22)

### 4.1 Espressif's QEMU fork: the facts a decision record needs

- **What:** github.com/espressif/qemu, branch `esp-develop`, "Fork of QEMU with Espressif
  patches", based on QEMU 9.2.2 (`VERSION`). Machines: ESP32 and ESP32-S3 (Xtensa,
  hw/xtensa/esp32.c, esp32s3.c) and ESP32-C3, C5, C6, C61, H2, H4, P4 (RISC-V,
  hw/riscv/). Espressif's feature table (esp-toolchain-docs `qemu/README.md`) lists
  supported only ESP32, S3 and C3, and says Espressif does not provide support for it.
- **Peripherals** (that table, checked against the tree for GPIO): all three: UART,
  interrupt matrix, GPIO strap, SPI NOR flash with its MMU and encryption, eFuse, RNG,
  AES, SHA, RSA, timer groups, TWAI, a pseudo-Ethernet (OpenCores Ethernet MAC, "not a
  real hardware peripheral"), an RGB framebuffer; ESP32 adds SD/MMC, LEDC, two cores and
  PSRAM; S3 and C3 add GDMA, HMAC, digital signature and SYSTIMER; C3 has DirectBoot and
  USB serial/JTAG (hw/misc/esp32c3_jtag.c). **Not modelled on any of the three:** Wi-Fi,
  Bluetooth, USB, RMT, general SPI, I2C, I2S, ULP, and the GPIO matrix and IOMUX. In the
  tree, the shared GPIO model's output, enable and input registers are wired only on the
  P4 (hw/gpio/esp32p4_gpio.c sets `out_off`; the ESP32, S3, C3, C6 and H2 files set none),
  so on the C3 only the strap register answers.
- **CPU:** the fork's RISC-V core is RV32IMC (target/riscv/esp_cpu.c:801, "A extension
  which isn't present on C3"), with PMP and Espressif's interrupt handling.
- **Boot:** `-kernel app.elf` (or `-bios`) loads an ELF and starts at its entry, with no
  ROM (hw/riscv/esp32c3.c:267-305); without it the machine needs the `esp32c3-rom.bin`
  ROM image; flash is `-drive if=mtd`.
- **Licence:** GPL-2.0-or-later (the files' headers; QEMU's `LICENSE`). GitHub reports
  NOASSERTION because of QEMU's mixed licence file. A tool, not linked into vtr.
- **Install:** release assets per host, with a SHA-256 checksum file:
  `qemu-riscv32-softmmu-esp_develop_9.2.2_20261109-x86_64-linux-gnu.tar.xz` and the
  `xtensa` one; a per-user install under ~/.local/opt fits the standing direction for
  dev toolchains. The prebuilt binary's shared libraries (libgcrypt, libslirp, SDL2,
  glib) are installed on this host; that it runs is unverified. Or build from the
  `-src.tar.xz` with `--target-list=riscv32-softmmu`.
- **Upstream:** none of it is in QEMU mainline (no ESP machine in the pinned 11.1.4 tree);
  Espressif's documentation hopes the patches "will eventually" go upstream. Active:
  pushed 2026-11-20, releases about every six months.
- **Precedent:** decision 0049 pins QEMU 11.1.4 for the boards; this would be a second,
  separate QEMU binary for one target, pinned by release tag and checksum.

### 4.2 Which chip first: the ESP32-C3

- **Toolchain:** the C3 is RV32IMC. Decision 0041's xPack GCC 15.2 already links libgcc
  from its `rv32imc/ilp32` multilib (confirmed: `-print-multi-lib`), so the C3 needs a
  preset with `-march=rv32imc_zicsr_zifencei`, not a new toolchain. The Xtensa chips
  need Espressif's GCC (crosstool-NG `xtensa-esp-elf`) or Espressif's LLVM fork: clang-20
  lists an `xtensa` target, but its only CPU is `generic`, it rejects `-mcpu=esp32`, and
  it emits the call0 ABI with `__mulsi3` calls for a multiply (probe below).
- **Profile:** single core, like the single-core-first rule; 400 KB SRAM.
- **What differs from 0041's `virt` profile, and is work:**
  - no A extension: the run loop's interrupt handoff cannot use `amo*` or `lr/sc`; 32-bit
    atomics become libcalls (`__atomic_*_4`) that the platform must provide by masking
    interrupts (`mstatus.MIE`), or the handoff uses only loads, stores and a masked
    section. Decision 0041's table ("32-bit atomics inline (A extension)") does not hold;
  - no Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp;
  - no CLINT `mtime`: the timer is SYSTIMER; interrupts come through the interrupt
    matrix to 31 CPU lines, not a PLIC;
  - console: UART0 (modelled) or USB serial/JTAG (modelled on the C3).
- **GPIO:** item 22's "GPIO" cannot be tested on the fork for the C3 (only the strap
  register); it is tested against vtr's own register model, as other unmodelled parts
  are, or the fork's GPIO model gains the C3 offsets (a patch to a third-party tool:
  avoid).
- **Later:** the C6 (RV32IMAC, Wi-Fi 6, 802.15.4) is the chip phase 13c names for Thread;
  the fork has a C6 machine, but Espressif's table does not list it as supported and the
  fork's shared CPU is RV32IMC (whether the C6 machine adds A was not checked).

### 4.3 The Xtensa probe

`clang-20 --target=xtensa -print-supported-cpus` lists only `generic`;
`-mcpu=esp32` is "unknown target CPU"; `-O2 -S` of `int f(int a, int b) { return a*b+3; }`
emits `l32r` of `__mulsi3` and `callx0` (Ubuntu clang 20.1.2, 2026-12-13, this host).

### 4.4 Risks

- A second QEMU, a fork on an older base, unsupported by its vendor.
- The C3's lack of atomics touches the executor's portable code paths, not only the HAL.
- No radio is emulated on any ESP chip: Wi-Fi and BLE on an ESP32 are phase 15 work
  against vendor blobs, outside this item.

### 4.5 To verify on hardware (draft)

1. Boot of a vtr image without Espressif's second-stage bootloader (DirectBoot on the
   C3; the image header the ROM expects).
2. SYSTIMER rate and the interrupt matrix mapping.
3. UART0 divisor at the real APB clock; USB serial/JTAG enumeration.
4. GPIO output, input and the matrix (unmodelled).
5. Flash cache and MMU set-up the ROM leaves.

## 5. Recommended order

At most two build-heavy workers. Item 19 depends on 13f's SDIO item and its speed-mode
item; items 20 and 22 depend on nothing unfinished.

1. **Item 22's decision record, then the C3 port** (small to medium: a preset, a
   platform, a timer and interrupt driver, a UART). Independent of everything else.
2. **Item 20, Bluetooth** (medium): the H4 transport over `io::byte_stream`, the
   Broadcom bring-up and patch download against vtr's simulated controller, then btvirt
   as a peer over a Unix socket. Before it: RTS/CTS in the PL011 stream and the
   firmware GPIO property; for the Pi 5, the 8250-family UART.
3. **Crypto prerequisites for item 19** (medium; 13c's AES-CMAC item overlaps): the 0045
   amendment for SHA-1, then SHA-1, HMAC-SHA1, PBKDF2, AES decryption and key wrap,
   CMAC, the P-256 group API and SSWU, each with its vectors.
4. **Item 19's transport** (large), after 13f's SDIO: the backplane, probing, firmware
   loading, SDPCM and BCDC against the chip model, with the fuzz target.
5. **Item 19's supplicant** (large): the 4-way handshake, then SAE (hunting and pecking,
   then H2E), against the vectors and the in-process AP; then hostapd over
   `mac80211_hwsim` once the owner has enabled it.

## 6. What changes 13k's items (for the lead)

- Item 19 needs, and its text does not name: the firmware GPIO property for WL_ON (3B,
  4B); the BCM2712 SDHCI variant and DDR50 (Pi 5); 13f's in-band card interrupt; and the
  crypto additions of 2.3, of which SHA-1 needs an amendment to decision 0045. "WPA2
  and WPA3 personal on phase 10's crypto" is not possible on phase 10's crypto as it
  stands.
- Item 19's hostapd test needs the owner to load `mac80211_hwsim` (radios=0) and install
  hostapd; the rest runs unprivileged.
- Item 20 needs RTS/CTS flow control in the PL011 stream, the firmware GPIO property for
  BT_ON (3B, 4B), and an 8250-family UART for the Pi 5.
- Item 22's "GPIO ... on that emulator" cannot hold for the C3 (or the ESP32 and S3):
  the fork models no GPIO output or input there; GPIO goes against a register model.
  Decision 0041's RV32 profile assumes the A extension, which the C3 lacks.
- Item 8's record has more files to cover than it lists: per-board Wi-Fi images from two
  vendors (Cypress, Synaptics), CLM blobs, GPL-2 NVRAM text, and six HCD patches.
- Phase 13c's BLE item plans `/dev/vhci`, which is root-only here; btvirt over a Unix
  socket needs no privilege.
