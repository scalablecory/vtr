# 0271: A device's program on a computer with Linux

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-27
- Phase: 12m (the item of `net-config`)
- Governs: `hal/linux/desk-board/`, `libraries/net/net-config/`,
  `libraries/net/net-config-testing/`, `hal/hyperv-board/`, `examples/plant-pot/`

## Context

Somebody writes the program of a device that has a network and no operating system: a
fridge, a lamp, a door. The device does not exist yet, or it is one of a kind and lies in
a wall. They want to run the program on their own Linux computer, on a real network with a
real DHCP server and a cable to pull, and take it to the device with one line changed.
Decision 0261 item 1 has the layer for it (`net::machine`), and 0269 a board for Hyper-V.

Linux has the parts: a TAP device is a network card whose cable ends in a program. Five
examples of the tree had put these parts together by hand, 564 lines, and each had learned
something else: that Linux makes a device that does not exist, and takes it away with the
program; that it takes frames while the cable is out; that a deleted device ends the
program's reads for good.

The owner (2026-12-26): each layer knows its user, and each is beautiful for that user.
The rest of this record is Claude's reading.

## The program

```cpp
desk::board board("tap0");  // on the device: pc_board<e1000::e1000e_chip> board;
net::machine net(board, {.hostname = "plant"});
net::run(net, [&](auto& on) { return tell_how_dry(on, board.off()); });
```

With a network stack of its own, without the board:

```cpp
desk::network_card card(ring, "tap0");
```

## Decision

1. **The name says where the program runs**, not what Linux calls the part: `desk-board`,
   `vtr::desk`. Somebody who starts has not heard of TAP; what it is, is told in the guide
   at the command that makes one.
2. **The card opens a device that is there and is up, or says what is wrong and the
   command that cures it**: missing, down, taken (by which program), not allowed, not a
   TAP device. It never makes one. The alternative, to make a missing one, needs the
   rights of root for the program, and gives a device without a network behind it, which
   goes with the program: every second run would find other rules.
3. **After the start, nothing ends the card but its destructor.** A device that is down or
   deleted is a cable that is out. A receive waits, a frame that is sent is lost and
   counted, and when there is a device of that name again, both go on. `ready()` is always
   true. The alternative, an error for the program, would have each program write the same
   wait.
4. **The card reads into a buffer of its own and copies.** Linux may fill a buffer that a
   read has until the read has ended, and that is a later turn of the ring. With the
   caller's buffer the card's destructor would have to turn the ring until then, and so
   resume, in a destructor, whoever else has something ready there. With its own buffer it
   waits for nothing: the ring frees the buffer when Linux is done. It costs one copy for
   each frame, which a desk does not notice. A frame is sent by `write`, which a TAP
   device ends at once, so no buffer is lent there either.
5. **The coroutine beside the program is suspended whenever the program runs.** It
   resumes a receive by symmetric transfer, as its last act, so the program may destroy
   the card in the code that a frame resumed.
6. **What Linux tells is a reason to look, never a state.** The card listens to Linux's
   news of its devices (rtnetlink) only while a receive waits and there is no device, and
   looks anew after any message. News is dropped only while older news waits to be read,
   so there is a look after each drop. `link_changed()` and a send look too, so a trouble
   that ends without news (a program that has a descriptor again, a right that was given)
   ends at the next look, a quarter of a second later in `net::machine`. Each trouble is
   told once.
7. **A change between two looks is not lost** when it was a device deleted and made again:
   `link_changed()` tells that its cable was out first. A cable that was out and in again
   between two looks is not told: Linux keeps no count of it.
8. **The card tells, and the board prints.** The card gives its sentences to a function,
   and nothing without one. The board's prints on stderr, or where `board_options` says.
9. **The board keeps the card**, and gives `net::machine` a handle. So trouble with the
   device is thrown at the line that names it, and a second network on the board has the
   device at once.
10. **Ctrl-C is the device's switch**, as a class of its own, `desk::ctrl_c`: `board` has
    one and `plain_board` does not. The signals are the process's, so it is said at the
    head of the guide, and what was there before is back when the last one goes. The
    second press ends a program that does not end. The handler writes to an eventfd, and
    the token is requested in a turn of the ring: no poll, and a sleeping program wakes.
    The alternative, an option of one class, would leave the code of the handler in a
    program that has its own. `system_network::ctrl_c` of `net-linux` is the same for a
    program on the system's sockets, as an operation to wait for; a board gives a token,
    which `net::run`'s programs take as it is, and does not link `net-linux`.
11. **`off()` is what a device's program may ask of any board, and `net::board` does not
    require it.** The concept says what `net::machine` needs, and it needs no switch. A
    program that ends by itself, as the fridge's report does, runs on a board without one,
    and a requirement would have each such board write an `off()` that nobody asks for.
    What is lost: a board without it is refused at the line that calls `off()` and not
    where the board is made. So the concept's comment says it, every board of the tree has
    it, and the guide's pot is compiled for each: the desk, a PC, Hyper-V, the office.
    - On a PC the token is empty: the switch cuts the power, and no program hears of it.
    - On Hyper-V it is "Shut Down". The board listens from the first `off()` on, so a
      program that waits for the wish by itself, or for none, has a null pointer and a
      branch at the board's end. The alternative without those, two classes as
      `desk::board` and `plain_board`, was not taken: whoever took the plain one would
      have an `off()` that is never requested, and an address that is not given back, to
      save some 25 bytes. The host's wish may be to start again, which a token cannot say:
      the image asks `wants_restart()` before the board ends.
    - In the simulated office a test switches it off, `office_board::switch_off()`.

### The `EIO` of `uring::tap_device`

`uring::tap_device` treats the `EIO` of a device that is down as one that is gone, and
does not send again. The card does not use it: because of item 4 it has a descriptor of
its own. Nothing here has to change when that is repaired.

## Not done

- A cable that is out and in again within a quarter of a second goes unnoticed by
  `net::machine`, which looks four times a second (item 7).
- Two cards on one device, one after the other, need a turn of the ring in between, or the
  second is told that the device is taken.
- macOS and Windows have no TAP device of this kind. On Windows, `net-windows` runs the
  program on the system's sockets, and a virtual machine with `hyperv-board` on its own
  network stack.

## Evidence

`desk_board_card_test` and `desk_board_test` run in a network namespace with a real TAP
device. What Linux does was measured there on 6.18: after `down` and `up` a descriptor
goes on; after a deletion its reads and writes give `EBADFD`; whoever lets a device go is
told as a change of it, also when its cable was out; and a device keeps the offloads that
an earlier program turned on, so the card turns them off when it opens one.

`hal/linux/desk-board/tests/README.md` has 30 troubles of a whole device with their times,
and `examples/plant-pot` boots the guide's program on a PC in QEMU, with the device's part
unchanged and another line for the board in `main`. `hyperv_board_off_test` switches a
device off by "Shut Down" on the simulated host and sees its address come back;
`plant_pot_hyperv_qemu` boots the pot on QEMU's Hyper-V bus, which has no adapter and no
such wish. On a real Hyper-V `off()` has not been tried.
