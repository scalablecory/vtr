# The check sheet for a Raspberry Pi 3B

Moved word for word from [the plan](../phase-15d-rpi-3b.md).

## A check sheet for a Pi 3B

A check sheet for a Pi 3B: what the drivers show only on a model or on QEMU, and how
to see it on the board. Nobody has followed it yet, and no image has booted on a
board; item 9 and phase 15d are that work. The files and settings of the first list
are from memory of Raspberry Pi's documentation, not tried.

**Prepare once.**
1. Build: `tools/check.py build -p qemu-aarch64-kernel
   kernel_bcm_demo,kernel_mini_uart_demo,kernel_bus_demo,kernel_bus_irq_demo,kernel_usb_kbd_demo,kernel_usb_hotplug_demo,kernel_usb_storage_demo,rpi_3b_sd,rpi_3b_sdhost`.
   The images are `build/qemu-aarch64-kernel/vtr/aarch64-kernel/<name>.img`, the last
   two in `vtr/rpi-3b/` beside it.
2. A card of 4 GB or more, its first partition FAT32, holding `bootcode.bin`,
   `start.elf` and `fixup.dat` from Raspberry Pi's firmware repository.
3. Beside them `raspi3b_mini_uart.dtb`, from the images' directory. It has to be this
   tree: the images take clock rates from fixed clocks, which Raspberry Pi's own
   tree does not have.
4. `config.txt`: `arm_64bit=1`, `kernel=kernel8.img`, `enable_uart=1`,
   `core_freq=250`, `core_freq_min=250`, `device_tree=raspi3b_mini_uart.dtb`, one a line.
5. A 3.3 V serial adapter: its ground to pin 6 of the header, its RX to pin 8, its TX
   to pin 10; 115200 baud, 8N1.

