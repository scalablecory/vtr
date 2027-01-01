# Phase 13g: KVM and Hyper-V

vtr's images on the two hypervisors people run them on: every core, disks, a console, long
runs, and speed beside a Linux server on the same machine. Windows as a host is
[phase 22](phase-22-windows.md), what clouds need [phase 28](phase-28-clouds-emulated.md).

**Reached when** hello-web's image runs on KVM and on Hyper-V with every part below tested
there, on up to the 8 processors that the Hyper-V runner may use; an hour's run on each is
clean; and its numbers stand beside Linux and Windows in the benchmark suite. "The owner's
part" holds up none of it.

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Order: the Hyper-V code on a development machine (QEMU/KVM, the simulated host), then a
Windows machine, which needs it.

## Items

### What M8 asks for beyond the parts (Claude, 2026-12-28)

- [ ] On Hyper-V, hello-web serves on every processor that the runner gives it, up to 8.
      NetVSC and StorVSC have run there on one core only.
- [ ] An hour under load on KVM, and one on Hyper-V: no crash, no memory that grows, no
      dropped log records left unexplained.
- [ ] The numbers on both, beside Linux and Windows on the same machine, from phase 12r's
      suite, with a reason for each row that vtr loses.
- [ ] One image test of the network on QEMU's `pc` with more than 3 GiB, so that the
      drivers' buffers lie in RAM from 3 to 4 GiB there too (from the 12r many
      connections self-review, 2026-12-30).

### Hyper-V, ahead of the real host

*2 done: [in full](done/phase-13g-virtual-machines.md).*

