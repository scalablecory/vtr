# usb

Status: experimental (0.1.0). Decision 0070.

Names: target `vtr::usb`, include `<vtr/usb/...>`, namespace `vtr::usb`.

The portable half of a USB host: what a class driver and a host controller driver share,
with no controller in it (DWC2 is `hal/dwc2`, xHCI `hal/xhci`). It is the core the
Raspberry Pi compositions use to bring up a CDC-ECM network function, directly on a root
port or behind a hub; it is not a device-side (gadget) stack. [USAGE.md](USAGE.md) shows
it in use.

- Chapter 9 setup packets, request builders and descriptor parsers (device,
  configuration walk, interface, endpoint, strings, the MAC address string). Speeds low
  to super; a USB 3 device descriptor's bMaxPacketSize0 of 09h (bcdUSB 3.0 or later) is
  a 512-byte control endpoint (USB 3.2 9.6.1), for xHCI's super speed ports (decision
  0091).
- `usb::transfer`, a callback request a controller completes, and `usb::submit`, the
  awaiter over any `host_controller`.
- `usb::transfer_queue`: pending list, one transfer at a time per pipe, cancellation
  bookkeeping and deferred delivery, for controllers to share.
- Root-port reset and enumeration (address assignment, device descriptor,
  configuration and string reads), every request under a deadline.
- `usb::cdc::ecm_device`: a CDC-ECM function as an `io::packet_device` (bring-up, packet
  filter, link notifications, zero-length packet framing both ways).
- `usb::hub_device`: the hub class (USB 2.0 ch. 11): configuration, port power, port
  status, port reset and disable, so a function behind a hub enumerates like one on a
  root port. However its enumeration ends, `enumerate_port` leaves no device at address 0
  that could answer for the next port's: it disables the port.
- `usb::shared_bus`: one controller for several hubs, and root ports beside them, each
  driven by a task of its own. Their enumerations take turns at address 0, a port that one
  hub's driver had to leave there is turned off before the next turn, and the bus knows
  which of the 127 addresses are free. `enumerate_root` is a root port's enumeration on
  it.
- `usb::hub_watcher`: hot-plug on every port of a hub. It reads the hub's status-change
  endpoint, clears each change, debounces a connection, and tells the composition's sink
  what connected and what went; it polls the ports of a hub whose endpoint is missing or
  keeps failing.
- `usb::root_watcher`: the same for a controller's root ports, and it enumerates: a sink
  is told of each device with its address and configuration, of each that is gone, and of
  each that failed two tries. A mute device holds up another port by 1.5 s at most, and
  has itself the full time of USB in its second try.
- `usb::sockets`: every device in every socket of a controller, directly or behind hubs in
  a row, offered to the program's takers in their order (decision 0246). A hub is served
  by a task of its own, and a device that nobody wants is offered again when a taker lets
  go of another. `usb::socket` says where a device is, `usb::text` says it in words.
- `usb::stick`: a taker that is a block device, whichever stick is plugged in: the first
  one, or the one that the program's coroutine recognizes by reading it.
- `usb::keyboards`: a taker that is every keyboard that is plugged in, as one queue of
  the keys that were pressed. Keyboards come and go under it.
- `usb::any_keyboard` and `usb::any_scanner`: the same for a program with nothing else on
  its USB, which needs nothing beside it (decision 0273). The second gives whole lines
  from barcode scanners, and says when one was lost.
- `usb::hid::keyboard`: a keyboard in the HID boot protocol (8-byte reports turned into
  press and release events with US-layout characters, a bounded event ring). Reports
  with an error usage (ErrorRollOver, POSTFail, ErrorUndefined) keep the state; a usage
  repeated in one report is one key; interrupt endpoints of 8 to 64 bytes.
- `usb::msc::disk`: a USB stick or disk as an `io::block_device` (decision 0232): the
  Bulk-Only Transport with the SCSI commands a stick needs, 512 to 4096-byte blocks, media
  over 2 TiB, write protection, a medium put in or changed later, and the reset recovery.
- Halted endpoints: the ECM driver and the HID keyboard clear a STALLed endpoint
  (CLEAR_FEATURE(ENDPOINT_HALT)) and restart its toggle at DATA0.
- A transmit deadline: an ECM send the function does not take within `tx_limit` (2 s) is
  canceled, its slot and lease free once the controller completed it.
