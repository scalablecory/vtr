# 0246: A device that starts in one call, and says why when it does not

- Status: auto-accepted (by the PC's lead on 2026-12-24, with amendments that are in the
  text; the owner has not seen it)
- Date: 2026-12-24
- Phase: 12m (batch 15)
- Governs: `hal/e1000/`, `hal/nvme/`, `hal/xhci/`, `hal/dwc2/`, `hal/sdhci/`,
  `hal/lan95xx/`, `libraries/platform/usb/`, `libraries/platform/pci/`,
  `libraries/io/executor/`, `libraries/io/async-io/`, `platforms/x86_64-uefi/`,
  `platforms/aarch64-uefi/`, `platforms/aarch64-kernel/`, `hal/raspberry-pi/`,
  `hal/cadence/`, `hal/virtio/`

## Context

The drivers were made for the project's own images. A person with a PC or a Raspberry Pi
and one of these devices writes this today, by the guides of 12l:

- **The parts of a device, by hand**: registers, DMA domain, rings, pool and driver, in
  the one order in which they may be destroyed. `pc_card`, `pc_drive` and `vm_card` are
  three copies of it.
- **A guard for a disk.** No request to an NVMe drive has a limit. The start has one, in
  register reads: about 4 s by an estimate, where a drive may ask for up to 127 s
  (CAP.TO). So a slow drive is refused, and a mute one holds the only core meanwhile.
- **The board, from its manual**: five addresses, a pin group, a power domain, a clock,
  the DMA offset. A program that leaves out `bcm2835_emmc` runs in QEMU and may lose a
  write on the board, and nothing says so.
- **USB as the specification has it**: a hub that is enumerated and started, addresses to
  give out, a sink of 60 lines for one keyboard. A stick behind a hub is another program
  than a stick in the port.
- **`no_sleep`.** The examples for a machine, but for `e1000`'s, keep the processor at
  full speed.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. What binds is the owner's: allocation succeeds until the
machine runs out, a limit belongs on the work that is let in, and what is not used costs
nothing (`INTENT.md`).

The target programs were written out in full, before the library. Revision e47c8b9b9 has all
of them, in the components' `examples/`. A program that does not compile is not kept in the
tree, so each comes back with the step that builds it:

| | |
|---|---|
| `nvme_target.cpp` | what is on each drive of a PC, one of them mute |
| `e1000_target.cpp` | a cable that comes and goes |
| `usb_target.hpp` | any keyboard, any stick, any socket |
| `xhci_target.cpp` | the same on a PC, with the bench |
| `dwc2_target.cpp` | the same on a Raspberry Pi 3B |
| `sdhci_target.cpp` | a log on the card in a Pi's slot |
| `lan95xx_target.cpp` | a Pi's network and keyboards at once |

## What others do

Read on 2026-12-24; nothing is copied. Where a page did not have the matter, it is not
claimed.

| | what it does | taken | not taken |
|---|---|---|---|
| Linux's driver core (Documentation/driver-api/driver-model/driver.rst) | `probe()` binds a driver to a device or gives an error, and then has to let go of everything; `remove()` asks whether the device is still there | a start that fails leaves nothing behind; the end of a device is one path, whether it was asked for or not | the registry that matches drivers to devices at run time, and trying a start again later because another device was not ready: the program names its devices in order |
| Linux's NVMe driver (drivers/nvme/host/core.c, pci.c) | waits for the drive as long as CAP.TO says, 1 to 2 ms between two looks; 30 s for a request; at the limit it first looks for an answer whose interrupt was missed, then aborts the command, then resets the controller | the drive's own limit, the sleep between looks, 30 s, the look before the verdict | the abort: it is a second thing that may go unanswered. And starting again by itself, see item 6 |
| Embassy (its book, `with_timeout`) | `init` gives a struct of the chip's parts, each to be had once; a driver's constructor takes the proof that its interrupt is bound; at a limit the future is dropped | the board as one object that hands out its parts; the interrupt as an argument of the start | the proof at compile time: our interrupts are bound by the platform at run time. Dropping an operation: the device may still write to its buffer, so we cancel and wait |
| TinyUSB (src/host/usbh.c) | hubs are a driver of its own inside; it chooses the addresses; its class drivers are asked in turn whether they take an interface, the program's first; one enumeration at a time | all four | tables whose sizes are fixed at compile time (`CFG_TUH_DEVICE_MAX`), and callbacks found by a global name |
| Zephyr (its driver documentation) | devices from the device tree start before `main`, by level and priority; one can be left for the program to start | the word for it: a device starts when the program says so | the order by numbers, and a start whose failure the program finds later |

