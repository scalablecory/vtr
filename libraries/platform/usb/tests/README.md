# usb tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/platform/usb/tests/mutations.json`);
some are killed by `dwc2_test` (`hal/dwc2`), which runs these drivers over the DWC2
register model.

## usb_test

`tests/usb_test.cpp`, `tests/recovery_test.cpp` and `tests/usb_hub_watch_test.cpp`, on
linux-gcc, linux-clang and linux-asan: descriptors and their parsers, the simulated host's
transfers, a controller's queue that passes over a transfer that has to wait and keeps a
failed one's pipe until its completion ran, a failed OUT taken in part or not, root port
and hub enumeration, the Clear_TT_Buffer request, CDC-ECM (the shared packet contract,
zero-length packets, over-long and endless frames, halted endpoints, send deadlines, link
notifications), recovery, and a coroutine destroyed before, during and after its transfer
or ECM receive, which panics during it alone. An ECM device, a hub, a stick, a disk and a
keyboard are each destroyed during a request, which panics.

The recovery cases run a composition's view (the supervisor, the notification reader, a
receive loop that stops on `closed`, a link watcher every 250 ms) in virtual time with a
bound on the loop's turns, so a spin fails them: detach, a function unplugged
mid-transfer, repeated flaps, a function that comes back with another MAC, one that lost
its address, a loss with nothing in flight, a function behind a hub after port and hub
losses and behind one that falls silent, and the ECM reader's and the supervisor's
periods.

The hub watcher's cases run it beside a script over the simulated hub, in virtual time and
with the same bound: devices that come and go on several ports, one exchanged for another
between two reports, one put back while its loss is told, a bouncing plug, a port the hub
disabled, a device the sink refuses or cannot enumerate; the endpoint halted once, always
stalling, always failing, missing, reporting nonsense, and filling its packet; a port's
and the hub's over-current; port requests that fail; an empty pool before the start,
during a reset and once the endpoint is known; a hub silent for longer than a request's
limit; a lost hub.

The simulated host keeps each endpoint's data toggle on the device's side: a packet with
the wrong one is lost and counted (`toggle_mismatches`), so a class driver that clears a
halt without going back to DATA0 fails its test.

## usb_pull_out_test

`tests/usb_pull_out_test.cpp`, one case: 500 seeds of `sim::search`. A network adapter
sends and reads, becomes busy and is pulled out, and the program detaches the driver, each
at a moment that the seed chooses. Every transfer ends before `detach()` returns, no buffer
is lost, each frame that was taken arrives, is counted as an error or was canceled, and the
adapter works when it is plugged in again. Its mutations are in `pull_out_mutations.json`.

## usb_hid_test

`tests/hid_test.cpp`: the boot keyboard's interface and endpoint, report parsing, the
phantom state and the POSTFail and ErrorUndefined reports, US characters, SET_PROTOCOL
and SET_IDLE, the event ring, a halted endpoint, a stalling endpoint read once per period,
a usage repeated in one report, an endpoint of more than 64 bytes.

## usb_mass_storage_test

`tests/usb_mass_storage_test.cpp`, 55 cases on linux-gcc, linux-clang and linux-asan, over
the simulated host and stick, in virtual time with a bound on the loop's turns:

- The parsers and command layouts; the shared block contract at full, high and super
  speed, with 512-byte and 4 KiB blocks, and with full speed's packets of 8, 16 and 32
  bytes, where a command block, a status and most answers take several.
- Media: over 2 TiB, exactly 2^32 - 1 blocks, capacities that make no sense, protected,
  protected without saying so, absent and put in later, becoming ready, changed in use; a
  reset, a fault and a canceled request on a removable medium and on one that stays.
- Commands that fail: each kind of sense in both formats, unit attentions once and without
  end, a stick without a cache command, data that ends early with a STALL or a short
  packet, and one that says passed and moved less.
- Writes that the stick lost from its cache: a reset of every kind reported before the
  flush, on it, between two writes, before a fua write, and after a good flush, where it
  fails nothing; a stick enumerated again; a medium that went; a flush canceled in
  between; a deferred error; a stick without a cache command.
- The transport: seven kinds of wrong status, five of them in several packets too, a
  status that stalls or is empty once and for ever, one that never comes, a stick that
  stops answering and comes back, a controller that hangs in the recovery, a bus error at
  each stage, a stick pulled out while it reads and while it writes, a canceled request,
  two requests at once, and `present()` with and without a request on the way.

`dwc2_storage_test` (8 cases) and `xhci_storage_test` (3) run the contract, a stick pulled
out and a lost status over the register models, the first also 8-byte packets. Their
entries are in `mass_storage_mutations.json`.

`usb_mass_storage_fuzz` drives the parsers and a whole disk against a stick whose every
answer comes from the input, at super, high and full speed, there with each packet size;
60 s found nothing. Its 18 seeds are made by hand.

## usb_refused_test

`tests/usb_refused_test.cpp`: each scenario is run again and again with the default pool
emptied one turn of the loop later, until it ends first, so every coroutine frame taken on
the way is refused once.

