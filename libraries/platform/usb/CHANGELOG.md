# Changelog: usb

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: without memory for a frame the program ends (decision 0295). The three
  contracts of `vtr/usb/testing/` (`next_port_contract`, `root_watch_contract`,
  `sockets_contract`) take no type that empties the default pool any more, and try no task
  without memory.
Usage guide unchanged: it says nothing of memory that runs out.
- Added: `cdc_ecm::has_room(frames)` (`io::bounded_packet_device`): whether the next sends find
  a free slot each, asked before a packet is made. A frame of whole USB packets takes two
  slots, and can still be refused.
Usage guide unchanged: the network asks, and a program does not.
- `usb::pipe::in_doubt` (decision 0277): after an interrupt read that failed, a controller
  that can tell says that perhaps nothing was lost, and the next packet settles it.
  `hid::keyboard` counts such reads as `doubts` and no longer as `read_errors`, with one
  for each start and each halt (whether the keyboard's data toggle went back too), and
  `usb::any_scanner` gives a line of which nothing was lost. `scanner_stats` has `doubts`.
  Usage guide unchanged: a scanner's program is the same, and asks less often.
- `usb::any_scanner` gives a code that is scanned again after its Enter was lost
  (`typed_lines::fewest_again`): before, the scan after such a one was always refused, and
  a person scanned three times.
- `root_watch_contract` ends each case with its `run()`s, has a case for what comes after
  them, and takes a millisecond a turn on a bed with a `turn` while nothing moves.
  Usage guide unchanged: the contract is for the tests of controllers.
- `usb::any_scanner` (`vtr/usb/any_scanner.hpp`, decision 0273): whole lines from barcode
  scanners and number pads, with nothing beside it. A line of which something was lost is
  never given: `read_line()` says in its turn that there was one, and why; or that one may
  have been missed (`line_loss::missed`), when reads failed and nobody was known to scan.
  `usb::any_keyboard` (`vtr/usb/any_keyboard.hpp`): the keys of every keyboard so.
  The guide has a scanner's program.
- Fixed: a device put back into a hub's port while the sink was told of its loss was not
  met until it was plugged in once more. The repair adds 480 bytes of code to each program
  that watches a hub.
- `hid::keyboard::run` calls its `read` after each read of the device, failed ones too.
- `usb::sockets` runs a taker that asks for it (`runs_in_sockets`) beside itself, so a
  program with such a one awaits `sockets.run()` alone. One without pays 16 bytes of code
  in `run()`, and nothing in the object.
  Usage guide unchanged: none of its takers has work of its own.
- Changed: on a unit whose medium can be taken out, as INQUIRY says and most sticks say,
  `msc::disk` ends the use of the medium when the unit reports a reset, and when a command
  broke off for a fault or its limit: another card may be in the reader, and it need not
  say so. Requests then fail with `not_connected` until `find_medium()`. The simulated
  stick has `storage_options::removable`, true as before.
- `usb::stick::medium_sign()` and `timers()`, by which a drive's `changed()` tells a stick
  that is plugged in (decision 0262). A card that is exchanged in a reader is not told.
  The guide names `any-drive` for sticks with exFAT.
- Fixed: a coroutine destroyed while its transfer ran left the controller with the address
  of freed memory, which the completion then resumed. It panics now, for `usb::submit`
  and an ECM receive. `usb::transfer_waiter` is the part for a class driver's own awaiter.
- An ECM device, a stick, a disk, a keyboard or a hub destroyed while a request of it runs
  panics too, and so does a keyboard while `run()` waits for its next read, and a hub
  while a port's reset or enumeration waits. A hub is `busy()` for all of that time.
  Usage guide unchanged: its programs keep both until the coroutines have ended.
- A hub that is watched holds one frame less: that of the start, which had ended, stayed
  until the watch did.
  Usage guide unchanged: no call of it changes.
- `usb::sockets` (`vtr/usb/sockets.hpp`): every device in every socket of a controller,
  directly or behind hubs in a row, offered to the program's takers. Hubs are served by
  the library. `usb::stick` (`vtr/usb/stick.hpp`) is a taker and a block device, whichever
  stick is plugged in. `usb::socket`, `usb::text` and `usb::name_of`
  (`vtr/usb/socket.hpp`) say where a device is and what it is, in words (decision 0246).
  Hazards: `usb::sockets` has the controller to itself; `usb::stick` without a choice takes
  the first stick.
- `usb::wish::reset`: a taker that says `may_wish_reset` can have the socket of its device
  reset. `hub_watcher::look_at` and `root_watcher::meet_again` are under it. A program
  without such a taker is unchanged to the byte.
- The guide keeps a file on a stick with `fat::drive` (`usb_note`, and `usb_note_pi`, booted
  on QEMU's Pi 3).
- `usb::keyboards` (`vtr/usb/keyboards.hpp`, decision 0246): a taker that is every keyboard
  that is plugged in, as one queue of keys. Under it, `hid::keyboard::run(stop, buffer,
  read)` takes a buffer of the caller's, and calls it after each report. The guide's
  keyboards are these, on a Raspberry Pi over `raspberry-pi`.
- `msc::disk::present(limit)`: whether the device still answers. `usb::stick` asks it after
  a request that failed, so an error of a stick that is plugged in is told at once.
- `hub_watcher`: a port that gets no memory no longer holds up the hub's other ports.
- Fixed: `msc::disk` repeated a flush after the stick had reported a reset, and called
  writes saved that the reset may have taken from its cache. The next flush, or `fua`
  write, fails once (`io_failure`, `writes_lost`) when a write had completed since the last
  good one. So it does after a medium that went and after `detach()` or another `start()`.
  Hazard: "The first flush on another stick can fail for the last one's writes".
- Fixed: sense data of a deferred error, which is about an earlier write, was taken for the
  command's own. A command that got one it had recovered from passed for done, though the
  stick had not carried it out. The command is repeated, and the next flush fails.
- Fixed: `cdc::ecm_device::run` begun before the first `start()` returned at once, so
  nobody followed the link of an adapter that was plugged in later. It waits for the start.
- Fixed: `cdc::ecm_device` before its first `start()` failed receives and sends with
  `closed`, which ends `net::receive_loop` for good. It says `not_connected`, as after a
  loss, so the loop waits for the adapter.
- Fixed: a receive that was canceled, or failed, inside a frame left the rest of it to the
  next receive, which delivered it as a frame. The rest is dropped (`rx_discarded`).
- Fixed: a control request that ran into `request_limit` said `canceled`, as if its caller
  had stopped it. It says `timed_out` now, and so do `enumerate`, `read_configuration`,
  the hub's requests and the class drivers' `start`. What read `canceled` as a stop went
  wrong: `hub_watcher::run` ended when its hub took longer than 5 s for one request, and
  `cdc::hub_path` counted a function behind a silent hub as present for good. The watcher
  goes on now, and the supervisor takes the silent hub for a loss.
- `usb::root_watcher` (`vtr/usb/root_watch.hpp`): what is plugged into a controller's root
  ports and what is pulled out, told to a sink. It enumerates each device, in two tries,
  with addresses from a `shared_bus` of its own. One mute device no longer holds up the
  others for 5 s. Hazards: `root_watcher` does not see a device that failed exchanged for
  another within 100 ms; a sink's `disconnected()` that never returns keeps its port dead.
  - Usage guide unchanged: it has one port; `xhci`'s guide shows the watcher.
- `usb::testing::sim_host`: a control request that a function answers with an error ends as
  `io_failure`, as on a real controller, not as a stall's `unsupported`.
  - Usage guide unchanged: none of its devices answers with an error.
- `usb::shared_bus` and `enumerate_root` (`vtr/usb/shared_bus.hpp`): several hubs, and
  root ports beside them, on one controller, each driven by a task of its own. One of them
  at a time has a device at address 0, also after an enumeration that a refused coroutine
  frame ended or a hub that did not disable its port, and an address is given once.
  `hub_device` on it takes 0 for "a free address" and has `forget(port)`, which
  `hub_watcher` calls. Hazards: a `shared_bus` knows only what goes through it; an address
  that is given back goes to the next device; a `hub_device` on it is not destroyed while
  it is `busy()`; a hub that does not turn off a port left at
  address 0 blocks every enumeration on its bus.
  - Usage guide unchanged: it has one device and no hub, and a program without a shared
    bus is the same, byte for byte.
- Fixed: `hub_device::enumerate_port` could give the next port's caller the device of the
  port before, which still answered at address 0: after a cancel, after a port reset whose
  answer was lost, and when the hub refused to disable the port. The port is now disabled
  after each of those, or first thing in the next call, which fails if it cannot. Hazard:
  a canceled call sends that request too, and waits for it (`request_limit`, 5 s, for a
  hub that is silent). `vtr/usb/testing/next_port.hpp` is the test of it for any
  controller.
  - Usage guide unchanged: it has no hub, and says nothing of an enumeration that fails.
- `vtr/usb/testing/next_port.hpp` also exchanges the device for another at each moment of
  an enumeration, and takes ports that share no bus (`own_links`).
  Usage guide unchanged: only a controller's tests run the contract.
- With Clang the coroutine frames are far smaller, since each step of a bring-up, a
  recovery or a look at a port takes its own while it runs: `msc::disk::start` holds 3.0
  KB, not 49 KB, and a read 2.0 KB, not 9.9 KB; `hub_watcher::run` 1.3 KB while it waits,
  not 15 KB; `cdc::supervisor::run` 1.0 KB (1.6 KB with `hub_path`), not 7.1 KB (14 KB).
  Images grow by 2 to 7 KB.
- A refused coroutine frame no longer ends `hub_watcher::run`, `cdc::supervisor::run`,
  `ecm_device::run` or `hid::keyboard::run`: the step is made again after its wait,
  counted in `no_memory` (new in the four stats). Every device of a lost hub is told gone,
  or is in `taken()` when `run` was stopped first. In `ecm_device` such a frame also left
  a request counted as in flight, so that every later `detach()` timed out.
  Usage guide unchanged: its programs run a keyboard as before, and it says nothing of a
  frame that is refused.
- Fixed: a request of `msc::disk` that ended because a coroutine frame was refused left
  the disk in use for good, so every later one was refused, and `detach()` panicked.
- Fixed: a device whose `hub_device::enumerate_port` a refused frame ended could answer at
  address 0 in the place of the next port's. Its port is now disabled first.
  Usage guide unchanged: what it says of the frames a device and a stick take still holds,
  and it does not reach a refused one.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API:
  what is plugged in, a keyboard that comes and goes, a stick, and the keyboard on a
  Raspberry Pi 3, which QEMU boots and types on. The README has a `Names:` line.
- Fixed: a `hid::keyboard` started again remembered the keys that were down when it was
  pulled out, and ignored the next press of each. `start()` now queues their releases.
- Fixed: `transfer_queue` freed the pipe of a failed transfer before its `on_complete`
  ran, so the next one could start first. The pipe is now free only after it.
- `transfer::untouched`: whether the device took none of a failed OUT. A controller sets
  it; one that does not says false once the transfer ran. `testing/sim_host.hpp`: the fault
  `holds_on`, a running transfer that a cancel does not end.
- `mass_storage.hpp`, `scsi.hpp`: `msc::disk`, a USB stick as an `io::block_device` over
  the Bulk-Only Transport (decision 0232); `mass_storage_legacy.hpp` for FAT and exFAT.
  New fuzz target `usb_mass_storage_fuzz`, and a stick model in `testing/`. Hazards: a
  stick that stops answering holds a request for up to 30 s; a stick that says it has no
  SYNCHRONIZE CACHE is taken to have no cache; a stick pulled out loses the writes since
  the last `flush()`; a changed medium can be missed.
- Fixed: `msc::disk` went on over the medium after a failed command whose REQUEST SENSE
  failed too, which may have been the only report of a change. The use of the medium now
  ends, until `find_medium()`.
- `hub.hpp`: `clear_tt_buffer` and `tt_buffer`, the request that has a high-speed hub drop a
  split packet. `transfer_queue::next` takes an optional condition on what may run. The hub
  model of `testing/sim_host.hpp` answers the request when it is high speed.
- `testing/sim_keyboard.hpp`: the boot keyboard model that `usb_hid_test` and `xhci_test`
  each had, now one. No change in the class drivers.
- `hub_watch.hpp`: `hub_watcher`, hot-plug on every port of a hub from its status-change
  endpoint. Hazards: one owner of a hub's changes; a hub whose status-change endpoint
  failed three reads in a row is polled; a port whose requests failed three times is not
  looked at again until the hub reports it.
- API change (finding P13BU-13): `hub_device<Host, Timers, Pool>` and
  `cdc::hub_path<Host, Timers, Pool, Finder>` take a buffer pool, and each status read a
  lease of its own from it, so hub requests may overlap (one made during another failed
  with `no_buffer_space`). `hub_device::start` no longer takes a lease and `stop()`
  returns nothing. New: `port_feature`, `status`, `clear_change`, `no_buffer`.
- `testing/sim_host.hpp` checks data toggles for every function (`toggle_mismatches`;
  finding P13BS-10), and its hub model has a status-change endpoint, over-current and
  port errors.
- The `host.hpp` contract allows a controller driver to complete a transfer as `closed`
  with an empty lease, when its controller cannot be shown to have stopped (`hal/xhci`).
  Hazard: class drivers lend their own members to the controller. No code change.
- `cdc_ecm.hpp` and `testing/sim_host.hpp` keep the declarations and their contracts;
  the member functions' bodies moved, unchanged, into `detail/cdc_ecm_impl.hpp` and
  `testing/detail/sim_host_impl.hpp`, which they include. No change in behaviour or API.
- 13j E8 Packet devices (decision 0096): `ecm_device`'s receive and `try_transmit` throw:
  `io_failure` with the code kept (`not_connected` once the function is lost;
  `unsupported` for a second STALL), `state_conflict` (`closed`) before start,
  `invalid_argument` for a refused frame (was `message_too_long`) or receive lease. A
  function a transfer found gone (`gone()`) refuses sends and receives at once, as after
  `detach()`. The constants, `find_ecm` and `parse_notification` moved to
  `cdc_descriptors.hpp` (`cdc_ecm.hpp` includes it). The packet contract runs its
  converted cases (unplugging the function fails the device; `refuses_vlan_tag`).
- Decision 0093 (arming a timer cannot fail): `timer_failures` is removed from
  `ecm_device`, the supervisor and `hid::keyboard`; their waits are `io::pause_until`
  again (the `backoff_until` of P13B-C1 below is gone); a control request or send no
  longer fails `no_buffer_space` for want of a timer.
- Finding P13B-C1: `ecm_device::run`, the supervisor's waits and `hid::keyboard::run`
  wait with `io::backoff_until`; with the timer heap full they suspend until a timer can
  be armed instead of going round at once (a spin that issued transfers back to back).
- `cdc::supervisor` is the supervisor's name (`ecm_supervisor` stays, an alias): it keeps
  any device with `ecm_device`'s recovery interface (the LAN95xx's). `hub_path` takes a
  function finder (`ecm_finder`, the default, or `lan95xx::function_finder`).
- `hub_path::present()` counts a port-status request that could not be timed (a full
  timer heap: no_buffer_space) or was canceled as present, not as a loss: with the heap
  full the 3B's supervisor tore down a working function and the link went down and up
  (found by the Pi twins' fault matrix once it filled the heap).
- `exec::testing::heap_filler` keeps the heap full in the tests of a full timer heap
  (every slot a timer frees taken before a task runs).

## 0.1.0

- Super speed (phase 13f, decision 0091): `usb::speed::super`, and a USB 3 device
  descriptor's bMaxPacketSize0 exponent (09h with bcdUSB 3.0 or later: 512 bytes;
  `device_descriptor::max_packet0` is 16 bits) for devices on xHCI's USB 3 ports.
  `usb::translates_transactions<H>`: a controller that reaches full- and low-speed
  devices behind hubs itself (xHCI) has `hub_device::reset_port` enumerate them instead
  of refusing them with `unsupported` (DWC2 still refuses).

- `usb::hid::keyboard`: a keyboard in the HID boot protocol (SET_PROTOCOL, SET_IDLE,
  8-byte reports into press and release events with US-layout characters, the phantom
  state and short reports dropped and counted, a bounded event ring). Review 2026-12-12
  (P13BS-6, 10, 11, 19): POSTFail and ErrorUndefined reports dropped like the phantom
  state, a usage repeated in a report taken once, a halted endpoint cleared (`halts`),
  interrupt endpoints of 8 to 64 bytes only.

- First version (phase 13b, decision 0070): USB 2.0 chapter 9 setup packets and
  descriptor parsers; the `transfer` request, `transfer_queue` and the `host_controller`
  and `root_hub` concepts with an awaiter adapter; root-port reset, enumeration,
  configuration and string reads with per-request deadlines; the CDC-ECM class driver as
  an `io::packet_device` (bring-up, packet filter, link notifications, zero-length packet
  framing both ways); a simulated host and functions for tests.
- Review fixes (`plan/reviews/2026-12-12-p13b-usb-rpi.md`): `hub_device::enumerate_port`
  and `disable_port` (a failed device's port disabled); `reset_root_port` waits for the
  connect and its debounce; ECM clears halted endpoints (CLEAR_FEATURE(ENDPOINT_HALT),
  toggle back to DATA0), counts every discarded transfer (`rx_discarded`) and ends a
  frame that never ends at `discard_limit`, and keeps its notification buffer on cache
  lines of its own; overlapping hub requests refused instead of sharing the buffer.
- Review P13BU-12: ECM sends have a deadline (`tx_limit`, 2 s; `tx_timeouts`): a
  function that never takes data no longer keeps the transmit slots; a slot is free at
  its transfer's terminal completion; a send whose deadline cannot be armed is refused.
- Review P13BU-11: recovery after a USB loss. `ecm_device::detach` (teardown, waits for
  every transfer in flight), `start` again (same MAC and segment size only:
  `address_unavailable`, `refused`), `gone()`, `in_flight()`; sends and receives fail
  with `not_connected` while detached; `link_changed()` reports a short outage as down
  then up. `recovery.hpp`: `find_function`, `root_path`, `ecm_supervisor`;
  `hub_path.hpp`: `hub_path`. `hub_device::start` keeps its lease whatever the result,
  `stop()` gives it back. The simulated ECM function can NAK OUT data for good
  (`nak_bulk_out`) and ends its frames at a bus reset.