Everything about Hyper-V that a development machine can build and test is here, so a
Windows machine (the next section) only verifies it. The pinned QEMU
(11.1.4, decision 0049; 13h's Q1 makes it the one every test uses) with KVM provides:
- Hyper-V's enlightenments, through the `hv-*` CPU properties: the hypercall page, VP
  index, the reference TSC page, SynIC and synthetic timers;
- a VMBus (`vmbus-bridge`) whose one device is `hv-balloon`.

QEMU has no NetVSC or StorVSC, so those are tested against a simulated VMBus host, the
way the Raspberry Pi devices QEMU lacks are tested against register models.

- [x] VMBus (decision 0201, hal/hyperv): (done: plan/done/phase-13g-virtual-machines.md)
  - [ ] Hosts that are late or silent have run against the simulated host only, which was
        written from the same notes as the driver. This PC cannot show it: its host answers
        within milliseconds, and nothing in the runner makes it stop.
- [x] NetVSC with RNDIS, as a packet device, passing the packet-device contract suite against the... (done: plan/done/phase-13g-virtual-machines.md)
  - [ ] An object from ccache names the source files of the worktree that compiled it: the
        presets set `hash_dir=false` and nothing maps the source root. A test that matches a
        path in a trace then fails in another worktree (`coro_exceptions_detached_qemu`,
        2026-12-23; it passed once its object was compiled with `CCACHE_DISABLE=1`). The
        presets need `-ffile-prefix-map` for the source root; what reads the paths
        (`symbolize.py`, the images' name tables) must then expect them mapped.
- [ ] StorVSC as a `block_device`, passing the block contract suite against the
      simulated host. Fuzzed likewise.
  - [x] The driver (decision 0203, hal/hyperv's storvsc.hpp): (done: plan/done/phase-13g-virtual-machines.md)
  - [x] Eight rules that no guest we read has are reviewed and accepted by the PC's lead
        (decision 0203, a to h).
  - [ ] A lease does not always come back with a failure, where the block contract says
        that it does (decision 0203, i). The lead raises it with the owner, as the
        contract is async-io's.
  - [x] On a Hyper-V host (Windows build 26300, 2026-12-22; decision 0203, "On a real host"): (done: plan/done/phase-13g-virtual-machines.md)
  - [x] A disk that grows while it is attached is noticed at its next command (2026-12-23, on the real... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] The devices demo writes to an added disk only if its first MiB and its last 64 KiB were read... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] Its benchmarks (`hyperv_storvsc_bench`) have their first numbers in
        `hal/hyperv/README.md` ("Benchmarks"), taken in a quiet window on 2026-12-22.
- [ ] The image: a Generation 2 (UEFI) VM boots the existing x86-64 UEFI image, with
      the ESP wrapped in a GPT, from a VHDX disk. A VHDX writer goes in the image
      tooling, checked by `qemu-img check` and by booting the converted image on QEMU.
      Secure Boot (the Gen2 default) refuses the unsigned image. The bring-up procedure
      turns it off, and a decision on signing is recorded.
  - [x] The writer (`tools/image-builder/mkvhdx.py`, decision 0204), a boot from its file
        on a SCSI disk (`hyperv_vhdx_qemu`), and the steps on Hyper-V
        (`platforms/x86_64-uefi/README.md`).
  - [ ] A Hyper-V host has booted the file (Windows build 26300, 2026-12-22), in a VM that a
        script made. The README's steps by hand have not been followed there: they need a
        person at Hyper-V's own tools, and here only the runner's script may use them.
  - [x] The image stays unsigned until it has to run where Secure Boot cannot be turned off (decision... (done: plan/done/phase-13g-virtual-machines.md)
- [ ] A `hyperv-x86_64` composition of the M1 application:
  - [x] on QEMU/KVM with the enlightenments and VMBus, as far as QEMU models them, its
        network virtio-net's (`m1_hyperv`, `m1_hyperv_shipped` from a VHDX,
        `m1_hyperv_no_bus`, and four boots refused by name);
  - [x] its simulated twin, with NetVSC over the simulated host, in ctest with fixed seeds
        and link faults (`m1_sim_hyperv`, and `m1_sim_hyperv_host` for what a host does to
        the devices);
  - [x] its footprint gate (`hyperv_x86_64_footprint`).
  - [x] On a real Hyper-V (Windows build 26300, 2026-12-22) it serves over NetVSC, keeps its
        connections through a disconnected switch and a suspended VM, and reset itself
        after an adapter was replaced (decision 0207; it no longer has to).
  - [x] Also there: an adapter that comes back with its own address costs no connection, the
        boot after the image's own reset serves, and with two cores it serves on one
        (`platforms/hyperv-x86_64/tests/README.md`).
  - [x] An adapter replaced by another is served on with a lease of its own, no reset (2026-12-23... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] A lease that ends by a NAK or by its time ends the stack's IPv4 connections at once, with an... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] The twin runs what the image does from an end of the adapter to the reset (the cause, the... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] The first numbers of `hyperv_guest_bench`, on QEMU and on Hyper-V, from a quiet
        window (`platforms/hyperv-x86_64/README.md`, "Benchmarks", 2026-12-22).
- [ ] hello-web on Hyper-V. The owner's direction (2026-12-22): "hello-web needs to support
      Hyper-V to the same degree it supports KVM/QEMU. this means display log."
  - [x] The firmware's framebuffer on a Generation 2 VM (Windows build 26300): (done: plan/done/phase-13g-virtual-machines.md)
  - [x] One image of an unchanged hello.cpp, hello_web_hyperv, that takes its clock, timer, interrupts... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] The time before NTP's, from Hyper-V's time synchronization service, read once at boot (decision... (done: plan/done/phase-13g-virtual-machines.md)
  - [x] The real host: (done: plan/done/phase-13g-virtual-machines.md)
    - [ ] After an image is cut off and boots again with other addresses, Windows can lead
          `vtr.local` to the dead ones, for 28 s in one try (2026-12-23,
          `platforms/hyperv-x86_64/tests/README.md`). Not known: whether Windows ignores the
          cache-flush bit of the new announcement, or does not get the announcement. A
          capture on the switch would tell.
  - [x] The runner's `screenshot` keeps Hyper-V's picture, and `hv_run.py` makes a PNG file of
        it: the whole length in four bytes, then the pixels (`tools/hyperv/README.md`).
- From phase 12g, netvsc's idle waits timed:
  - [ ] netvsc's loop times its idle waits too, but no QEMU test runs it (QEMU offers
        no network adapter on its VMBus): its mutation entry is an expected
        survivor in `platforms/hyperv-x86_64/tests/mutations.json`.

### Every core of an image, beyond the benchmark (from phase 12r, 2026-12-30)

- [ ] What `ferry` was not asked on a real Hyper-V: "Shut Down", which the runner can't ask
      for; a flood; thousands of connections.
- [ ] A queue for each core with virtio, so that core 0 hands nothing on. With it,
      `core_address` and the ports of `crew.hpp` go to headers of their own.
- [ ] `h3_fetch.py`, `http3_first.py` and `next_bus.py` find curl by one function, which
      looks in `~/.local/opt/vtr-bench` too: they skip HTTP/3 on the PC without `VTR_CURL_H3`.
- [ ] A neighbor's mDNS answer to this machine alone reaches one of the cores with port
      5353, so a browser on another finds it a second later.
- [ ] `pc_board` does not say what the processor has for AES-GCM, so its HTTPS is slow.
- [ ] Subchannels in `hal/hyperv`, a channel for each core (decision 0292), tried on the
      simulated host, then on the real one.
  - [x] Step 1: a probe image and core 0's cycles on the real host. One channel is full
        at some 102,000 requests a second, two carry 1.7 to 1.8 times that.
  - [x] An interrupt to another core goes through Hyper-V's MSRs where it recommends them:
        some 40 % fewer cycles each, two runs by turns.
  - [ ] Why such an interrupt still takes 27,000 cycles, when a signal to the host takes
        5,000 to 12,000.
  - [x] Step 2: a card's hash and table in `netstack` (`receive_spread`).
  - [x] Step 3: `netvsc` in two parts, the adapter and `netvsc_lane`, a move.
  - [x] Step 4: the simulated host with several channels, and a guest by hand that shows
        each of its faults.
  - [x] The bus closes an adapter's first channel after its further ones, though all are
        given up at one moment.
  - [x] Step 5: the driver with several lanes on it, from the table of [each wait against
        each failure](adhoc/phase-13g-details.md): `netvsc_lanes` and `netvsc_further`,
        read by a fresh reader. On the simulated host, where one thread plays all cores.
  - [x] That driver on the real Hyper-V: 4 processors with a channel each (decision 0292,
        "Evidence").
  - [x] That driver with a real thread for each core, under ThreadSanitizer
        (`hyperv_netvsc_lanes_threads_test`).
  - [ ] Step 6: a lane for each core in `net-config`, and ports for what a core opens.
        Both are written and work on the simulated host. Left:
    - [x] A first run on the real Hyper-V, 2 and 4 processors: the fullest core within
          1.15 of the mean (2026-12-31).
    - [x] One quiet run on 2, 4 and 8 processors (2026-12-31, decision 0292, "Evidence").
          With `cached-queries` and 128 connections on 4 and 8, all ways but HTTP/3 are
          within the goal.
    - [ ] The number that decides as 0292 asks for it: 512 connections, `me` and `browse`
          too. That run had 128 and `cached-queries` alone.
    - [x] HTTP/3 is within the goal on 8 processors with 1,024 connections: the fullest
          core 1.22, 1.17 and 1.18 of the mean (2026-12-31). With 128 it was 1.46, 1.28
          and 1.26, and chance alone gives 1.37 on average there.
    - [x] TCP is within the goal with the repaired key (2026-12-31): by HTTPS and h2c with
          128 connections the fullest core has 1.02 to 1.07 of the mean by connections, on
          4 and on 8, and 1.04 to 1.18 by time. Before that it was 1.47 at 50 % in one run
          of two. The key was suspected; no run has shown that it was the cause.
      - [x] A drawn key spreads ports in a row evenly from any port on (2026-12-31): of
            128 connections the fullest of 8 cores has 1.06 of the mean at worst.
      - [x] A result has how many connections each core had at the run's second look, what
            it did between the two looks, and the run's first and last port
            (2026-12-31), on Hyper-V too.
      - [x] By HTTP/1.1, HTTPS too, the shop ends no connection for the number of its
            requests (2026-12-31; it was after 1,000, and the client's next port need not be
            in a row). 100,000 requests on one connection: the server's memory stays the
            same, and the time for a request does not grow (31.6 to 32.3 us, by TLS 34.6 to
            37.6 us, a new number for each 10,000).
        - [ ] What the closed connections did to the numbers of HTTPS before is not known.
    - [x] Why a request takes 18 to 23 % more processor time on 8 processors than on 4, at
          50 %, by h2c and HTTPS: looked for and left there (2026-12-31). As a program of
          Windows, without Hyper-V, it takes 31 to 34 % more. The processor's halves, the
          place of the load tool, the number of cores and two threads on one core each
          cost something (0292, "Nor does it take Hyper-V"). Which lines of memory it is,
          no run has shown. It is not the lock around the rows of `cached-queries`: `json`
          by HTTPS becomes dearer by as much. Nor is it the computer's clock: 4.39 and
          4.37 GHz. Nor is it more work: passes, sleeps, interrupts, frames, signals and
          all that stops the machine are as many for a request on 8 as on 4, or fewer
          (0292, "Evidence"). By reading, no word is written by all cores for a request.
      - [ ] Core 0 reads three words of each further lane in every pass, and they lie
            beside what that lane's core writes for its frames (0292, "Which words do
            several cores write"). A cache line of their own would end that. What it costs
            is not measured.
    - [x] The suite's page has how evenly a machine's cores computed, with the range by
          chance for HTTP/3, and a trial may ask for other connections, rows or `json`
          (2026-12-31).
      - [ ] The page has the range for HTTP/3 alone, and TCP can be as uneven. That
            Windows gives ports in order is what a comment in
            `hal/windows/iocp/src/net.cpp` says, and was not measured.
    - [x] Its hand-over between cores with real threads under ThreadSanitizer
          (`hyperv_board_threads_test`), and what a fresh reader found repaired.
    - [x] The real host spreads a group's datagrams over the further channels too: 8 came
          on them in one run (2026-12-31).
    - [ ] A core without a channel sends through core 0, not through another core's
          channel (decision 0292, item 6). The real host gave each core its own.
    - [x] The first core tells the others whether each sends on its lane, before they hear
          that the cable is in.
    - [x] The adapter and its lanes live as long as the board, and each run of the cores
          joins them anew.
    - [x] The thread test covers the pairs that one thread can't show: attach and
          `end_lanes`, a failure and the first core's look, a rescind and the detach,
          "returned" and a new start, `join` and a start that waits.
    - [x] The first core's loop goes on asking `ex.has_ready()` before it sleeps: what a
          poll of the adapter wakes is ready then. A line at that place says so.
  - [x] Closed without the change: step 8, the signal once a pass with decision 0293's
        levels (the lead, 2026-12-31). Its gate failed. A frame takes 0.78 signals at a
        quiet load, each from a pass of its own, and 0.19 at a busy one (0292, "What stops
        the machine"). An answer of 12 frames takes 2.1 and 0.8. A burst whose frames each
        signal would open it again.
  - [ ] An answer of 12 frames by HTTPS writes a register once more than it ends
        interrupts, and gets half an interrupt that is not the bus's; an answer of one
        frame does neither. The timer is suspected. For which deadline?
  - [x] Step 9: the host interrupts a core for the network's packets only when it is about
        to sleep, on both boards, in hello-web's image and in the web application's
        (2026-12-31). On the simulated host and in QEMU, which has no NetVSC, and on the
        real one.
    - [x] On the real Hyper-V the interrupts are now as many as the sleeps, and a request
          takes 4 to 9 % less processor time, in one run of each side (2026-12-31; 0292,
          "Step 9 on the same host"). P50 of one connection by HTTP/3: 426 us before, 432
          after, no difference shown in 6 starts of each.
      - [ ] It saves more than the intercepts that went away explain: 1.23, 1.02 and 1.64
            us for a request by HTTPS on 4 processors, where at most 0.55, 0.74 and 0.70
            were reckoned. More rounds by turns would say first whether the excess is
            real.
  - [ ] Proposed, step 10: an interrupt ends without an intercept (EOI assist). 0.43, 0.18
        and 0.05 us beside step 9, so not worth its code now that step 9 is there.

### On the owner's Windows machine (from phase 15)

*1 done: [in full](done/phase-13g-virtual-machines.md).*

The Hyper-V bring-up and the Windows VM runs. Like the hardware phases, they write no new
drivers or features; what the machine shows is fixed with a test that fails without the fix.

### From phase 12m and the clouds

- From phase 24, Batches 13a to 13c, the Linux, Windows, firmware and hypervisor backends
  (from phase 12m):
  - [x] hyperv (guide): (done: plan/done/phase-13g-virtual-machines.md)
        - [x] A real Hyper-V has run machine and kept_adapter: (done: plan/done/phase-13g-virtual-machines.md)
              - [ ] `shutdown_requested` has not run there: the runner of the Windows PC
                    has no polite stop, and the owner decides about a change to it. To
                    look at: a stop and a restart that Hyper-V asks for, whether the wish
                    comes again on a channel that was opened anew, and what Hyper-V shows
                    when a yes is not kept.
              - [ ] Whether the host sends out memory that it gave back: that needs a
                    capture on the host after a stop under heavy sending.
              - [ ] How long after a withdrawal the host still writes to an adapter's
                    memory. `rescind_linger` (1 s) assumes that it has stopped by then; a
                    simulated device that takes up to 3 s wrote to pages given back in 88
                    of 1,500 random machines. To measure: when the pages last change,
                    under heavy receiving, with the adapter taken away.
              - [ ] A second start of the guide's diary, which tells the time before.
        - [x] Addresses, names and sockets in one object: (done: plan/done/phase-13g-virtual-machines.md)
              - [x] A real Hyper-V has run clipboard_uefi (2026-12-27, Windows build 26300, "Default Switch", 170 s): (done: plan/done/phase-13g-virtual-machines.md)
                    - [ ] Not tried there: "Shut Down" (the runner has no polite stop),
                          `clip.local` looked up from Windows, two clients at once.
              - [ ] `int clipboard_machine(hv::board::print_line print, void (*restart)()) try {`
                    breaks 1: every image prints its failure and restarts by lines of its
                    own. Wanted: a platform that prints what `app_main` throws, and restarts
                    when it asks for it (`platforms/`, the Linux lead's).
                    - [x] hv::run_machine("clip", program) was wanted here, and is not built (2026-12-27; decision 0269... (done: plan/done/phase-13g-virtual-machines.md)
              - [ ] `web::result<web::no_content_t, ...>` does not compile, so the
                    clipboard's handler returns a bare `web::status`.
              - [ ] A host that falls silent in the middle of one network's life: the
                    program waits, and only the next `net::machine` joins the bus again.
              - [ ] Names that a router ends otherwise (`clip.fritz.box`) get a 421, and
                    `web::called` is the program's to say, not the person's at home.
        - [ ] hello-web's adapter has a recovery of its own beside `kept_adapter`
              (`platforms/web-host/hyperv/include/vtr/web_host/hyperv_adapter.hpp`, 274
              lines, with the pause, the memory and the restart that `kept_adapter` has
              too). What it has besides, its lines on the console and its counters, would
              stay. The file is the Linux lead's.
        - [ ] The other integration services: the heartbeat, by which Hyper-V shows that
              the machine is well, key-value pairs and backup.
  - [x] virtio (guide): (done: plan/done/phase-13g-virtual-machines.md)
        - [ ] The storage demo (`examples/storage-demo/uefi.cpp`) and the web host write
              the search for the device's numbers and the start by hand: they could use
              `virtio::disk`, `is_disk` and `is_card`. The web host's file
              (`platforms/web-host/uefi/include/vtr/web_host/virtio_nic.hpp`) is the Linux
              lead's.
        - [ ] A disk that grows while the machine runs: the interrupt for it arrives
              already, and the new size is read at the next start only.
        - [ ] `static card_type card(m.pc, m.loop, buffers); // 32 KB, too large for most`
              breaks 1: nearly all of the object is the lists of the buffers that are in
              the card. Wanted: they lie beside the rings, in memory from the page heap.
        - [ ] A board for a virtual machine, so that an address, names and sockets are
              `net::machine net(board);` in place of the guide's four coroutines.
              `virtio::card` has what the concept `machine_card` asks for
              (`net_config/machine.hpp`); the board needs a component above `virtio` and
              `net-config`.
- From phase 25, Measurements that need no board (from phase 13k):
  - [ ] Text is drawn on the framebuffer pixel by pixel (WR-A6, S; from the
    whole-repository review, placed by the lead 2026-12-23): four nested loops, one store
    a pixel (`libraries/media/text-grid/src/paint.cpp`). It matters on a VM's slow
    framebuffer when the on-screen log scrolls. First measure one full screen's redraw on
    QEMU; change the drawing (a row of a glyph at a time) only if that number asks for it.
- From phase 28, On QEMU, ahead of the real instances (from phase 14):
  - [ ] virtio-console: an out-of-band channel on VMs that is not the UART, because
        debugging the network must not need the network (GAP-18).
  - [ ] MicroVM targets on QEMU's `microvm` machine: the virtio-mmio transport, direct
        kernel boot (PVH on x86-64; the arm64 Image path already exists), and vsock as the
        channel to the host. Together these are what a Firecracker or Cloud Hypervisor
        guest needs (GAP-20).
        - [ ] Measure the x86-64 image's boot to its first HTTP response with PVH direct
              boot against OVMF. OVMF took 4 to 6 s of the 10 to 12 s measured at load 15
              to 18 (`research/web-minimal-api.md`, section 2). If PVH wins, it becomes
              the default for 12d's run command and the hello-world image.

## The owner's part

What waits for the owner, for another host or for a changed runner. It holds up nothing:
the row on a page says "not measured".

- From phase 13g, NetVSC with RNDIS, as a packet device, passing the packet-device
  contract suite against the simulated host (link faults included):
  - [ ] Tagged frames and a larger MTU have not been seen on a real host. This PC cannot
        show it: the port can be made a trunk (`tools/hyperv`), but nothing on the Default
        Switch sends a tag, and its adapter says an MTU of 1500.
- From phase 13g, StorVSC as a block_device, passing the block contract suite against the
  simulated host:
  - [ ] Not seen on a real host: whether a live migration reports a reset, which would
        fail the next flush though nothing was lost; a host that refuses the flush of a
        disk without a cache, as every flush would fail there (both disks seen report a
        cache); whether a command that the host itself reports as timed out (adapter
        status 0x09, 0x0b) is over, as the driver assumes; and what a disk says that was
        swapped, as only 28/00 and 3F/03 are taken for another disk. That host refuses to
        swap an attached disk's file, and to attach a read-only one (2026-12-22). This PC
        cannot show the rest: it has no second host to migrate to, and its disks have a
        cache and do not time out.
- From phase 13g, A hyperv-x86_64 composition of the M1 application:
  - [ ] Not seen on a real host: a channel that the host keeps, and a host that falls
        silent. Neither can be provoked there; the twin has them.
- From phase 13g, Hyper-V, on the owner's Windows machine:
  - [ ] Not seen: the README's steps at Hyper-V's own tools
        (`platforms/x86_64-uefi/README.md`, "On Hyper-V"). Needs a person there.
  - [ ] Not seen: a host that answers late or not at all, or keeps a channel. Needs a
        host that can be made to; nothing in the runner does it, and no change to the
        runner is known that would. The simulated host has them.
  - [ ] Not seen: a tagged frame, and an MTU over 1500. Needs a change to the runner: a
        second machine on the switch that sends tags, and a switch with a larger MTU.
  - [ ] Not seen: what a live migration tells the disk driver. Needs a second host.
  - [ ] Not seen: a disk without a cache, and a command that the host itself reports as
        timed out. Needs other hardware (such a disk, and one that stalls), and a change
        to the runner to attach it.
  - [ ] Not seen: a disk swapped in place, and a write-protected one. Hyper-V refused
        both from the runner (`swap-disk`, `add-read-only-disk`). Needs a host that
        allows them, or another way to do it, and then a change to the runner.