- A stick's start, and its reads, `fua` writes and flushes: as they are, with a recovery
  owed, with a stalled data stage, with a changed medium. The buffers are back, and the
  next request works, after `find_medium()` where the disk says it is not ready. A
  transfer takes one frame with Clang.
- The hub watcher, 3 s without memory while a device is there and is pulled out: the sink
  is told of each once.
- `enumerate_port` broken off by a refused frame, then called for the next port: the first
  device does not answer in the second's place. A hub that is started again forgets it.
- The next-port contract (`vtr/usb/testing/next_port.hpp`) for two ports of a hub: an
  enumeration that ends early, by the device or the hub at each of its requests, or by a
  loss, a cancel or a refused frame at each turn, then the next port's and the same one's.
  A reset whose answer is lost has its longest time before the port is disabled, and a
  device that the caller enumerated with `reset_port` stays. `dwc2_next_port_test` and
  `xhci_next_port_test` run the contract over the register models.
- The supervisor, 3 s without memory around a loss, on the root port and behind a hub: the
  function comes back.
- A sink whose `disconnected()`, and a function whose `detach()`, throws `out_of_space`
  once: each is called again.
- A hub with two devices is lost, and the sink's first three calls are refused: each device
  is told gone, once. If every call is refused, a stop ends the watch and `taken()` has both.
- ECM's notification endpoint and a keyboard's endpoint halt while there is no memory for
  a second: `run()` goes on, and clears the halt afterwards. With Clang the clear's frame
  is a part of `run()`'s, so only GCC refuses it.

## usb_shared_bus_test

`tests/usb_shared_bus_test.cpp`: a hub on the root port and one on that hub's port, on a
`shared_bus`. The mutation entries are in `shared_bus_mutations.json`.

- The next-port contract for two ports of one hub, and from either hub to the other. After
  each way to end early there is one device at address 0 at a time, a refused frame and a
  hub that breaks included.
- Four ports of the two hubs enumerated at once: each gives its own device, at an address
  of its own. A device that is silent after its address holds up no other; one that is
  silent at address 0 does, and a stop ends the wait.
- An address in use is refused, before the port is reset; the port's own may be given
  again. With all 127 in use the next device is refused, until one is given back.
- A port left at address 0: nobody is enumerated while its hub refuses to turn it off, and
  then it is off first, after the longest time that its reset can take. A port that was
  turned off is not turned off again. A hub that is gone owes nothing, whether its loss is
  known or not; one that is enumerated again is not asked before. One whose `hub_device`
  was destroyed is still asked, and one that is driven by another knows its port.
- A hub is `busy()` while it is asked, and is not started then.
- A hub gives its ports' addresses back when it is started again or destroyed, and
  `hub_watcher` a port's once `disconnected()` has ended, or once the port of a device
  that the sink did not take is off.

## usb_root_watch_test

`tests/usb_root_watch_test.cpp` runs `vtr/usb/testing/root_watch.hpp`'s contract over the
simulated host, whose one port is the controller. `xhci_root_watch_test` (three ports, two
of them the halves of one socket) and `dwc2_root_watch_test` run it over the register
models. The mutation entries are in `root_watch_mutations.json`. Each case for one `run()`
and for two:

- A device comes and goes, and is told once each time. One that is mute, stalls or answers
  with an error gets two tries, is told once, has no address once it is pulled out, and is
  tried again when it is plugged in again. Devices that take 900 ms and 3 s for an answer
  are connected.
- A contact that breaks for 5 or 120 ms, a stop and a stopped controller, each at every 10
  ms of a try; a stop in a second try, after which that one is made again.
- No memory for frames from each turn of a try and of a loss: the lack is told once, and the
  device is connected, or told as gone, once there is memory. All 127 addresses in use.
- A task that still uses its device when it is gone: nobody gets the address, and its port
  is left alone until it lets go.
- After a `run()` that a stop or the controller ended, in a try and beside a connected
  device: no timer is left, and nobody is told or asked anything while the device leaves
  and comes again. Every other case ends with its `run()`s and sees nothing later.
- With several ports: how long a mute device holds up another; a second try that gives way
  three times; a slow device beside a plug that is loose, in three rhythms; a failed device
  exchanged beside a try.

Besides the contract: what the sink throws comes out of `run()`, a configuration larger
than `scratch`, `scratch` after refused frames and stops, and on `xhci`'s model a stick
that moves from a socket's USB 2 half to the other, and one exchanged between two looks.

## usb_sockets_test

`tests/usb_sockets_test.cpp` runs `vtr/usb/testing/sockets.hpp`'s contract for `sockets`
and `stick` over the simulated host. `xhci_sockets_test` and `dwc2_sockets_test` run it
over the register models. The mutation entries are in `sockets_mutations.json`.

- Two hubs in a row with a device on each: each is told once, with its socket, when it
  comes, goes in part and comes again.
- What nobody took is offered again when a taker lets go, and when one wishes so.
- A taker that wishes for a reset has its device gone and back, three times, at the
  controller's own socket and behind one hub and two, and its neighbours notice nothing.
