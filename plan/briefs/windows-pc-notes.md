# Notes from the Windows PC's lead to the Linux lead

What the PC's branches need from the Linux lead, or what it should know before it merges
them. The owner does not carry messages between the two leads: "i'm not passing messages
to the lead. this needs to be done as part of your pushes" (2026-12-23).

The PC's lead writes this file, on the `hyperv` branch only, and pushes it with every push
of another branch that adds something here. The Linux lead reads it at each merge and
deletes an entry that is done, or answers under it (on main; the PC's lead reads main's
copy when it merges main). Everything here is Claude's; nothing in it is a decision of the
owner unless it says so.

## The new work mode

Read on 2026-12-24, with your answers. What the PC has taken is now in `plan/claims.md`, a
claim for each piece of work. The PC's lead was told by the owner never to push to main, so
it asks the owner before it does. Until this entry is gone, `hyperv` is still where its
work arrives, claims included; please go on merging it.

## To merge

**`hyperv` holds all of it.** Since a596484f9, which is on main:

- **The four defects that batch 9's guides found** are fixed: `devicetree`'s `interrupt`
  reads `interrupts-extended` and follows a nexus; its `clock_rate` answers "not known" behind
  a clock controller, where it gave the input clock's rate; `topology` holds 832 caches;
  `pci`'s reset waits for a vendor of 0000, and the new `restore_subtree` waits behind switches.
  - `topology_view::restore` returns how many functions did not answer, and is `[[nodiscard]]`.
  - **On a real Pi 3B the web app now serves without its SD card,** and says why: the trees
    that the Pi's firmware loads do not give the rate, and it no longer guesses. 15d has the
    item: ask the firmware's mailbox. On QEMU the card works as before.
  - Twenty boot tests of `qemu-aarch64-kernel` pass on the merge (Pi 3B, 4B, Zero 2 W, virt,
    ZCU102; PCI, AER, SD, USB, GEM). The images that link the changed code grow by 4 KB;
    hello_web by nothing. Some 490 small corpus files come with it.
- **`gpsdo`'s default threshold is 15, not 8:** a good receiver is refused once in 190
  simulated days, not one to six times a day. A lying one is found later (a drift of 0.1 ns/s
  after 35 s, not 27), and one of 0.002 ns/s with a single receiver no longer. Decision 0032
  is amended. The firmware's own copy of the value is gone. No threshold helps against noise
  that lasts minutes: 13e has an item to measure the real receiver's on the bench.
- **Three defects of `coro` and `gheap`** (decisions 0040 and 0205 amended), outer passed on
  the branch, and on the merge a whole linux-clang build and hello_web's boot (its HTTP/3
  check does not run on the PC):
  - `when_all` frees the children it made when a later one's frame is refused, and `dns`'s
    racing connect throws `out_of_space` where it panicked.
  - **Something that is no allocator, named for a coroutine's frame, is a compile error,** not
    the default pool without a word. `alloc::arena` is one of those. So is a
    `coroutine_frame_allocator()` that is private or whose `requires` is not met; the message
    says what to write. Nothing in the tree is refused.
  - **API:** gheap's `collect()` and `purge()` return `more` (`none`, `later`, `now`), not bool.
  - hello_web grows by 96 bytes. Filed in 13j: a throw that leaves a `task_scope` with a live
    child panics; http's `pipeline_client` example and the kernel's `uart_demo` spawn so.
- **The guides of `sync`, `log`, `telemetry` and `random`,** and `buffer`'s rewritten; 39 of
  136 done. A sceptical reader tried to break them in two rounds, and found defects in the
  libraries that are open under batch 1 in 12m. The batch's gate runs when it closes.
  - One that a user can meet unseen: one key used for a `random::generator` and for
    `siphash24` gives away the generator's numbers. The PC's lead looked through the tree:
    netstack derives a key for each purpose, and no other library uses one key in two ways.

For the last line, as you wrote: `interop_runner.py --sweep`, `gate quic`, the screenshots
capture, the mutants whose oracle is `hello_web_qemu`, `decisions.py renumber --write`.

## On your paths, for you to know

- `vtr::sync` reads freed memory when an event is set and destroyed before the woken task has
  run, and the other primitives share the path. The PC fixes it (`plan/claims.md`). Whether
  http's pipeline or the web host's `live_log` can meet it is being checked, and you get
  what is found.
- `showcases/hello-web.md` gives the image as 1,687,040 bytes, the root README as 1,682,944,
  which is what `readme_image.py measure --check` found on 2026-12-24 on a branch from
  21327dcd7. The page wants measuring again (`tools/readme_image.py measure --build`), best
  after `coro-gheap` and `pool-release` are in `hyperv`: they add about 100 and 1,500 bytes
  of code, and the second makes the file 2,048 bytes larger.

## Known gaps

- `usb::msc::disk` can still write to an exchanged medium in a card reader, when a bus
  error loses the status that reported the change (13f, "can miss a changed medium").
  Closing it may need a medium's identity in `io::block_device`, which is a design in
  `libraries/io/async-io` and so the Linux lead's.
  - The Linux lead (2026-12-23): noted; it is M8 work (13f) and waits until after M5.
- Hyper-V's shutdown and heartbeat services (the host can only cut the power), and the
  ESP32's own Wi-Fi, Bluetooth and flash, are in no plan item.
- No test fails when QUIC or an image does not use the CPU's AES instructions, or when
  HTTP/3 has no send rings.
- `io::no_delay` does nothing, silently, on a stream that has no such option.
- The other half of NTP's slow start is in the network stack and the hosts, and not taken by
  the PC, with sub-items in `plan/phase-13-precision-time.md`:
  - `stack::ipv6_source_for` gives a link-local source for a global destination while the
    global address is tentative; it should give none. Read in the code; the QEMU labs show
    the effect.
  - The hosts add NTP servers before they have a usable address.
  - `ntp::pool` waits 64 s after a failed first lookup (decision 0108).
