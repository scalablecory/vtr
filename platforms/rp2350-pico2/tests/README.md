# What an earlier program can leave

The start-up begins on a chip that may not be fresh. After power-on it is. After the
watchdog's reset, the pads, the clocks' oscillators and a few registers are as they were.
A debugger that restarts a program asserts SYSRESETREQ, which resets one processor and
nothing else (RP2350 datasheet, 3.7.5, AIRCR), and one that jumps to the ELF's entry
resets nothing.

Each row is written by us or has no effect, but for the four that say **not written**.
They need an earlier program that did such a thing, and a debugger; pulling the plug ends
each. "Reset" is SYSRESETREQ. `vtr_pico2_...` and `clear_processor` are in
`../src/startup.cpp`, `end_earlier_program` and `clocks::start` in `hal/rp2350`, `start()`
in `hal/pico2`. Nothing of this has run on a board.

| State | A reset | Who writes it, or why it does not matter |
| --- | --- | --- |
| VTOR | clears it | `vtr_pico2_first` |
| MSP, MSPLIM, CONTROL, PRIMASK | sets them | `vtr_pico2_reset`, in the order that a jump needs |
| BASEPRI | clears it | `vtr_pico2_reset`; 0 again once the variables have their values |
| SysTick, SCR, MPU, PendSV pending, CFSR, HFSR | clears them | `clear_processor` |
| NVIC's enables and pending lines | clears them | `clear_processor`; then `start()` enables its own |
| NMI_MASK0 and 1, which lines come as an NMI | clears them | `clear_processor`, first of all: PRIMASK masks no NMI. No emulator has these registers |
| NVIC's priorities, SHPR | clears them | do not matter: no handler ever runs, and WFI wakes for any line that is enabled, but for one that BASEPRI masks, which is 0 |
| FAULTMASK, an active exception after a jump out of a handler | clears them | **not written**: a debugger that jumps out of a handler has to reset. WFI may not wake then |
| the FPU's lazy state | clears it | does not matter: the images are soft float |
| the Secure and Non-secure split (SAU) | clears it | does not matter: the program is Secure and never leaves it |
| core 1 | runs on | `end_earlier_program`: off, then back in the boot ROM |
| clock gates WAKE_EN, SLEEP_EN | stay | `end_earlier_program`: all on |
| CLK_SYS_RESUS | stays | `clocks::start`: cleared and off, after clk_sys is on a clock that runs (8.1.5). Until then a rescued clk_sys runs from clk_ref |
| the sources and dividers of clk_ref, clk_sys, clk_peri; XOSC; both PLLs | stay | `clocks::start`, in an order without a glitch, each clock moved only to one that runs (`pico2_ends_test`). Until then the processor runs at what it had |
| clk_usb | stays | `clocks::start`: from PLL_USB, for `usb_text` |
| clk_adc, clk_hstx, the GPOUT clocks | stay | do not matter: no part of a list uses them. A GPOUT needs its pin's function, which is reset |
| ROSC | stays, after the watchdog's reset too | `clocks::start` goes over it on its way, so it enables it and waits for STABLE first; four blinks when it does not come, as when it was sent to its dormant state. Its range and divider stay: the way takes longer then |
| TICKS | stays | a part writes the generator that it uses, stopped first |
| every block in RESETS but six | runs on | `end_earlier_program` holds it, `start()` releases what it uses |
| the six: IO_QSPI, PADS_QSPI, the two PLLs, SYSCFG, JTAG | run on | the flash needs the first two; the PLLs as above. SYSCFG: **not written**; its debug and memory power bits could be wrong only by intent |
| SIO: outputs, directions | stay | outputs off, then the list's levels. Spinlocks, FIFO, interpolators: nothing uses them |
| pads, their ISO | stay | `end_earlier_program` |
| watchdog, PSM's WDSEL | stay | off; `watchdog.start` writes WDSEL |
| SCRATCH4, POWMAN's BOOT0 | stay | 0, or the next reset begins another program (5.2.4) |
| POWMAN: the regulator, brown-out, the AON timer | stay | **not written**: the regulator's voltage is what the earlier program set, enough for its clock. One that lowered it for a slow clock could be too low for 150 MHz |
| QMI, XIP cache | stay | do not matter: this code runs through them already. A slower setting than the boot ROM's stays |
| ACCESSCTRL | stays | **not written**: an earlier program that took blocks from the Secure side is a program of the same owner, and power-on ends it |
| DMA's channels, PIO: a sound that plays | run on | in the row of RESETS; `pico2_sound_test` hears the amplifier fall silent |
| `.data`, `.bss` | stay | copied and cleared after all of the above |
| `.noinit`: a panic's words, in a program with `usb_text` | assumed to stay | kept on purpose: `last_words` believes them only with their mark and sum. The datasheet says nothing of this memory at the watchdog's reset, nor of what the boot ROM writes on its way. If they are lost, nothing is said (`pico2_start_kept_qemu`, `pico2_usb_text_test`) |

What the start-up itself uses on its way is a row above too: the clock that it finds, the
ROSC, the stack, the timer's tick (stopped and set by `start()`). RESETS and PSM no
program can switch off, and the flash and the SRAM serve this very code.
