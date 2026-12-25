# 0231: Split transactions on the DWC2

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13f
- Governs: `hal/dwc2/`, `libraries/platform/usb/`, `platforms/rpi-3b/`,
  `platforms/aarch64-kernel/`

## Context
Every port of a Raspberry Pi 3B is behind the high-speed hub of its LAN9514. A full- or
low-speed device there (most keyboards, many network adapters) is reached only by split
transactions: a start split hands the hub's transaction translator (TT) one packet, and
complete splits ask it for the outcome (USB 2.0 8.4.2, 11.14 to 11.18). xHCI does this in
the controller. The DWC2 does one split transaction for each time a channel is enabled, so
the driver has to do the rest: which TT, when, and what follows each answer. Decision 0070
item 7 left it out.

What the DWC2 does with a split is not in a public databook. The registers and the channel's
halts are taken from the behaviour of Linux's `drivers/usb/dwc2` (S1); no code is copied.

## Alternatives
How the driver learns the TT of a device:

- A field on `usb::pipe` and `usb::device`, filled by `hub_device`. It is explicit, but it
  is in every pipe of every controller, and each class driver has to pass it on.
- From the requests that succeed, as `hal/xhci` does (decision 0091). Nothing outside
  `hal/dwc2` changes, at the price of a table of 256 bytes in a host that has splits.

How an image without such devices stays free of it:

- A flag at `init`: the code is in every image.
- An option of the host's bus type, as `sdhci::adma2` and `sdhci::sdio_slot` are.

What a canceled transfer does with a packet the TT has:

- End at once. The TT may have one bulk and control buffer for all its ports (11.14.1), and
  it stays taken until the packet's answer was fetched, so another device's requests can be
  refused for good.
- Send Clear_TT_Buffer (11.24.2.3). It is a control transfer to the hub, from a driver that
  only runs transfers others made, and it needs a channel.
- Fetch the answer first, within a bound, and send Clear_TT_Buffer when the bound passes:
  the request is rare then, and the transfer does not wait for it.

## Decision
- **1. An option of the bus type**: `dwc2::host<dwc2::splits<Bus>, Dma>` has split
  transactions, and `translates_transactions` true, so `usb::hub_device` enumerates every
  device. A `host<Bus, Dma>` has no code or field of them.
- **2. Routes are learned**: SET_FEATURE(PORT_RESET) to a high-speed hub says where address
  0 is; SET_ADDRESS gives the new address that place. A full-speed hub's devices get the
  hub's own. A reset of the root port forgets all. What ends a route: the next SET_ADDRESS
  of that address, or the root port's reset.
- **3. One packet at a time**: a channel does a start split, then complete splits until the
  packet has an answer. The stage's bytes and data PID advance only with a packet that
  moved.
- **4. Interrupt packets stay in a frame**: the start split goes in microframe 0 to 3 and
  the complete splits two to four after it (11.18.4). A packet that has no answer in time is
  a failed try. The hub runs its packets one after another, so a start split goes out only
  if the packet ends before its last complete split, by the worst-case bus times of 5.11.3
  after what that TT was given in this frame. Otherwise it waits for a later microframe or the
  next frame (`deferred`). This is not the budget of 11.18: nothing is reserved from frame to
  frame, and what a bulk or control packet in the TT takes is not counted.
- **5. Every retry ends**: three failures of one packet in a row end the transfer
  (`io_failure`). NAK and NYET on control and bulk have no count, as on any bus: the
  request's deadline ends them. They are asked at once three times and then each
  microframe, or each frame for a bulk NAK.
- **6. Cancellation fetches the answer first**, for at most `split_drain_microframes`.
  After that the transfer completes and `abandoned` counts it, as it does a packet that
  failed three times, whose start split the TT may have taken with its answer lost.
- **6a. The hub is told to drop such a packet**: after the transfer completed, the driver
  makes the Clear_TT_Buffer request itself, on a channel that is free, twice for a control
  endpoint (one a direction). Until then transfers to that endpoint and to the hub's
  endpoint 0 wait, and no others. What ends the wait: the hub's answer (`cleared`), its
  refusal or 50 ms (`uncleared`), a lost or reset root port, `shutdown()`. After a refusal or
  the 50 ms the TT's buffer may stay taken until the hub is reset. As many packets are
  remembered as there are channels; one more is counted as `uncleared`.
- **7. Waiting costs an interrupt a microframe**: a channel that waits unmasks the core's
  start-of-frame interrupt, 8,000 a second, and it is masked again when none waits.

## Consequences
- A keyboard, or a full-speed network adapter, works behind the Pi 3B's hub, as far as the
  register model shows. QEMU cannot show it: its DWC2 ignores HCSPLT and its `usb-hub` is
  full speed.
- A full-speed adapter that is idle costs 1,000 retries a second for each read that waits,
  since the driver, not the core, repeats a NAK.
- An interrupt handler later than two microframes (250 us) loses an interrupt endpoint's
  packet. It is counted (`late`), and the device's next packet has the wrong data PID and is
  dropped too, so a keyboard can lose two reports.
- Six low-speed interrupt packets of 8 bytes, or many more full-speed ones, fit a frame behind
  one hub. With more, the channels with the lower numbers go first, and the others may wait
  for good.
- Isochronous splits are not covered. The hub is taken to have one TT (11.23.1): one with a TT
  for each port works, as slowly.
- Revisit item 4 when a board has more periodic endpoints than fit a frame, item 6a when
  `uncleared` counts on a board.

## Evidence
- S1: Linux v6.12 `drivers/usb/dwc2/hcd.c` and `hcd_intr.c`, read 2026-12-23.
- S2: USB 2.0 5.11.3 (bus times), 8.4.2, 11.14 to 11.18 (11.17.5: clearing a buffer),
  11.24.2.3.
- S3: QEMU 11.1.4 `hw/usb/hcd-dwc2.c` (HCSPLT is stored, never read) and
  `hw/usb/dev-hub.c`.
- `hal/dwc2/tests/dwc2_split_test.cpp` over `vtr/dwc2/testing/sim_tt.hpp`.