## Alternatives

- **A Pi's parts in `hal/bcm2835`**, the wish in 12m. That is the chip's library, and a
  program that blinks a lamp would then depend on USB, SD, a network chip and their tests.
  The examples of `dwc2`, `sdhci` and `lan95xx` use `bcm2835`, so it would depend on
  libraries that depend on it. A Pi is a board: its parts get a component of their own
  (item 15).
- **One class template for every device of a PC** (`pci::started<driver>`). The three
  differ in what they need: a pool, a clock, a chip. Its parameters would be longer than
  the three.
- **The memory in the object** (the wish for `nvme` and `e1000`). 45 KB is too much for a
  stack, and it is there whether a drive was found or not. `xhci` takes pages when it
  starts.
- **A timer for each request**: 32 timers to arm and disarm on the hot path, for a limit
  that never comes. Item 5 compares one time instead.
- **A task that watches the disk** (the guides' `guard`). It has to be started beside
  everything that uses the disk, and who forgets it has no limit.
- **A limit from outside, `io::within`.** It cancels, and a cancelled request to a drive
  ends when the drive answers. For a mute drive that is never.
- **`usb::start_hub(host, time)`, `hub.meet(socket)`, `controller.meet(port)`**, three
  wishes of mine. Each makes one step shorter and leaves the steps with the program: which
  hub, which socket, when again. A person has a keyboard, not a hub (items 9 to 14).

## Decision

### Shared rules

- **1. `start(...)` starts a device, whole or not at all.** It throws when it cannot, and
  then holds no memory and the device does no DMA. The same object may start again, on the
  same device or another. Destroying it stops the device. The present `init` stays, for a
  program that brings its own memory, registers or polls.
- **2. The error answers a person's first question**, the same way for each device.
  `e.what()` has the sentence, from a `describe` beside each driver's `init_error`.

  | what is wrong | `e.code()` | for example |
  |---|---|---|
  | nobody there | `not_connected` | "this machine has no card of this kind"; registers that read all ones |
  | there, and does not answer | `timed_out` | "the drive is there and does not get ready in the time that it asked for" |
  | answers, and cannot be used | `unsupported` | "the drive's blocks carry extra bytes, which this driver cannot use: format it without" |
  | answers that it is broken | `io_failure` | "the drive reports a failure of its own" |
  | no memory for its rings | `no_space`, as `out_of_space` | |

- **3. The interrupt is an argument of the start** on a PC: `{.interrupt = line}`, the
  message that the platform gives. The driver chooses the vector and programs MSI-X, or
  MSI where there is no MSI-X. A device that can send neither is `unsupported`: a program
  that asked to sleep would sleep for good. Without the argument the program polls, as
  today. The loop needs nothing more, since it polls each device after any interrupt.
- **4. `exec::on_line usb_line(interrupts, line, device)`**, in a header of its own, for a
  line that the device holds until it is served, as all of a Pi's are. It is what
  `exec::run` gets in the device's place: it polls the device, and after an interrupt it
  opens the line again (decision 0237). The web app on a Pi and each demo for a board have
  a coroutine for that today, beside the device in `run`'s list. The list cannot lose the
  device, because a request that the program makes is only queued until the next poll. The
  coroutine can go, so a program names its device once. `cadence`'s controller holds its
  line until `acknowledge()`, which `on_line` calls after an interrupt. A `poll()` that
  did it would read a register in every round of the loop, also for who polls or has the
  acknowledgement in the interrupt's own task, as the web app has.

### A PC

- **5. `nvme::drive drive(pc, time)`** and `co_await drive.start(place, {...})`. `pc` is a
  `pci::host`: the way to the configuration space, the bridge, the mapping of registers
  and the DMA domain, which a platform hands out as one. `pc.all(nvme::is_drive)` goes
  through the places, and `pc.first(...)` gives one or none; a start with none is "nobody
  there".
  - The start waits as long as the drive's CAP.TO says and sleeps 1 ms between two looks,
    so the rest of the program goes on. The admin commands have the request's limit.
    `init` and `start` go through one table of steps, so there is one bring-up to test.
  - **Each request has a limit, `.time_limit`, 30 s unless said otherwise.** It counts
    from the submission. The driver keeps one time for each of its 32 places, and tells
    the loop when to look next (`next_deadline`), so nothing is armed. At the limit it
    first takes what has arrived. If the request is still out, the drive is switched off
    and its DMA ended at the PCI function, without the seconds that `shutdown()` may wait
    for it. Every request in flight ends with `timed_out`, the later ones with `closed`.
    **So one slow request costs all of them**, also those that the drive would have
    answered. The comment of `.time_limit` begins with that: a limit is for a drive that
    is lost, and not for a request that is late.
  - While requests are out it also reads the status once a second, so a drive that was
    pulled out or reports a fatal error ends them after a second and not after 30.
- **6. The drive does not start again by itself.** Only what is above knows what it had
  written. `find_medium()`, the name that `usb::msc::disk` has, starts it again if it was
  switched off, and does nothing else. So `fat::drive` of decision 0245 recovers without a
  line of its own. Writes that no flush had confirmed when it was switched off may be
  lost, and the next `flush()` fails once to say so, as `usb::msc::disk` does and decision
  0241 expects. What ends that promise: that flush, or the end of the object.
  - **A mute drive is started again once.** Each start may wait CAP.TO, up to 127 s, and
    the specification gives a drive that long, so the second start is not shorter. When it
    ends with `timed_out` too, every later `find_medium()` says so at once, until the
    program calls `start(place)` itself. A place whose registers read all ones answers at
    once in any case, and is asked each time: a drive that was plugged in again is found.
  - So `fat::drive.append` on a drive that goes mute takes the limit, 30 s, and then at
    most CAP.TO for the start, once. Each later `append` fails at once with the same
    words. The rest of the program runs on meanwhile.
- **7. `e1000::card<Chip, Pc> card(pc, time, buffers)`** and
  `card.start(place, {.interrupt = line})`. It is no coroutine: the chip is reset within
  microseconds, by a clock instead of a count of reads, and a chip that is broken holds
  the core for 1.1 s. There is no limit on a receive: nobody says when a frame should
  come. **`xhci::controller usb(pc, time)`** and `usb.start(place, {.interrupt = line})`
  follow the same rules. Its waits have their bounds by a clock today, 1 s each at most,
  and stay.
  - Both look at the device once a second while something waits. So one that was pulled
    out, or was reset by somebody else, ends what waits within a second, and an interrupt
    that never comes makes an answer a second late and loses none.
  - `e1000` needs MSI-X for its interrupt: both chips are set up to route a frame to a
    vector. Without it the start says so, and the program polls.
  - **A device gets the bus after its reset, and not before.** Nobody knows what it did
    before, and a device that still runs writes into memory that is somebody else's now.
    `nvme::drive` does the same.
  - A device that was pulled out has lost its addresses. The start on the same place
    gives back the ones that it had, those of the MSI-X table too.
- **8. `co_await io::link_change(card, time, stop)`** gives the new state of the cable,
  for every card with `link_changed()`: `e1000`, `virtio`, `lan95xx` and `usb`'s ECM
  adapter. It looks four times a second and names no interrupt, because two of the four
  have none for it. A card that is gone ends it with a throw, also when it told of its
  cable first. `cadence` has its cable from `phy` and is not one of them yet.

### USB as a person thinks of it

- **9. `usb::sockets usb(host, time, buffers, takers...)`** and one task, `usb.run(stop)`.
  It tells of every device in every socket of `host`, directly or behind hubs of USB 2, on
  any controller that `root_watcher` takes: `xhci` and `dwc2` alike.
  - **A place is a way, and not an address.** `usb::socket` has the sockets from the
    controller on, at most six, since USB allows five hubs in a row. `usb::text(at)` makes
    "socket 1 of the hub in socket 3" of it, and `usb::name_of(device, configuration)`
    says "a keyboard". Two sockets can be compared, and one is the same after the hub was
    pulled out and back. `usb::place`, a hub's address and a port, stays for
    `root_watcher`.
  - The numbers are the controller's. No PC prints them on its case, and a socket of USB 3
    has two, one for each speed. On a Pi 3B every socket is one "of the hub in socket 1",
    the hub on the board; which number is which hole is for phase 15 to look at.
- **10. Each new device is offered to the takers in order**, and the first whose
  `connected(socket, device, configuration)` returns true has it. One that returns nothing
  is only told. `disconnected(socket)` ends when the taker uses the device no more, and
  until then its address is given to nobody. `failed(socket, why)` is optional. A
  program's own class with these functions stands beside the library's.
  - **`wish()` is optional too**: `usb::sockets` asks for it ten times a second, and the
    taker says what it wants done, once. `usb::wish::offers`: offer me again what nobody
    has. `usb::wish::reset`: reset the socket whose device I have, which then goes and
    comes like one that was pulled out. A taker that may wish for the second says so
    (`may_wish_reset`), and a program with none has none of its code. A taker without
    `wish()`, or one that never wishes for the new thing, does not change by it. This is
    why a taker asks and is not given `usb::sockets` to call: it is made before that
    object.
  - **A device that nobody took keeps its address**, and is offered again when a taker has
    let go of a device, and at each such wish. Those that are only told are not told
    twice.
  - **A whole device goes to one taker.** That was chosen: each class driver of ours sets
    the configuration, which starts all parts of the device anew, so a second driver on it
    would stop the first. A keyboard with storage in it goes to whoever comes first in the
    program's list: with `keys` before `stick` it types, and its storage is out of reach.
    An offer for each interface can be added later, as another optional function that gets
    what is left of a device, and `connected` stays as it is. It needs class drivers that
    leave the configuration alone.
- **11. A hub that no taker wants is started by the library.** It has a task whose frame
  holds the hub, its watcher and its device, from the frame allocator, for as long as it
  is plugged in; there is no number of hubs to configure. A hub behind a hub is the same
  again. So `hub_watcher` gets the root watcher's kind of sink through an adapter that
  enumerates, which closes the open item under `usb::root_watcher`. The address is the
  highest free one of the shared bus.
  - **A hub that does not start is told as `failed(socket, why)`**, and so is one that is
    lost to an error while it is plugged in. What was behind it is told as gone first, and
    its task ends: it is met again after it was pulled out.
  - **Without memory for a hub or a device, `failed` says `no_buffer_space`, once**, and it
    is tried again until there is some. For this `hub_watcher` changed: a port that gets no
    memory no longer holds up the hub's other ports.
  - **`run()` ends for good after a stop.** The devices stay as they are, but who had them
    is forgotten with the hubs' tasks, so a second `run()` panics and says to make a new
    object. After the controller has stopped, everything was told as gone and `run()` may
    begin again.
  - **What a taker throws** is kept while the hubs' tasks end, and leaves through `run()`:
    a named boundary (0096 item 17). It holds one of an image's four exception slots for
    that time, which has a bound: the requests are canceled first.
  - **A hub of USB 3 is two hubs**, and ours is a driver for the one of USB 2. The other
    half is told as `failed` with `unsupported`, at the number that its socket has for
    USB 3. By the specification the devices behind it then connect at the speed of USB 2,
    and work. No such hub has been tried, and QEMU has none.
- **12. A device that is mute behind a hub** has the root's two tries: 1 s for all of the
  first, then USB's 5 s for each request. The second does not give way to other sockets of
  that hub, which wait for it; those of other hubs go on once it has let go of address 0.
  The numbers are to be measured before this is final (Evidence).
- **13. `usb::keyboards keys(host, time, buffers)`** takes every keyboard, and
  `co_await keys.pressed(stop)` gives the next key of any of them, with its socket. It
  tells of presses only: `hid::keyboard` has the releases, for one keyboard. Keys wait in
  one queue of 512, 4.5 KB in the object. A program that writes each line to a stick
  may be away for 35 s: 30 s for one request that the stick does not answer, and 5 s for
  the repair that fails then. A fast typist makes 15 keys a second, 525 in that time, and
  a barcode is read into it 16 times. A full queue drops the newest and counts it. Each
  keyboard's report is read into a buffer of the pool, not into the object as
  `hid::keyboard` does today: a controller that does not let go of it keeps a buffer and
  not somebody's freed memory. A keyboard that cannot be started, or for which there is no
  memory, is tried again once a second. `keys.close()` ends the reading before the object
  goes.
- **14. `usb::stick stick(host, time)`** is a block device that is whichever stick is
  plugged in: the first that comes, and when that one is gone, the next. A second object
  takes a second stick. `connected` only notes the device, and `find_medium()` starts it,
  so nothing is asked of a stick that nobody reads. With none plugged in `find_medium()`
  gives `not_connected` at once. Another stick is a new medium: requests fail until
  `find_medium()`. A request that runs when the stick goes ends with `not_connected`.
  - **The program can say which stick it means**: `usb::stick stick(host, time, wanted)`,
    where `wanted(disk, socket)` is a coroutine of the program's that may read the stick
    and returns whether it is the one. `find_medium()` asks it once for each stick that
    came. One that is not wanted is given up until it is pulled out, and the next that
    waits is asked; `not_connected` when there is no other. `give_up()` does the same at
    any time. A stick that one object has given up is not offered to a second one.
  - **What `wanted` throws comes out of `find_medium()` at once**, and that stick is given
    up too. The accepted text kept it until every other stick was asked. That would hold
    an exception across suspensions, and a program whose own stick could not be read would
    get another stick and no word about the first. The next call asks the next stick. An
    `io_failure` of a stick that was pulled out meanwhile is not thrown: `not_connected`.
  - **A request that fails says at once why, if the stick still answers a question**
    (GET_STATUS). Otherwise it waits up to `gone_limit` (0.75 s) to learn whether the
    stick was pulled out, and says `not_connected` then. A hub reports a pull a moment
    after the request has failed, and the program would read `io_failure` for a stick in
    its hand.
  - **What a program can know of the stick that it was started from.** Today only what is
    on it: the start-up file `/EFI/BOOT/BOOTX64.EFI`. The diary leaves each stick with
    that file alone, and so an installer that the person meant as well. The firmware of a
    PC does know: it keeps the way to the device and the signature of the partition for
    the program that it started (UEFI's Loaded Image and Device Path protocols). Our
    start-up does not pass that on. When it does, `wanted` compares, and nothing else
    changes. A Pi of ours starts from its card, so there the question does not come up.
  - Without `wanted` it takes the first stick, and the guide says what that means on a PC
    that was started from one.

### A Raspberry Pi

- **15. A new component `raspberry-pi`** in `hal/`, namespace `vtr::raspberry_pi`.
  `pi::board` has what belongs to the whole board: the registers' and the DMA's offsets
  (`pi::pi3`), the one connection to the firmware, and the memory as the devices see it.
  It is made with the processor's memory type, so it names no assembly. The start-up maps
  the registers and binds the interrupts, whose numbers have names (`pi::usb_interrupt`).
  The first start asks the firmware which board this is, and refuses another one by its
  name. `pi::pi3` stands for every board with that chip: the 3 A+, B and B+, the Zero 2 W,
  the Compute Module 3 and the later 2B.
  - Only the memory's type is named by a program. The clock is held by reference, and a
    simulated Pi puts another chip in the place of the mapped registers.
  - Both parts have the loop look at them every 100 ms while something runs. So a dead
    interrupt line makes answers late and loses none. A slow device behind a fast hub is
    the exception: its two-step packets need an answer within a millisecond.
- **16. `pi::card_slot slot(board)`** is `sdhci`'s host with the wait that this chip needs
  in its type, so nobody can leave it out. Its start sets the pins and asks the firmware
  for the clock. `sd::card` takes it like any other. While a card is busy with the last
  request it is looked at each millisecond, because the end of that interrupts nobody.
- **17. `pi::usb_port usb(board)`** is `dwc2`'s host with split transactions, for the
  keyboards that need them. Its start switches the port on. When the firmware refuses, the
  controller decides: one that answers is started, and otherwise the error has the
  firmware's reason.
- **18. `pi::network_socket network(usb, board, time, buffers)`** is a taker of item 9 and
  a packet device: `lan95xx`'s driver with the address that the firmware has for this Pi.
  It starts the chip whenever it appears, and tries again each second when that fails.
  After three failures in a row it wishes for a reset of its socket (item 10). So the
  network and the keyboards share the hub. Today's `hub_path` has the hub to itself, and
  stays for `web_app_rpi_3b_lan`, whose image does not change.
  - **What is behind the socket is a type**, a fifth argument: `own_chip`, the default, or
    `ecm_adapter`, a USB adapter with CDC-ECM in any of its configurations. QEMU's Pi has
    no LAN9514, only such an adapter, so without it nothing of this object could run
    there. A program links the driver of the one it names.
  - **`ready()` is always true**, because `io::link_change` takes false for the end of the
    card. `running()` says whether the chip runs, and `started()` waits for that: an
    adapter has no address before.
  - **An adapter that turns out to be none, or that has another address than the first
    one, is left alone** until it is pulled out, and the next one is offered
    (`wish::offers`). The network stack has the first one's address.
  - **A stop leaves the chip as it is.** A detach there would cut the frames that are on
    their way, such as the message that gives an address back. The port's `shutdown()`
    ends what is left.

### What each call costs

| | allocates | a coroutine | throws or returns |
|---|---|---|---|
| `drive.start`, `find_medium` | 45 KB of pages, once; given back by `shutdown()` | one each | item 2 |
| `drive.read_blocks` and the others | nothing | no | as today, and `timed_out` |
| `card.start` | 8 KB of pages, and 255 buffers of the pool | no | item 2; `no_buffer_space` |
| `controller.start` | as `xhci`'s `init`: some pages, by what the controller asks | no | item 2 |
| `io::link_change` | nothing | one, until the change | `canceled` returned; the card's failure thrown |
| `exec::on_line` | nothing | no | nothing |
| `usb.run` | one buffer while it runs; for each hub its frame and one buffer | one, and one for each hub | `out_of_space` if it cannot begin; a taker's own throw comes out |
| `keys.pressed` | for each keyboard its task's frame and one buffer | one, while it waits | `canceled` returned |
| `stick.find_medium` | nothing | one, over the disk's and the program's `wanted` | `io::result`, as `usb::msc::disk`; what `wanted` threw |
| `board`, `card_slot.start`, `usb_port.start` | nothing | no | item 2; the firmware's |
| `network.start` | nothing | no | item 2; the firmware's |
| `network.run` | while the chip runs one buffer; during a start one more | one, over the driver's and its own | `out_of_space` if it cannot begin |

The limit to hold is 3 KB for a hub that waits, with the steps that are rare in `noinline`
coroutines. Measured on x86-64, by the sizes of the five frames that it holds: 1,680 bytes
with Clang and 2,096 with GCC. `usb_sockets_frames` and `usb_sockets_test` hold it there.

### Side by side

| | `nvme::drive` | `e1000::card` | `xhci::controller` | `usb::sockets` with its takers | `pi::card_slot` | `pi::network_socket` |
|---|---|---|---|---|---|---|
| nobody there | `start`: `not_connected` | the same | the same | nothing is told; `stick`: `not_connected` | the slot starts; the card says `not_connected`, "no card answers: is one in, and is it an SD card?", since an MMC card is as silent as none | `try_transmit` throws `not_connected`; the task goes on looking |
| pulled out in the middle | requests end with `io_failure` within 1 s | `receive` ends with `io_failure` within 1 s | transfers end with `closed` within 1 s, and the buffers are given back | requests end, then `disconnected`; the next stick is a new medium | the request fails, by the card's own limits | `receive` throws; it starts again when it is back |
| a reset | `start` or `find_medium()`; a lost write is told by the next flush | `start`; what was in the rings is gone | `start`; every device is told as gone and met anew | a port that is reset is a device that goes and comes | `slot.start()`, then the card's `init` | as pulled out |
| a limit that expires | switched off; `timed_out` | none on a receive | `closed` for all after 5 s without an answer to a command, as today | `timed_out` for that request; a mute device `failed` | the card's, as today | the start is tried again |
| a stop | `shutdown()`: requests end with `closed`, the cache is written back | `shutdown()`: `closed`, the buffers are back | `shutdown()`: `closed` | `stop`: the hubs' tasks end; devices stay as they are and nobody is told | `shutdown()`: `closed` | `stop`: `run` ends, and the chip goes on until the port's `shutdown()` |

### Interrupts and models in the examples

- **19. The seven models move to `testing/`** of their components (`cadence`, `dwc2`,
  `e1000`, `lan95xx`, `nvme`, `sdhci`, `xhci`), each as a pure move first. `nvme`, `e1000`
  and `xhci` get a simulated PC, which stands where `pci::host` does, so that a program's
  own task and its `start` run on the bench as they are.
- **20. No example has a `no_sleep` any more.** Those on a bench use `exec::run` (decision
  0243), and those for a machine an interrupt.

## The cut

Each step is whole by itself, and the batch can end after any of them.

1. The models' moves; `describe` for the seven `init_error`s; `valid()` for the three
   configurations that the release check holds (`e1000`, `nvme`, `cadence`).
2. `usb::sockets` with hubs, and `usb::stick`. This comes before the PC because the
   storage worker waits for it.
3. `pci::host`, `nvme::drive` with its limit, `exec::on_line`.
4. `e1000::card`, `io::link_change`, `xhci::controller`.
5. `usb::keyboards`.
6. `raspberry-pi` with the board, the card slot and the USB port.
7. `pi::network_socket`, in a batch of its own after this one, with the reset that a taker
   wishes for.

`sd::card` answers an empty slot with `unsupported` today. The change to `not_connected`
is the storage worker's (decision 0245), and the row above holds from then on.

### Not now

| | what it would take | who decides |
|---|---|---|
| `virtio`'s disk as an object like `nvme::drive` | its time limit is there, as `virtio::timed_disk`, by item 5's rules and with the start as it was. The start over `pci::host` is what is left | the lead |
| `block::load`, `write_blocks` from a span | they are for every block device, so they belong to `block` | the storage worker, or the lead |
| an ECM adapter as a taker for a board that is no Pi | `pi::network_socket` without its board: it asks that for the address only, and only for `own_chip` | the lead |
| `cadence`: the wait for the cable with the transmit clock, the GEM without coherent memory, a line from a serial port | three things, of which only the first is like the others here | the lead |
| a Pi 4 or 5 in `raspberry-pi` | their USB is behind PCI Express, their memory is not coherent for it | phase 15's |
| a card reader that says when a card comes | decision 0245 looks at each call, and does without | the lead |
| the speed of USB 3 behind a hub | the hub class of USB 3: another descriptor, other port states, and a model, since QEMU has no such hub | the lead |
| the stick that a PC was started from, by the firmware's word | the start-up passes on where it was loaded from, and the numbers of the firmware are matched to the controller's | the lead, with the platform |
| the other wishes of batch 15 | they stay open in 12m: `designware`, isochronous transfers, the frames that `e1000` drops uncounted, the sub-items of `lan95xx` | the lead |

### Wishes that were wrong

- A Pi's parts in `bcm2835`; the memory in the object; `start_hub`, `hub.meet` and
  `controller.meet`: see "Alternatives".
- `card.link_change(stop)` as a member: it would be written four times (item 8).
- `{.vector = 0}`: which vector is the driver's business. The program has a message to
  give.
- "A clock in `init`" for `nvme`. With one, `init` would hold the core for up to 127 s,
  twice.
- "The interrupt in `init`, as `virtio` has it", for `dwc2` and `sdhci`. A Pi's lines are
  held until they are served, so an argument is not enough; it takes item 4.

## Consequences

The report on a PC's drives loses its guard, its struct and its idle source. A keyboard in
any socket goes from about 70 lines to three. A program that has to choose keeps every
call that it has today.

An image that uses none of this must not change by a byte. That is measured after each
step on `hello_web`, `web_app_rpi_3b_lan` and `kernel_sd_pci_demo`; a step that cannot
reach zero comes back to this record. The time that `nvme` keeps for each request is in
the type that has a limit, and `nvme::device` stays as it is.

A `usb::sockets` has the controller to itself. A program that runs `hub_path` or
enumerates beside it breaks both. A mark on the controller's side would be a field in
`dwc2::host` and `xhci::host`, which images without `usb::sockets` have, so there is none.
Instead `usb.run()` looks when it begins: a controller that has just started has no USB 2
port enabled, so one that is enabled and not its own was enumerated by somebody else, and
that panics with a sentence. It finds whoever came first. Somebody who comes later is not
found, and the header says so.

An xHCI card that is pulled out of a running PC gives its buffers back. Its own registers
read all ones, which proves nothing about its DMA, so `xhci::controller` ends that at the
PCI function, and tells the driver so (`host::dma_ended()`). A program that starts
`xhci::host` with its own registers has no such function, and there it stays `wedged()`
and keeps them.

We revisit item 6 when a program without a file system needs a drive that comes back by
itself, item 8's quarter of a second when somebody needs less, and item 12 when a person
with a mute device on a full hub is annoyed.

## Evidence

All seven steps are built. No real PC, controller or Pi has run any of this. The
interrupts of items 3 and 4 have been seen on QEMU only, and `lan95xx` not even there: on
QEMU's Pi `pi::network_socket` drives a CDC-ECM adapter, which shows nothing about the
chip of a real one. One contract for `usb::sockets` and `usb::stick` holds over the models
of `usb`, `xhci` and `dwc2`, with GCC, Clang and AddressSanitizer (`usb_sockets_test`,
`xhci_sockets_test`, `dwc2_sockets_test`; the cases are in
`libraries/platform/usb/tests/README.md`). Over `dwc2` a hub is broken at every third of
its requests only.

The three objects for a PC run on one simulated PC (`vtr/pci/testing/sim_pc.hpp`), and the
Pi's on a simulated Pi. Each has the side by side above as cases: nobody there, a start
that fails at each step and the next one, a line that never fires, one that two devices
share, a pull and a shutdown in the middle. The models record a device that gets the bus
before its reset, or keeps it when its memory is given back. That found one mistake in
`e1000::card`: a card that somebody else had reset lost the bus after its memory was
given back. What was shown:

- `nvme` (`nvme_drive_test`): a drive that needs 20 s to get ready while another task
  runs; one that goes mute at each step of the start and at each request; an answer whose
  interrupt was lost; a pull at each step; a flush after each kind of end;
- `e1000` and `xhci` (`e1000_card_test`, `xhci_controller_test`): a frame or a transfer
  whose interrupt never comes is a second late, and a card that is gone is noticed within
  a second;
- `usb::keyboards` (`usb_keyboards_test`): the task that a keyboard holds while it is
  plugged in is 1,536 bytes at most with Clang and 832 with GCC;
- `raspberry-pi`: QEMU's Pi 3B runs its example with both interrupts bound
  (`kernel_guides_desk_qemu`);
- `pi::network_socket` (`raspberry_pi_network_socket_test`): on the simulated Pi, with the
  chip's model and a keyboard on one hub and one interrupt, the rows of the side by side,
  and a start that breaks at each of its requests. On QEMU's Pi
  (`kernel_guides_library_qemu`) a DHCP address and two web requests, typed on a keyboard
  on the same hub;
- `usb::sockets`, by one contract over the models of `usb`, `xhci` and `dwc2`: two hubs,
  one behind the other; a hub pulled out with a stick at work behind it; a mute device on
  a hub and the time until its neighbour is told; a hub that does not start, at each of
  its requests, and one of USB 3; a refused frame at each step; a stop at each step; 127
  addresses in use; a port that somebody else had enabled;
- `usb::stick`: a stick with a start-up file there at the start, and then a second one;
  two sticks, the first pulled out; a `wanted` that throws, and a stick pulled out while
  it reads; a stick given up, and plugged in again; one that is exchanged for another
  during a write;
- an idle program is woken by nothing but its devices: with nothing running each object's
  `next_deadline()` is never.

What steps 3 to 6 cost, against main at 4b8a162f2 (`tools/footprint/footprint.py diff`):

| image | code | read-only data | data and zeroed |
|---|---|---|---|
| `hello_web`, `web_app_rpi_3b_lan`, `kernel_sd_pci_demo` | +0 | +0 | +0 |
| `kernel_usb_kbd_demo` (no new object; a keyboard's `run`) | +0 | +80 | +24 |
| `kernel_guides_usb_demo`, now on `pi::usb_port` and an interrupt | +6144 | +3128 | +400 |
| `kernel_guides_sd_demo`, now on `pi::card_slot` and an interrupt | +8312 | +3560 | +440 |

In `hello_web` no symbol differs. In the two AArch64 images of the first row the symbols are
36 bytes smaller, within the sections' padding: `platform::bind_irq` is a template now, and
its work is in one function that is not.

`fat::drive` of decision 0245 keeps a file on a stick behind a hub and on a card, on QEMU's
Pi (`kernel_guides_note_qemu`, `kernel_guides_card_log_qemu`).

Not shown: the processor's wake-ups on QEMU, which nothing counts there; a real chip that
the reset of its socket helps, since the model comes right when the test says so.
