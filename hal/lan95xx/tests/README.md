# lan95xx tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/lan95xx/tests/mutations.json`). Each is
killed but one, which survives by design: not disarming a send's deadline at its
completion is equivalent, because the slot's next `reserve()` resets its cancel source
and re-arms the deadline (destroying the stale one) before the next submit.

## lan95xx_test

`tests/lan95xx_test.cpp` (linux-gcc, linux-clang, linux-asan) over the simulated host and
the function model (`vtr/lan95xx/testing/sim_lan95xx.hpp`):

- finding the function, bring-up and the registers it leaves, the MAC address given or
  from the EEPROM or neither, a reset and an MII access that never finish, short register
  reads, stalled register requests, half duplex, no cable;
- the packet contract at 64- and 512-byte packets;
- a coroutine destroyed before, during and after its receive, which panics during it
  alone, and the device destroyed during one, which panics;
- RX framing: FCS and status trimmed, error summary, runts, lengths the transfer does not
  hold, trailing bytes, transfers that fill the request, a device that sends no
  zero-length packet;
- TX framing: command words, headroom or a move, the zero-length packet (which the model
  requires, refusing extra bytes past the frame), two slots for it, no room,
  `no_buffer_space`;
- the transmit deadline: sends a device never takes (`nak_out`) time out at `tx_limit`
  and free their slots and leases, in bounded loop turns; one taken before its deadline
  is not canceled; one `stop()` cancels is not counted as a timeout; a host that ignores
  the cancel keeps the slot and the lease until it lets go;
- sends cut inside their frame, by the deadline, a stall or a bus error, or between the
  frame and its zero-length packet: the device stops, what waited behind is not sent, and
  after `detach()` and `start()` the next frame arrives whole (the model keeps a cut frame
  open until a reset); a frame refused at its start takes its zero-length packet with it;
- link down and up through PHY interrupts; a failing interrupt endpoint is not a spin;
- halted bulk IN, bulk OUT and interrupt endpoints;
- `stop()`, `idle()` and a second `start()`; a device gone from the bus;
- a device gone, detached and started again (its address kept, the link down and up, a
  receive loop going on, `run()` reading again); a detach with the notification read in
  flight; a notification read that fails at once retried a period later;
- an address given with `use_address` kept by each later start, one that failed included;
  `run()` begun before the first start follows the link once the device is up; sends and
  receives before it say `not_connected`, and `closed` after a `stop()`;
- a receive canceled two packets into a frame of five, whose rest would read as a frame of
  its own: the next receive gives the next whole frame;
- endpoint sizes.

`lan95xx_frames` holds the frames of `lan95xx_test` to `frames.json`.

## lan95xx_refused_test

`tests/lan95xx_refused_test.cpp`: each case is run again and again with the default pool
emptied one turn of the loop later, until it ends first.

- `start()`: it ends with `out_of_space` or succeeds, `ready()` says which, and the next
  `start()` succeeds.
- `run()`, a second without memory around a halt of the interrupt endpoint and a cable
  pulled and put back: the halt is cleared, the link goes down and up, and `detach()`
  finds nothing in flight. With Clang a freed frame serves the next request, so GCC
  refuses more.

## lan95xx_rx_fuzz

Sends hostile bulk IN transfers (status words, lengths) and interrupt reports.

## The supervisor

The supervisor over this device is tested in the Pi 3B's LAN9514 twin
(`m1_sim_rpi_3b_lan_usb_loss`, `examples/web-app`).