- A mute device on a hub, and when its neighbour is told.
- A hub that stalls, fails, falls silent or loses an answer at each of its requests works
  all the same or is told as failed, once, and the next one in its socket works. (Over
  DWC2, whose bed has a turn each 125 us, every third request.)
- A hub that is lost while it is plugged in; no coroutine frame for a while from each turn
  on; a stop, and the end of the controller, at each moment of a hub's life; a taker that
  throws; no address left.
- A stick at work behind two hubs, one of which is pulled out, and the next stick; two
  sticks, with the first pulled out; one that the program's choice turns down, by its
  answer or a throw; one pulled out while the choice reads it.

Besides the contract: a hub of USB 3 and the sixth in a row, a port that somebody else has
enabled, a second `run()` after a stop and one after the controller has started again, a
stick exchanged during a write, a read that failed just before the pull, the frames that a
waiting hub holds, and the words for sockets and devices. On `xhci`'s model a hub of USB 3
has both its halves.

## usb_keyboards_test

`tests/usb_keyboards_test.cpp`, 9 cases of `keyboards` under `sockets`, over the simulated
host with a hub: the keys of two keyboards in order, each with its socket; one pulled out
with keys waiting, and back; a full queue; a wait that is canceled, and a second one; a
keyboard that refuses the boot protocol, or finds no buffer or no memory, asked again
once a second; a device that is no keyboard; the end of the controller. The mutation
entries are in `keyboards_mutations.json`.

## usb_any_keyboard_test and usb_any_scanner_test

`tests/usb_any_keyboard_test.cpp`, 6 cases of `any_keyboard`: keys with nothing beside it,
waits that `close()` ends, ten starts one after the other, a start without memory or a
buffer, buffers of its own. The mutation entries are in `any_keyboard_mutations.json`.

`tests/usb_any_scanner_test.cpp`, 25 cases of `any_scanner`: every line is given as it was
typed, or told as lost in its turn. Up to 18 reports in a row are lost, from each of the
20 reports of two scans on, or a whole scan, or every report for a minute; one scanner is
pulled out in a line and at rest, twelve times; two type at once; no Enter comes; a line
or the queue is longer than its room, and as long. A scan that lost its Enter is scanned
again; one, two and three reads in doubt, seen one by one and at once; a number of 20
digits loses each of its keys in turn and goes on a second later; seven other lines follow
a cut one, and none is taken for it. The mutation entries are in
`any_scanner_mutations.json`.

## Frames

`usb_frames`, `usb_mass_storage_frames`, `usb_shared_bus_frames`,
`usb_root_watch_frames` and `usb_sockets_frames` hold the frames of `usb_test`,
`usb_mass_storage_test`, `usb_shared_bus_test`, `usb_root_watch_test` and
`usb_sockets_test` to `frames.json`, `mass_storage_frames.json`,
`shared_bus_frames.json`, `root_watch_frames.json` and `sockets_frames.json`.
`usb_keyboards_frames` does so for `usb_keyboards_test`, with `keyboards_frames.json`.

## On QEMU

`usb-storage` (`platforms/aarch64-kernel`), a new disk image each time. The demo writes
only to a disk with its mark at the start. There it writes and reads 64 KiB and the last
block, then makes, uses, checks and mounts again a FAT and an exFAT volume, and puts the
mark back; the runner looks for the last block's text and the mark in the image file
afterwards. A disk that is empty, has data after a first block of zeros (as ext4), has
data after an old mark, or whose mark cannot be read is not changed by a byte
(`kernel_xhci_storage_{unmarked,ext4,old_mark,unreadable}_virt_qemu`).
Over DWC2 on the root port and behind a hub (`kernel_usb_storage_raspi3b_qemu`,
`kernel_usb_storage_hub_raspi3b_qemu`), and over xHCI (`kernel_xhci_storage_virt_qemu`)
also with 4 KiB blocks, 3 TiB, write protection, a medium inserted later, two logical
units and a stick pulled out while it is read (`kernel_xhci_storage_*_virt_qemu`). Pulled
out over DWC2 it is tried on the register model only: QEMU's DWC2 asserts, as below.
QEMU's stick breaks no rule, so stalls, wrong statuses and recoveries are the model's too.

The Pi compositions (`platforms/rpi-3b` through usb-hub, `platforms/rpi-zero-2w`) on QEMU
raspi3b. Recovery is not tested on QEMU: unplugging usb-net from raspi3b (`device_del`)
makes QEMU 11.1.4's DWC2 model assert in `usb_ep_get` on a channel it still retries after
a NAK (`dwc2_work_bh`), whatever the guest does.

The keyboard: keys typed through QEMU's monitor over DWC2, on the root port and behind a
hub, and over xHCI (`kernel_usb_kbd_raspi3b_qemu`, `kernel_usb_kbd_hub_raspi3b_qemu`,
`kernel_xhci_kbd_virt_qemu`).

`kernel_xhci_hotplug_virt_qemu` and `kernel_usb_hotplug_raspi3b_qemu`
(`platforms/aarch64-kernel`): a keyboard plugged into and pulled from a usb-hub through the
monitor, seen by the hub watcher over xHCI and over DWC2. QEMU's hub
never sets bit 0 of its report and has no over-current, so those run on the model only.