- Loss and recovery: `ecm_device::detach` tears a lost function down
  (every transfer in flight completes first), `start` brings it up again (the same MAC
  and segment size only), and `cdc::supervisor` (`recovery.hpp`; also named
  `ecm_supervisor`) watches the function and does both, re-enumerating from the root
  port's reset through a path: `root_path` (the function on the root port) or `hub_path`
  (behind a hub, `hub_path.hpp`). The supervisor takes any device with `ecm_device`'s
  recovery interface (`ready`, `gone`, `detach`, `start`): hal/lan95xx's, behind a
  `hub_path` whose function finder is `lan95xx::function_finder` (`ecm_finder` by
  default), keeps the Pi 3B's LAN9514 up the same way.
- No spin after a failure: the ECM notification read, the
  supervisor's check and retries and the keyboard's read wait out their period with
  `io::pause_until`, which always waits (arming a timer cannot fail, decision 0093).
  A refused request is not a loss either: `hub_path::present()` takes a port-status
  request refused for want of a resource (no_buffer_space) or canceled as "present",
  and asks again at the next check. A hub that is silent for `request_limit` is a loss.

Untrusted input: descriptors, strings, notifications, hub status and keyboard reports from a USB device (`usb_descriptor_fuzz`), and a stick's status, data stages, sense, identity, capacity and mode data (`usb_mass_storage_fuzz`).
Footprint gate: `usb_footprint`.

## Files

- `include/vtr/usb/usb.hpp`: speeds, transfer types, setup packets and request
  builders, descriptor parsers and the walker, string and MAC string decoding.
- `include/vtr/usb/host.hpp`: `pipe`, `transfer`, the `host_controller` and `root_hub`
  concepts, request sizing (`in_request_size`, `control_in_room`), the awaiter and
  `submit`.
- `include/vtr/usb/controller.hpp`: `transfer_queue`.
- `include/vtr/usb/enumerate.hpp`: `control`, `reset_root_port`, `enumerate`,
  `read_configuration`, `read_string`, and their timing constants.
- `include/vtr/usb/hub.hpp`: the hub class: `parse_hub_descriptor`,
  `parse_port_status`, port requests, `clear_tt_buffer` (for a controller that makes split
  transactions) and `hub_device` (power, port status, port reset,
  port disable, `enumerate_port`, the hub's own status).
- `include/vtr/usb/hub_watch.hpp`: `find_change_endpoint`, `parse_hub_changes`,
  `interrupt_period`, the `hub_sink` concept and `hub_watcher`.
- `include/vtr/usb/detail/hub_watch_impl.hpp`: the bodies of `hub_watcher`'s member
  functions.
- `include/vtr/usb/shared_bus.hpp`: `shared_bus` and `enumerate_root`;
  `include/vtr/usb/detail/shared_bus_impl.hpp` has their bodies.
- `include/vtr/usb/root_watch.hpp`: `root_watcher`, `place`, `root_watch_stats` and the
  `port_sink`, `numbered_ports` and `watched_controller` concepts;
  `include/vtr/usb/detail/root_watch_impl.hpp` has its bodies.
- `include/vtr/usb/socket.hpp`: `socket`, `text`, `name_of`;
  `include/vtr/usb/detail/socket_impl.hpp` has their bodies.
- `include/vtr/usb/sockets.hpp`: `sockets`, what a taker is (`device_taker`,
  `device_teller`, `wish`) and `buffer_source`; `include/vtr/usb/detail/sockets_impl.hpp`
  has its bodies.
- `include/vtr/usb/stick.hpp`: `stick` and `stick_choice`;
  `include/vtr/usb/detail/stick_impl.hpp` has its bodies.
- `include/vtr/usb/keyboards.hpp`: `keyboards`, `key` and `keyboards_stats`;
  `include/vtr/usb/detail/keyboards_impl.hpp` has its bodies.
- `include/vtr/usb/any_keyboard.hpp`: `any_keyboard`, every keyboard with nothing beside
  it.
- `include/vtr/usb/any_scanner.hpp`: `any_scanner`, whole lines from barcode scanners and
  number pads: `scanned_line`, `line_loss`, `describe`, `scanner_stats`;
  `include/vtr/usb/detail/any_scanner_impl.hpp` has its bodies, and
  `include/vtr/usb/detail/typed_alone.hpp` what the two share.
- `include/vtr/usb/cdc_descriptors.hpp`: CDC and ECM constants, `find_ecm`,
  `parse_notification`.
- `include/vtr/usb/cdc_ecm.hpp`: `ecm_device`, declared with its contracts. A receive
  cannot be abandoned: cancel it, then await it.
- `include/vtr/usb/detail/cdc_ecm_impl.hpp`: the bodies of `ecm_device`'s member
  functions.
- `include/vtr/usb/hid_keyboard.hpp`: the HID boot keyboard: `find_keyboard`,
  `parse_report`, `to_ascii`, `keyboard`, which can be started again after an unplug.
- `include/vtr/usb/scsi.hpp`: the SCSI commands a stick needs and the parsers of its
  answers, with no transport in it.
- `include/vtr/usb/mass_storage.hpp`: `find_storage`, the transport's wrappers, and
  `msc::disk`, declared with its contracts.
- `include/vtr/usb/detail/mass_storage_impl.hpp`: their bodies.
- `include/vtr/usb/mass_storage_legacy.hpp`: `msc::legacy::disk`, the disk with its
  failures as codes, for FAT and exFAT.
- `include/vtr/usb/recovery.hpp`: `find_function` (the ECM function of an enumerated
  device) and `ecm_finder`, `root_path`, `supervisor` (`ecm_supervisor`).
- `include/vtr/usb/hub_path.hpp`: `hub_path`, the function behind a hub on the root port
  (its `Finder` names which function).
- `include/vtr/usb/testing/sim_host.hpp`: hosted test doubles: a host controller over
  simulated functions, a standard function, a CDC-ECM function model and a hub model,
  with faults.
- `include/vtr/usb/testing/detail/sim_host_impl.hpp`: the bodies of the test doubles'
  member functions.
- `include/vtr/usb/testing/sim_keyboard.hpp`: a HID boot keyboard function model.
- `include/vtr/usb/testing/sim_storage.hpp`: a stick model with faults in its data, status
  and sense; `include/vtr/usb/testing/detail/sim_storage_impl.hpp` has its bodies.
- `include/vtr/usb/testing/next_port.hpp`: the contract that a controller and a hub keep:
  an enumeration that ends early, in every way, does not change what the next port gives.
- `include/vtr/usb/testing/root_watch.hpp`: what a `root_watcher` owes its program, over
  any controller's test bed; `include/vtr/usb/testing/detail/root_watch_impl.hpp` has its
  bodies.
- `include/vtr/usb/testing/sockets.hpp`: what `sockets` and `stick` owe their program, over
  any controller's test bed; `include/vtr/usb/testing/detail/sockets_impl.hpp` has its
  bodies.
- `include/vtr/usb/testing/storage_rig.hpp`: a disk, a stick model and their buffers over
  any controller's test bed.
- `tests/usb_mass_storage_test.cpp` is a test of its own, as is `tests/hid_test.cpp`:
  `usb_hid_test`.
- `tests/usb_test.cpp` (parsers, transfers, enumeration, ECM, hubs),
  `tests/recovery_test.cpp` (the transmit deadline, teardown and recovery) and
  `tests/usb_hub_watch_test.cpp` (hot-plug on a hub's ports) make one `usb_test`;
  `tests/sim_bench.hpp` is the simulated bus they share.
- `tests/usb_pull_out_test.cpp`: an adapter pulled out at any moment, over 500 seeds.
- `tests/usb_refused_test.cpp`: refused coroutine frames, over
  `vtr/allocators/testing/refused_frames.hpp`, a default pool that a test can empty.
- `tests/usb_shared_bus_test.cpp`: two hubs, one behind the other, on a `shared_bus`.
- `tests/usb_root_watch_test.cpp`: `root_watcher` on a controller with one port.
- `tests/usb_sockets_test.cpp`: `sockets` and `stick` on a controller with one port, and
  `tests/usb_keyboards_test.cpp`: `keyboards` there, behind a hub.

## Ownership, cancellation, allocation

A submitted transfer owns its lease until its completion; the completion hands it back
(`io::completion`). Cancellation through the transfer's token asks the controller to stop
it; the completion still comes, with `canceled`, once the controller no longer touches the
buffer (cancellation is not reclamation). A coroutine that is destroyed while its transfer
runs panics, a read of a stick and an ECM receive included: cancel it, then await it. The
contract of `io::packet_device` lets such a receive be abandoned, with the buffer kept
until the device is done with it; the ECM driver does not do that. An ECM device, a stick,
a disk, a keyboard or a hub destroyed while a request of it runs panics too, a keyboard
also between two reads of its `run()` and a hub while it resets a port. A transfer begun
after `shutdown()` needs one more `poll()` to complete. Cancel callbacks only mark the
transfer; completions are delivered from `poll()`, never from inside `submit` or a cancel
callback. A transfer that failed keeps its pipe until its completion has run, so the
driver can cancel what waits behind it before any of that starts; `transfer::untouched`
then says whether the device took none of an OUT's packets, false wherever the controller
cannot tell. Only coroutine frames are allocated ("Limits and frames"): the queue is
intrusive, the ECM driver has `Slots` fixed transmit slots (default 16) and borrows its
notification buffer from itself. That buffer is a DMA target: it is `dma_line` (64) bytes
aligned to 64, so on a non-coherent controller its cache maintenance meets no field the
CPU writes during the transfer (the object is then 64-aligned too). Every other IN buffer
is a pool slot (64-aligned, whole lines). `hub_device` keeps no buffer: each status read
takes a lease from the pool it was made with for as long as it runs, so requests may
overlap; with the pool empty the read fails at once with `no_buffer_space` (counted in
`no_buffer()`). A request without a data stage takes none. `hub_watcher` keeps one lease
of that pool for its status-change read (for as long as nothing changes, on a controller
that does not report NAKs) and needs one more for its port reads.

Each ECM send holds a deadline (`T::deadline`, one executor timer per slot in use) and a
cancel source in its slot. At the deadline the transfer is canceled; the slot and its
lease are free only at the transfer's completion, after the controller let go of the
buffer (a channel that does not halt keeps both: `dwc2_test` "keeps its slot").
`detach()` cancels every send, the receives (through a cancel source of the device's that
each receive links to its caller's token), the notification read and a halt clear, and
returns once `in_flight()` is 0; `start()` refuses to run while anything is in flight,
then rebuilds the pipes (toggles at DATA0). No completion of a torn-down function can
reach a restarted one: nothing is resubmitted after detach, and start waits for every
terminal completion.

`msc::disk` allocates nothing but its coroutine frames. Data moves straight between the
device and the caller's lease, which starts at a multiple of 64 bytes; the command, the
status and the last part of a read that is no whole packet use the disk's own aligned
buffers. What it keeps from one request to the next, and what ends it:

- A reset recovery that is owed, after a command that broke off, ran over its limit or was
  canceled: ended by a recovery that succeeds (the next request does it first), `start()`
  or `detach()`.
- The use of a medium: ended by sense data that says it is gone or another, and by a
  failed command whose sense data cannot be read; begun by `find_medium()`. Where the unit
  says that its medium can be taken out (`info().id.removable`, as most sticks do), also
  by a reset that it reports, and by a command that broke off or ran over its limit.
- Writes in the stick's cache: ended by a `flush()` that succeeds. When the stick may have
  lost them (it reports a reset, a power loss or a deferred error, its medium went, or
  `detach()` or `start()` was called), the next `flush()` or `fua` write fails with
  `io_failure`, once, counted in `writes_lost`: a `flush()` that fails before the bus
  tells it too, one that is canceled does not. Without that a repeated flush would be good
  news about writes that are gone.

### Errors

`msc::disk`'s block operations throw as every block device's (`io::block_device`'s
comment, `vtr/io/concepts.hpp`), with the lease back in its pool first; `start()` and
`find_medium()` return codes.

- `io_failure` (`io_failure`): the unit reported an error (`last_sense()` has it), moved
  less than was asked, broke the transport's rules, or may have lost writes that no flush
  had made safe (a flush, a `fua` write); also a request it called illegal,
  since the caller's request was checked. (`timed_out`): over the command's limit.
  (`not_connected`): the stick is gone, or its medium is gone or another.
- `state_conflict` (`closed`): not started, or the controller shut down. (`read_only`): a
  write to a protected medium.
- `invalid_argument`: a request the block checks refuse, before the bus.
- `out_of_space`: a coroutine frame was refused; from `start()` and `find_medium()` too.

Values: `canceled`, and `no_buffer_space` while another request runs. After every failure
the disk can be used again: a request then recovers the device, or fails in bounded time.

`ecm_device`'s packet operations are converted (decision 0096; `io::packet_device`'s
comment, `vtr/io/packet.hpp`); its `start()` and `detach()`, the transfers, enumeration,
hubs and the supervisor keep their `io::result` codes. A receive throws from its awaiter's
`await_resume` (the completion callbacks stay `noexcept`), with the caller's lease back
in its pool first; `try_transmit` throws before taking the frame, which goes back to its
pool during unwinding.

- `io_failure` (`not_connected`): every receive and send before the first `start()`, and
  once the function is lost: a transfer failed with `not_connected` (`gone()`), or
  `detach()` tore it down; until the next `start()`. The code is kept, so
  `net::receive_loop` backs off and retries rather than ending as it does on `closed`.
- `io_failure` (`unsupported`): a receive whose bulk IN stalled again after its halt was
  cleared; `io_failure` with the controller's code for a receive whose transfer or halt
  clear failed otherwise.
- `invalid_argument` (`invalid_argument`): a frame that is empty or longer than
  `max_segment()` (with wMaxSegmentSize clamped to 1514, an 802.1Q-tagged frame of the
  MTU is refused: the packet contract runs with `refuses_vlan_tag`), and a receive lease
  short of `receive_room()`.

Values: a received frame's size; `canceled`; `message_too_long` for a frame that never
ends within `discard_limit` transfers (the function chose its length: line-rate input);
`no_buffer_space` from `try_transmit` when the slots it needs are taken. A send that
fails or times out after `try_transmit` returned is counted (`tx_errors`, `tx_timeouts`),
not reported to the sender. The callers' conversion boundary is netstack's
`attach_device` and receive loops (`libraries/net/netstack`, README, Errors).

`hub_watcher::run`, `cdc::supervisor::run`, `ecm_device::run` and `hid::keyboard::run` are
conversion boundaries for a coroutine frame that is refused (`out_of_space`), the sink's
frames included: they count it (`no_memory`), wait, and make the step again. The devices
of a lost hub are told gone in the same way, before `run` returns; if it is stopped first,
`taken()` has those that the sink was not told of. `root_watcher::run` is one too, for its
own frames and the sink's `disconnected()`; what the sink's `connected()` and `failed()`
throw comes out of it, and the next `run()` goes on.

`sockets::run` is a boundary for any exception that a taker's `connected()`, `failed()` or
`wish()` throws: the first is kept as an `exception_ptr` while the hubs' tasks end, and
leaves through `run()`; later ones are dropped. A refused frame or an empty pool inside it
is not thrown: the device is told once as `failed(no_buffer_space)` and tried again.
`run()` itself throws `out_of_space` when it has no buffer or frame to begin with.
`stick::find_medium()` passes on what the program's choice throws, and that stick is given
up. `keyboards::pressed()` returns `canceled` and `no_buffer_space` (another one waits),
and throws `out_of_space` when its frame is refused; no failure of a keyboard comes out of
it, but is counted (`retries`).

An `enumerate` that ends early in any way may leave the device at address 0, where it
would answer for the next one: its port is disabled before another is reset. `enumerate`
does not know the port, so `hub_device::enumerate_port` does it for its hub's ports, the
controller for its root ports (`xhci::host`; the one port of the others resets
everything), and the caller after `hub_device::reset_port`. A `shared_bus` does it across
the hubs and root ports on it, and has no `reset_port`.

## Limits and frames

- A control request ends with `timed_out` after `request_limit` (5 s), and with `canceled`
  only when its token was requested; every request, send and pause has its timer (arming
  cannot fail, decision 0093).
- `reset_root_port` waits up to `root_connect_limit` (2 s) for a device to connect
  (looked for every 10 ms), then the 100 ms attach debounce (TATTDB) it must stay
  connected through; then 50 ms in reset and 10 ms of recovery. Enumeration waits 2 ms
  after SET_ADDRESS (USB 2.0 7.1.7.3, 9.2.6.3) and needs a scratch lease of at least
  `scratch_bytes` (64).
- IN transfers ask for whole packets (`in_request_size`); a control IN needs room for its
  length rounded up to packets (`control_in_room`): a controller may write a whole last
  packet. `read_string` needs `control_in_room(ep0, 255)`; ECM's `start` takes a scratch
  lease of 256 bytes or more.
- ECM: frames up to the function's wMaxSegmentSize (clamped to 1514); a receive lease
  needs `receive_room()` (the segment rounded to packets plus one packet, 1600 with
  64-byte packets). Frames of 1 to 13 bytes and empty transfers are dropped and counted;
  an over-long frame is dropped up to its short packet, counted once in `rx_too_long`
  and per transfer in `rx_discarded`; the receive goes on with the next transfer. A frame
  that never ends fails the receive with `message_too_long` after `discard_limit` (64)
  transfers, so a babbling function shows in the counters and the caller's back-off.
- ECM receives: destroying a coroutine that waits for one panics. Other packet devices let
  the receive go, as `io::packet_device` asks; here cancel it and await its end first.
- ECM halts: a STALL on the bulk IN is cleared and the receive tried again, once per
  receive (`halts`; a second throws `io_failure`); a stalled send fails (`tx_errors`) and
  clears the OUT endpoint's halt, the sends queued behind it failing until the clear is
  done. The notification endpoint is cleared by `run`.
- ECM sends: `tx_limit` (`transmit_limit`, 2 s) from `try_transmit`. Timed-out sends
  are counted in `tx_timeouts`.
- Teardown: `detach()` waits up to `detach_limit` (1 s), looking every 1 ms, then fails
  with `timed_out` (call it again). While detached, sends and receives throw `io_failure`
  (`not_connected`; `net::receive_loop` backs off instead of stopping); a restarted
  function with another MAC address or segment size is refused with
  `address_unavailable` (`refused`). `link_changed()` reports an outage shorter than the
  caller's look as a down, then an up.
- Supervisor: looks every `check_period` (250 ms; the root port's state, or a
  GET_PORT_STATUS of the hub port); after a loss it detaches and attempts a bring-up every
  `retry_period` (1 s) until one succeeds, each attempt from the root port's reset (up to
  `root_connect_limit` for a connect). A scratch lease per attempt from its pool
  (`no_scratch` when empty).
- Hub: up to `hub_max_ports` (15) ports; `start` waits twice the hub's power-on time
  plus 100 ms; a port reset is polled `hub_reset_polls` (10) times, 10 ms apart, then
  fails with `io_failure`; its pool's buffers are 64 bytes or more.
- Shared bus: an enumeration that waits for its turn at address 0 looks every `bus_poll`
  (10 ms), without a limit of its own: the one before it may take up to `request_limit`
  for each of its requests. At most 127 devices, the hubs among them; the next gets
  `no_buffer_space`. A `hub_device` on it is 16 bytes larger, for its ports' addresses.
- Hub watcher: a status-change endpoint of up to `hub_change_packet` (64) bytes, read once
  an interval (256 ms at most); after `hub_read_tries` (3) failed reads in a row, every
  port is looked at each `hub_poll_period` (250 ms) instead, until `run` ends. A port
  whose requests fail is tried `hub_port_tries` (3) times, 250 ms apart. Ports are handled
  one at a time, each connection debounced for 100 ms.
- Root watcher: the ports are looked at every `root_look_period` (100 ms), also during a
  try. The first try has `root_first_limit` (1 s) for all its requests, the second
  `request_limit` (5 s) for each; the second gives way to another port `root_give_ways`
  (3) times. With no memory or no address free, a port is tried again every
  `root_memory_period` (250 ms). The object is 640 bytes at most with `xhci::host` (255
  ports) and 128 with one port, on 64 bits; `run`'s frame is 192 bytes (Clang) or 248
  (GCC) while nothing happens.
- Sockets: up to five hubs in a row (`most_sockets`), as many hubs as there are addresses;
  a hub needs a buffer of the pool and its task's frames for as long as it is plugged in:
  1,680 bytes in five frames with Clang while it waits, 2,096 with GCC. Takers are asked
  for a wish every `look_period` (100 ms). A device behind a hub has the root watcher's two
  tries, and the second does not give way to that hub's other sockets. A hub that is lost
  and not seen as pulled out within `lost_hub_limit` (1 s) is told as failed. What waits
  for memory is tried again every 250 to 500 ms.
- Stick: a request that fails asks the stick whether it is still there, and ends at once if
  it answers. Otherwise it waits up to `gone_limit` (750 ms) for the hub to say that the
  stick was pulled out. `find_medium()` waits up to `request_limit` for other sticks to be
  offered after one was given up.
- Mass storage: one command at a time, on logical unit 0; up to 64 KiB a request
  (`max_transfer_bytes`), in transfers of at most 512 packets; 30 s for a command that
  moves data or empties the cache (`data_limit`), 5 s for others (`command_limit`), 10 s
  for a unit to become ready (`ready_limit`); a command repeated for at most 4 unit
  attentions. Blocks of 512, 1024, 2048 or 4096 bytes. Frames: at most five deep (the
  request, the command with its sense, one try, its stages, one stage), and the control
  request's under a recovery.
- Coroutine frames: one per awaited request (`control`, `enumerate`, `read_*`, `start`,
  `detach`) and one for `run`; `receive` is a hand-written awaiter (no frame),
  `try_transmit` is synchronous. The supervisor: one for its `run`, one per look
  (`present`, and `port_status` under it for a hub), and the attempt's while it runs. The
  hub watcher: two for its `run`, and those of the look or the read it is in. Clang puts
  an awaited frame in its caller's; the rare and large steps are kept out of it, so that
  what waits or transfers does not hold their memory. The most memory that frames hold at
  once, and how many are taken, over the simulated host (x86-64; linux-clang, linux-gcc;
  the caller's own frames included):

  | operation | Clang | GCC |
  |---|---|---|
  | `msc::disk::start` | 2,952 bytes, 7 | 2,464, 29 |
  | a read; a `fua` write | 1,976, 3; 3,672, 3 | 2,168, 8; 2,328, 13 |
  | a read that recovers the stick first | 3,112, 6 | 2,312, 14 |
  | `hub_watcher`, waiting for a change | 1,296, none | 1,576, 40 in 5 s |
  | `hub_watcher`, a device unplugged | 6,568, 3 | 3,240, 17 |
  | supervisor with `root_path`, between looks; recovering | 1,040; 4,432, 6 | 1,720; 3,648, 63 |
  | supervisor with `hub_path`, between looks; recovering | 1,592; 6,208, 22 | 1,720; 3,888, 204 |

- `keyboards`: 512 keys wait, 4.5 KB in the object, and the newest is dropped and counted
  when they are full. Each keyboard has a task, of at most 1,536 bytes with Clang and 1,600
  with GCC, and one buffer of the program's pool, for as long as it is plugged in;
  `pressed()` has one frame while it runs (`tests/keyboards_frames.json`,
  `usb_keyboards_frames`).
- `any_scanner` keeps up to 1,024 characters of lines that nobody has read, each line of
  at most 128. `any_scanner::read_line()` and `any_keyboard::pressed()` have two frames
  while they wait. Without a pool of the program's, each device takes a buffer of 2 KB
  from the page heap.
- Frames on a `shared_bus`: a hub's enumeration that waits for its turn holds 3,200 bytes
  with Clang. `tests/frames.json`, `tests/mass_storage_frames.json`,
  `tests/shared_bus_frames.json`, `tests/root_watch_frames.json` and
  `tests/sockets_frames.json` hold the frames to their sizes (`usb_frames`,
  `usb_mass_storage_frames`, `usb_shared_bus_frames`, `usb_root_watch_frames`,
  `usb_sockets_frames`).

## Known hazards

- Class drivers lend their own members to the controller: `ecm_device`, `hid::keyboard`
  and `msc::disk` need static storage under a controller driver that may keep a buffer for
  good (`hal/xhci`, when its controller does not halt; `vtr/usb/host.hpp`).
- One bulk IN in flight per `receive()`: a function that sends faster than the host
  receives is throttled by USB flow control (NAKs), not dropped, but throughput is one
  transfer at a time.
- The ECM link state comes from the function's notifications. A function that never
  sends one (QEMU's usb-net reports connected once) is taken as up from `start`.
- One owner of a hub's changes: `hub_path` and `hub_watcher` each reset ports and clear
  change bits, so they are not used on the same hub. A composition with `hub_path` (the
  Pi 3B's) notices only its function's port.
- A hub whose status-change endpoint failed three reads in a row is polled until `run` is
  started again, even if the endpoint would work by then.
- A port whose requests failed three times is not looked at again until the hub reports a
  change on it: a hub that reported the change once and forgot it leaves the device
  unseen (the change bits stay set in a hub that follows 11.12.3, so it reports again).
- A send cut by its deadline after some of its packets moved leaves a partial frame in
  the function, which it ends at the next frame's short packet: one malformed frame it
  may pass on. A function that NAKs a frame part way and then for 2 s is not expected.
- A device can stay at address 0 behind a hub: a refused coroutine frame ended its
  enumeration, or the hub did not disable its port. The hub's next `enumerate_port`
  disables it first; before a root port of the same controller (xHCI) or a port of another
  hub is reset, call `disable_port`, or put them all on one `shared_bus`.
- A `shared_bus` knows only what goes through it: a hub, a root port or a class driver
  that is given the controller itself, or a second bus, may reset a port during another's
  turn.
- On a `shared_bus` an address is free once it is given back (`forget`, `give_back`), and
  the next device may get it: whatever still uses the old `device` then talks to the new.
  A `hub_device` that is destroyed or started again gives its ports' addresses back: do so
  only once the hub is gone, was enumerated again, or has its ports off.
- A `hub_device` on a `shared_bus` is not destroyed while it is `busy()` (it panics when
  another's turn is just asking the hub to turn a port off).
- A hub on a `shared_bus` that answers with an error when it is to turn off a port left at
  address 0 blocks every enumeration on that bus until it does so, is enumerated again, or
  its own address is given back.
- `root_watcher` does not see a device that failed exchanged for another within
  `root_look_period`: the new one is not tried until it is pulled out.
- A sink's `disconnected()` that never returns keeps its port dead, and holds up the
  `run()` that called it. So does a taker's of `usb::sockets`, for its hub.
- `usb::sockets` has the controller to itself. It panics when a port was enabled before
  `run()`, and does not notice somebody who enumerates or resets a port later.
- `usb::stick` without a choice takes the first stick, which may be the one that the
  machine was started from.
- Every recovery starts from the root port's reset, so a hub port flap re-enumerates the
  hub and every device behind it (simple and leaves no stale address, but slower than
  resetting one port).
- `hub_path::present` takes a failed GET_PORT_STATUS (a CRC error included) as a loss:
  one transient error costs a re-enumeration.
- A function that comes back with another MAC address keeps the network down until the
  original returns (the stack's address cannot change); a function that never returns is
  attempted every `retry_period` for good, each attempt waiting up to 2 s for a connect.
- `detach()` waits for the controller to complete what it canceled: a DWC2 channel
  halted for a cancellation with the port up is waited for without a bound (`hal/dwc2`
  README); the supervisor then retries the detach every second and the function stays
  down.
- The CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive has no time limit of its own;
  the receive's token, or `detach()`, cancels it.
- A stick that stops answering holds a request for up to 30 s, and the next one until its
  recovery's control request fails (5 s).
- A stick that says it has no SYNCHRONIZE CACHE is taken to have no cache. If it has one,
  `flush()` promises what the stick does not keep (`sync_refused` counts it).
- **The first flush on another stick can fail for the last one's writes.** The disk cannot
  tell sticks apart, so after `start()` a loss that no flush has told is told by the next
  one. A stick that loses its power for a moment and reports nothing is not noticed.
- A stick pulled out loses the writes since the last `flush()`, and nothing tells the disk
  before the next request: the composition watches the port.
- **A changed medium can be missed.** A reader reports a change once. If the bus fails
  while it answers the command that would say so, the disk recovers and goes on over the
  new medium, and a mounted file system writes to it. A medium has no identity to compare.
- `start()` takes any stick. After a stick was replaced, destroy the volume of the first
  before `start()` on the second, or its unwritten sectors go there.

### To verify on hardware

No real stick has been used, only the model and QEMU's `usb-storage`, which answers at
once and never breaks a rule. On a board: a full-size read and write at high speed, a
stick pulled out during a write, a card reader's empty slot and changed card, and which
sticks refuse SYNCHRONIZE CACHE or MODE SENSE.
`platforms/aarch64-kernel/demo/storage_check.hpp` is the image for it; it writes only to a
stick marked for it.

## Not supported

Hot-plug in the compositions beyond the recovery of the one function (none uses
`hub_watcher` or `root_watcher`; they stop when the bring-up finds no function), address
allocation without a `shared_bus` (the hub's sink hands out addresses), one sink for a
hub's ports and the root ports, hubs behind hubs in the compositions (only the models have
them), `hub_path` and `root_path` on a `shared_bus`, full- and low-speed functions behind
a high-speed hub, and low-speed ones behind any hub, over a controller without
`translates_transactions` (they are refused with `unsupported`; xHCI has it, and DWC2 as
an option, `vtr/dwc2/splits.hpp`), isochronous transfers, suspend and remote wake-up,
device mode, RNDIS, NCM, multiple configurations in use at once, string languages other
than the first offered. For mass storage: USB Attached SCSI, logical units other than 0,
blocks over 4096 bytes, spinning a disk up or down (START STOP UNIT), locking or ejecting
a medium, TRIM (UNMAP), CD drives, and the sticks that need special handling.

## Verification

`usb_test` (linux-gcc, linux-clang, linux-asan), the `usb_descriptor_fuzz` target with its
seed corpus, the shared packet contract for `ecm_device`, `dwc2_test` over the DWC2
register model, and on QEMU raspi3b the Pi compositions (`platforms/rpi-3b` through
usb-hub, `platforms/rpi-zero-2w`). Recovery runs in virtual time with a bound on the
loop's turns, so a spin fails it; it is not tested on QEMU, whose DWC2 model asserts when
usb-net is unplugged. Hot-plug on a hub runs there over xHCI
(`kernel_xhci_hotplug_virt_qemu`). Mass storage: `usb_mass_storage_test` (55 cases, the
block contract and lost writes among them), `dwc2_storage_test` and `xhci_storage_test`
over the register models, and QEMU's `usb-storage` over both controllers with FAT and
exFAT on it. `usb_refused_test`: the disk and every `run` with coroutine frames refused.
`usb_shared_bus_test`, `xhci_shared_bus_test`: several hubs at once.
`usb_root_watch_test`, `xhci_root_watch_test`, `dwc2_root_watch_test`: one contract for
the root ports. `usb_sockets_test` (15 cases), `xhci_sockets_test`, `dwc2_sockets_test`:
one for `sockets` and `stick`. `usb_keyboards_test` (9 cases): `keyboards`.
`usb_any_keyboard_test` (6 cases) and `usb_any_scanner_test` (24 cases): the two alone,
and each way in which a scanned line could come out wrong. The examples
of the usage guide run as tests; `kernel_guides_raspi3b_qemu` and
`kernel_guides_note_qemu` (`platforms/aarch64-kernel`) type on the two for a Pi. The cases
of each test, and which mutation spec is its, are in `tests/README.md`.

## Benchmarks

`usb_bench` (2026-12-25, AMD Ryzen 9 5950X under WSL2, `linux-clang`, not pinned, fastest
of 5 runs, load average 0.83 to 0.97): a transfer through the queue (submit, start,
finish, deliver) 14.7 ns; `find_ecm` in usb-net's configuration 31.3 ns;
`parse_notification` 0.7 ns. What `sockets` costs while it waits is not measured.