**For each row** copy the image to the card as `kernel8.img`, plug in what the row
says, power the board on and read the serial log. It starts with "vtr: AArch64
kernel-image platform (entered at EL2, running at EL1)" and ends with "vtr: finished
with status 0"; any other status is a failure, and the line before says of what. After
it the board is off until its power is cut. No log at all is item 9's problem, or the
serial wiring, not the row's. Keep each log and record it (`tools/boards.py record
rpi-3b IMAGE LOG`). It takes only a log with the line "vtr: counter 19200 kHz": the
board's counter runs from its 19.2 MHz crystal, and QEMU's at 62500 kHz. If the
board prints another number, that line in `platforms/support/rpi-3b.json` is wrong.

| Shows | Image | Plug in | The log should say | If not |
|---|---|---|---|---|
| The platform, first of all | `kernel_bcm_demo` | nothing | "vtr: counter 19200 kHz", "system timer: 5 of 5 matches by interrupt", "generic timer: woke", "entropy: bcm2835-rng, 64 bytes", "bcm demo ok" | Do no other row. |
| The mini UART as the console | `kernel_mini_uart_demo` | nothing | "mini uart: hello from the AUX UART", "bcm demo ok" | The demo fails when the console is another UART. |
| High speed SD, on the Arasan controller | `rpi_3b_sd` | the boot card | "4-bit bus at 41666666 Hz", "no test pattern: 1024 blocks read twice, the same; nothing written", "sd demo ok" | About 20.8 MHz: high speed was refused or failed, and the driver went back (`hal/sdhci/README.md`, High Speed Enable). |
| The other SD controller, SDHOST | `rpi_3b_sdhost` | the boot card | "sd: SDHOST at", "4-bit bus at", the same line on 1024 blocks, "sd demo ok" | `hal/bcm2835/README.md`, "To verify on hardware". |
| DMA, and I2C | `kernel_bus_demo` | A 24C02 EEPROM (address 0x50, 3.3 V) on pins 3 (SDA) and 5 (SCL) | "8 bytes written at 0x10 and read back", "0 repeated STARTs became STOP and START", "256 bytes copied in one control block", "3072 bytes copied in a chain of 3 control blocks", "bus demo ok" | Without the EEPROM only the two "dma:" lines count, and the status is 1. |
| Their interrupts, and SPI's | `kernel_bus_irq_demo` | The same, and an SPI flash on SPI0 (pins 19, 21, 23, 24) | "an EEPROM page written and read back, and the line fired", "spi: flash identity" with the chip's three bytes, "3072 bytes copied in 3 control blocks, and the line fired", "bus irq demo ok" | A log that stops: that line's interrupt did not come. |
| Split transactions | `kernel_usb_kbd_demo` | A USB keyboard in any socket. Type vtr within 20 s of "keyboard ready for keys" | "usb: power domain on"; a device at address 1, high speed (the hub); 0424:ec00 at address 2, high speed; the keyboard, low or full speed; "typed 'vtr'"; more than 0 "packets by split transactions", with 0 late, 0 abandoned and 0 uncleared; "usb demo ok" | Late packets: the interrupt came more than 250 us late. Send the whole line back with the log. |
| A hub's hot-plug | `kernel_usb_hotplug_demo` | Nothing at first. At "hub watched, 1 devices" plug a keyboard in, wait for its "connected", pull it out; all within a minute | "connected" and "disconnected" with the same port, "hot-plug: 1 came, 1 went, 0 read errors, from the status-change endpoint", "usb demo ok" | "polling": the hub's status-change endpoint failed, and the watcher asked at intervals. |
| A USB stick | `kernel_usb_storage_demo` | A stick in any socket. **It is written only if you marked it**: see below | "usb: stick" with its maker, name and size; "64 KiB read in"; on a marked stick also "written and read back", "the check clean" for FAT and exFAT, and "marked again"; "0 recoveries"; "usb demo ok" | More than 0 recoveries: the stick broke off a command. "the stick failed" names the error. Send the whole log. |

The stick's row. Any stick as it is, an empty one too, is only read ("the stick does not
carry the mark"), and "usb demo ok" still counts. The demo writes only to a stick whose
first 64 KiB are the text `vtr: overwrite this disk` and then zeros. To mark one on
Linux:
`printf 'vtr: overwrite this disk' | sudo dd of=/dev/sdX bs=64K conv=sync,fsync`.
**This command and the demo destroy what is on the stick**: the command its partition
table or file system, the demo its middle, its last block and its first 32 MiB. Take a
stick whose contents do not matter, unmount it, and check its name with
`lsblk -o NAME,SIZE,MODEL` first: the whole stick (`sdX`), not a partition (`sdX1`).
At its end the demo marks the stick again, so a second run works, and it stays
overwritable: anything written at its start (a partition table, a file system) ends
that. A run that broke off may leave it without the mark; then mark it again.

Wiring of the two bus rows, with the board off. Both parts take 3.3 V from the
header, never 5 V (pins 2 and 4): the Pi's pins are not 5 V tolerant.
- **EEPROM, a 24C02** (or another part of one address byte, up to a 24C16): supply to
  pin 1, ground to pin 9, SDA to pin 3, SCL to pin 5, and its A0 to A2 and WP to
  ground. The board has the pull-ups. **The demos overwrite it**: `kernel_bus_demo`
  bytes 0x10 to 0x17, `kernel_bus_irq_demo` bytes 0x20 to 0x27. Take a part whose
  contents do not matter, and take off any HAT with an EEPROM of its own on these
  pins. The one that identifies a HAT is on other pins (27 and 28) and is not
  touched.
- **SPI flash, a 3.3 V part** (a W25Q80 or its like; not a 1.8 V one, whose name often
  has a W at the end, as W25Q80EW): supply to pin 17, ground to pin 25, DI to pin 19,
  DO to pin 21, CLK to pin 23, CS to pin 24, and WP and HOLD to its supply. It is
  only read: one command, for its identity (9Fh).

What no image can show yet:
