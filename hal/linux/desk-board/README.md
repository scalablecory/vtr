# desk-board

Status: experimental (0.1.0). Decision 0271.

Names: target `vtr::desk-board`, include `<vtr/desk/...>`, namespace `vtr::desk`.

A computer with Linux as the board of a device's program: a `net::board` whose network
card is a TAP device, so that a program for a thing without an operating system runs on a
developer's desk, with real servers at the other end of its cable. The device's part of
the program stays as it is when it moves to its own board. It is for trying programs out,
not for serving from Linux: that is `net-linux`. How to use it: [USAGE.md](USAGE.md).

- The card goes on by itself when its device is down, deleted and made again, or taken by
  another program, and says each once, with the command that cures it.
- Its cable is the device's carrier: `ip link set tap0 carrier off` pulls it out.
- Ctrl-C and `kill` as a token, for a program that ends well; or a board that leaves the
  signals alone.
- The card, the switch and the board can each be used without the others.

API: `vtr/desk/board.hpp` (`board`, `plain_board`, `board_options`, `board_card`),
`vtr/desk/network_card.hpp` (`network_card`, `card_options`), `vtr/desk/ctrl_c.hpp`
(`ctrl_c`), `vtr/desk/error.hpp` (`error`).

```cpp
desk::board board("tap0");
net::machine net(board, {.hostname = "pot"});
net::run(net, [&](auto& on) { return serve_the_pot(on, board.off()); });
```

Example: `examples/plant_pot_first.cpp` (a plant pot in the network, whose image
`examples/plant-pot` boots).

Standards: IEEE 802.3 frames as Linux's `tun` driver gives them.

Untrusted input: none of its own; it hands frames on, which `ethernet` and what is above
it parse and fuzz.
Footprint gate: `desk_board_footprint`, `desk_board_no_signals_footprint`.

## Files
- `include/vtr/desk/board.hpp`: the board, with Ctrl-C and without.
- `include/vtr/desk/network_card.hpp`, `src/network_card.cpp`: the card.
- `include/vtr/desk/ctrl_c.hpp`, `src/ctrl_c.cpp`: the signals as a token.
- `src/processor.cpp`: `board_card::crypto_features`, `net-linux`'s answer.
- `include/vtr/desk/error.hpp`: why there is no card or no board.
- `include/vtr/desk/detail/trouble.hpp`, `src/trouble.cpp`: the sentences, and who has a
  device.
- `include/vtr/desk/detail/own_room.hpp`: a buffer from the heap that goes with its lease.
- `examples/plant_pot.hpp`: the guide's device; `plant_pot_first.cpp` runs it on the desk,
  `plant_pot_image.cpp` in an image, `plant_pot_hour.cpp` in a simulated office.
- `examples/who_speaks.cpp`: the card alone.

## Ownership, cancellation, allocation

The ring outlives the card and the switch; a `plain_board` holds all of them in that
order. A board outlives its `net::machine`. One thread uses them, the ring's.

A `receive` owns its buffer until it ends, and hands it back in the completion. It ends
with a frame, or as canceled in the ring's next turn after its token was requested; one
that is abandoned leaves its read in the ring, and a frame that comes for it is the next
receive's. Without a device it waits.

The card's end resumes nobody and waits for nothing: a receive that still waits is
destroyed by who has it. What was in the ring has a buffer of its own, which goes when
Linux is done with it. The device is free for the next card after one more turn of the
ring.

`try_transmit` copies the frame into Linux before it returns, or drops it.

What allocates, from the general heap: a coroutine frame and a room of 64 KiB for each
card, taken once and again after an abandoned receive; a coroutine frame and 8 bytes for
each `ctrl_c`. Sending and receiving allocate nothing.

### Errors

- `network_card`'s constructor throws `io_failure` with `error::no_device`, `down`,
  `taken`, `not_allowed`, `no_tap`, `not_a_tap` or `no_room`, and `invalid_argument` with
  `bad_name`. Nothing is left behind. `board` throws the same, `no_ring`, and what
  `ctrl_c` throws: `no_room`.
- Later the same troubles are no failures: `receive` waits, a frame that is sent is
  counted in `stats().lost`, and `trouble()` has the reason.
- Values of `receive`: `canceled`, `message_too_long` for a frame without room in the
  buffer, `no_buffer_space` when the ring or the heap has none. Of `try_transmit`:
  `no_buffer_space` when Linux has none. They stay values, since they come at line rate.
- `try_transmit` throws `invalid_argument` for a frame that is too short, or over the MTU.
- Panics: a second receive beside a first, a second network on a board while the first
  lives.

## Limits and frames

The objects on x86-64 with GCC 14: `network_card` 200 bytes, `ctrl_c` 48, `plain_board`
840, `board` 888. The MTU is the first device's, 576 to 1500. A name has 1 to 15 bytes. 16
`ctrl_c` objects in a process.

A frame is copied twice on its way to the program, by Linux and by the card, and once on
the way out. Each send looks at the device first, two system calls that take most of its
time (Benchmarks).

## Known hazards

- **The signals are the process's.** While a `board` or a `ctrl_c` lives, Ctrl-C and
  `kill` request the token and do nothing else, also for threads that know nothing of it.
  A program with handlers of its own takes `plain_board`.
- **A program that never asks for `off()` needs two presses.** The first requests a token
  that nobody has, and the second ends the process.
- **A card that nothing looks at and nobody receives from does not recover.** The look is
  that of a waiting `receive`, `link_changed()` or `try_transmit()`. `net::machine` does
  all three.
- **A cable that is out for less than a quarter of a second** goes unnoticed by
  `net::machine`, which looks that often.
- **A device's name in a sentence is what the program gave.** A sentence is for a person
  to read, not for a shell to run.

## Not supported

- Making the device: that needs rights which the program should not have.
- Devices with several queues, or with offloads.
- Another real network card in place of the TAP device.
- Windows and macOS.

## Verification

`desk_board_card_test_netns` (32 cases): the contract of `io::packet_device` on a real TAP
device; each refusal at the start with its sentence; a cable that is out, a device that is
down, deleted, renamed, replaced, taken by another, with and without a receive that waits;
offloads that another program left; news that Linux dropped; a card that ends while
something waits. `desk_board_test_netns` (17 cases): Ctrl-C and `kill`, one press and two,
handlers from before and from meanwhile, two networks after another and beside each other,
a Linux without io_uring, the processor's instructions for AES-GCM. `plant_pot_first_runs`
and `who_speaks_runs` are the guide's sessions with dnsmasq, `plant_pot_hour_runs` its
hour in the office, and `plant_pot_qemu` of `examples/plant-pot` the image. Each runs in a
network namespace of its own. The first programs of `dhcp`, `dhcp6`, `linklocal`, `mdns`
and `net-config` run on this board too, with dnsmasq and Avahi.
`desk_board_troubles_netns`: 25 troubles of the pot's network, its server and its switch,
with times in `tests/README.md`. Mutations: `tests/mutations.json`.

## Benchmarks

`desk_board_bench` makes its devices in a namespace of its own. linux-gcc, AMD Ryzen 9
5950X under WSL2, 2026-12-27, under the lock with a load of 1.9 from other work, median of
5 runs, not pinned:

| One frame of 1514 bytes | Plain system call | The card |
|---|---|---|
| to Linux | 1.01 us | 3.35 us |
| from Linux, with Linux's sending of it | 1.83 us | 2.68 us |

A look at the cable, which each send has in it, takes 2.03 us.
