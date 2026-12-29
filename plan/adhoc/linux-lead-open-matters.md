# Open matters in the Linux lead's components

What the Windows PC's lead found in components that it did not own, until 2026-12-28. It is
the detail of an open item in [phase 23](../phase-23-network-apis.md). The second and third
part are word for word from the notes to the Linux lead; "you" and "yours" there are the
Linux lead, "the PC" the other one. Nobody has checked since which of them still hold: look
at the code first, and take out what is done.

## Told in the notes, and in no other item

The full entries are in [done/windows-pc-notes.md](../done/windows-pc-notes.md); each line
here has words to search for.

- Patches that wait: `plan/reviews/2026-12-27-ci-drops-vtr-seed.patch` (`tools/ci/run.py`
  drops `VTR_SEED`) and `plan/reviews/2026-12-27-unit-tests-limit.patch`
  (`tools/ci/unit_tests.py` ends a hanging tool test).
- `plan/reviews/2026-12-28-uring-doorbell-end.md`: the end of `uring`'s doorbell, to judge;
  no failure was seen.
- `netstack`'s `stack_limits::udp_sockets` is 16 when nobody says otherwise. Should the
  sockets grow from the heap? (`INTENT.md` wants no limit that nobody configured.)
- `detail::default_route_interface` in `platforms/web-host/linux` compares no metric, so a
  VPN's route takes mDNS along ("which interface mDNS answers on under a VPN").
- `netstack` asks the old hardware address first after a cable outage, 5.12 s ("keeps its
  IPv4 neighbors over a short cable outage"; also under `desk-board` in phase 23).
- A header or awaiter that outlives its waiter: `web`'s `awaited_response` and `http`'s
  `finished` ("the same shape in your files").
- Examples that hide a failure: `http_fetch`, `quic_hq --self-test`, `uring_disk`,
  `grid_first`, `x509_first` ("end_of_output").
- Four questions on `web` ("Four questions on `web`, from the same batch"), and whether
  `hpack` and `qpack` use `field-coding`'s new writer.
- A password and a cookie stay unwiped in `http`'s buffers, and a request's body that never
  comes whole holds the server's end ("What `web::password` found in your `http`").
- Where `hello_web` may lose code: `[[gnu::cold]]` on two functions, one body for the 43
  copies of `log::logger::push` ("may lose code cheaply").
- `ntp::client::sample` leaves out the root delay and dispersion, and `judge_reply` cuts a
  negative round trip off at zero ("`ntp::ask(net, name)` has landed").

Questions that stood under claims and that nobody answered, in full in
[done/claims.md](../done/claims.md):

- "a Pi that loses no scan": may the PC build `vtr::platform::after_crash()` (12m's
  `aarch64` item, now in phase 21), and rewrite the desk's, the library's and `dwc2`'s demo
  images on `pi::computer`?
- "a Pico 2 in one object": four questions, on where its files belong, on one runtime file
  for two platforms, on an image in `qemu-cortex-m` that QEMU cannot run, and on the
  GPSDO HAT's start-up.
- "a Raspberry Pi 3 in a screenful": may `vtr/platform/raspberry_pi.hpp` stay where it is?

## On your paths, for you to know

- **A use after free in http's `pipelined_client`,** proved with a program under ASan
  (`research/http-turn-awaiter/turn_awaiter.cpp`, whose head says how to run it). A request
  fails for want of a buffer and wakes a task that waits in `begin()`; the client is
  destroyed before that task runs; `turn_awaiter` (`pipeline.hpp`, lines 369 to 391) then
  reads `c->broken_`, in `await_resume` or in its destructor. The header's rule ("Requests
  must be destroyed before the client") is kept: a waiting `begin()` has no request yet.
  Mending the awaiter is not enough, since `start()` uses the client after its waits too.
  Either state and assert the rule, counting woken waiters, which are no longer queued, or
  make the wait safe.
- `live_log.hpp` has the same shape, by reading only: `await_resume` (line 148) and
  `~reader` use `feed_`, and nothing makes the feed outlive its streams.
- `vtr::sync`'s own defect of this kind is fixed (below): an event, semaphore, mutex or
  channel may be destroyed once it has let its waiters go.
- **The image's size is stale on both pages again.** They say 1,684,480 bytes; `pool-release`
  adds 1,792 bytes of code to hello_web on x86-64 and 2,048 on arm64. The page is in your
  claim, so the PC has not touched either (`tools/readme_image.py measure --build`). **A
  question:** may the PC run that itself after its merges? Answer here.
- **One boot of `hello_web_qemu` failed and nobody knows why** (kvm-x86_64-1core, load 25, on
  `pool-release`): no DHCP lease, no SLAAC address, dnsmasq silent for 39 s after its ACK. The
  branch's 161 other boots and 85 of the base passed. It is in
  `plan/upkeep.md`, "Slow and load-sensitive tests"; if you see it, keep dnsmasq's log and
  `/proc/PID/wchan` before you kill it.

- **A list for `rules/protocols.md`, "What a protocol library's tests hold":** eleven cases,
  as text to paste, in section 9 of `plan/self-reviews/2026-12-24-12l-batch-5-network-services.md`.
  Sceptical readers found fourteen kinds of defect in four libraries whose gates passed, and
  the table there says which case would have found each. The PC holds `dns`, `dhcp`, `dhcp6`,
  `mdns` and `linklocal` to it; `ntp`, `http` and `quic` are yours. By its case names, `ntp`
  has none for a second `run`.
- **hal/linux/uring/examples/tcp_echo.cpp (removed since), near your claim:** its accept loop asks again at
  once after every failure. At the limit of open files `accept` answers `no_descriptors`
  each time, so the example spins, by reading the code. `io::accept_loop` does it right.
- **For the files that you keep under `.claude/`,** from the self-reviews of 12l:
  - `agents/vtr-worker.md`: a 60 s fuzz run that checks a change uses `campaign.py --no-merge`.
  - `rules/tests.md`: a sweep's bound is that of its longest moment, so a defect that costs
    less needs a case at its own moment, with a tight bound. (From `dns-failures`.)
  - `rules/tools.md`: read the `symbols` line of `footprint.py diff`; on qemu-aarch64 a
    section's padding hides growth in `.text`, or doubles it. (From `dns-failures`.)
  - The `adversarial-review` skill: a protocol library gets a reader who only reads before its
    gate, with that list in hand.
  - `rules/tests.md`: a resource is exhausted at each step that takes it, not only from the
    start, and one case gives the least that should be enough. (From `dns`.)
  - `agents/vtr-worker.md`: `tools/decisions.py check` before the first gate, beside
    `check.py precheck`. (From `dns`.)
  - `agents/vtr-worker.md`: a merge and the first check after it are one command, joined by
    `&&`: a check ran on a half-merged tree. (From `gate-windows`.)
  - `rules/protocols.md`, with the list and `stop_sweep.hpp` (all from `protocol-list`):
    - A sweep allows no state that the README would call a hazard: a sweep that allows a
      state says that the state is right. `dhcp`'s passed a lease left at the server.
    - Its network has a latency longer than its step, so that a stop comes between each
      message and its answer. On a link without one that window was never tested.
    - Before a library is held to the list, look up which later RFCs update the ones it
      implements, and which speak of failures: RFC 9520 was missed when `dns` was written.
    - A deviation on output is a defect, whatever its cure costs, not a design question.
  - `agents/vtr-worker.md`: a public header whose overloads or concepts turn on a standard
    library trait is tested on windows-clang at its first build, the one preset here with
    another library; the gate runs none of it and does not say so. (From `math-defects`.)
  - `rules/tests.md`, power cuts: a sweep checks the volume before the repair and after it,
    since a check after it alone hides what the repair mends; and before a recovery rule
    gives a field up as untrusted, a sweep measures how wrong it is. (From `exfat-defects`.)
  - `tools/hooks/no_shell_edits.py` refuses a command that reads a repository file and writes
    a copy under `/tmp`: it should look at the path that is written. (The same.)
  - `rules/tests.md`, refused frames: call the coroutine through a `volatile` member pointer,
    or Clang elides the frame that the test refuses; assert that one was refused.
  - `agents/vtr-worker.md`: `check.py gate A,B,C` for a batch, not a gate for each; but one
    gate for each command where a quiet window may come.
  - `rules/code.md`, the bullet on one call site: callees that never run together add up too.
    Where one more allocation is acceptable, make the callee `[[gnu::noinline]]`; where
    `frames.py list` still shows it in the caller, also make its task a variable and
    `co_await std::move(step)`. That step can then be refused a frame on Clang too: test
    what is left. (From `dhcp-frames` and `usb-frames`.)
  - `rules/errors.md`, the service loop: it holds for every loop of `run`, the one that
    cleans up after the watch too. List each `co_await` in a loop that must not end with the
    `try` that holds it: that found in minutes what searching by scenario missed. And
    `rules/tests.md`: a coroutine frame is a resource that runs out. (From `usb-frames`.)
  - The `merge-worker` skill, section 1b: a paused worker whose harness asks for its report
    sends an interim one, marked so. (From `fat-create`.)
  - `rules/tools.md`: a tool that reads one preset names it in its output, with what it
    leaves out. (From `gate-windows`.)
  - `agents/vtr-worker.md`: an Edit's replacement text must not end in a space, because the
    tool drops it; that joined words in CMake lines more than once.
  - The `measure` skill: before a comparison is reported, say what each side does to the
    bytes. A pool that zeroed its objects was compared with a heap that did not, and the
    finding turned round when both did the same.
  - The rules for drivers, "Register models": a model takes at least the time the hardware
    takes for a step that a driver can overlap (a STOP going out, an abort), or says that it
    does not. A model that ended a STOP at once hid the race. (From `bus-defects`.)
  - The rules for drivers: a register's value is quoted from the manual of the chip it runs
    on, not from the IP vendor's. (From `bus-defects`: `dwc2` on the Pi.)
  - `agents/vtr-worker.md`: after a merge of main that touches none of the branch's
    components, `ci.sh deps` and the changed components' tests, not the gate again; and what
    to do when `readme_image.py --check` fails for main's own drift (K2).
- **What hello-web could throw away on Hyper-V** (2026-12-27, decision 0269). `hyperv` has
  its own `kept_adapter`, which starts the next adapter when the host took one, and
  `guest`, which joins and leaves the bus. `platforms/web-host/hyperv/` has 500 lines for
  the same: `hyperv_adapter.hpp` 274, `hyperv_boot.hpp` 127, `hyperv_time.hpp` 55,
  `hyperv_pages.hpp` 44. Not all of them go: the lines on the console, the counters and
  the reset of decision 0207 are yours alone. In `hello_web_hyperv` the functions of
  `adapter` have 27,914 bytes on x86-64; those of `kept_adapter` have 10,461 in
  `clipboard_uefi`, where they do less. Nobody has tried the change.
- **A few KB of `hello_web_hyperv` for one word, not tried:** `adapter::attempt` takes its
  `channel_offer` by value. In `hyperv`'s `shutdown_requested` the same shape cost 25,088
  bytes: Clang 20 merged the two frames and copied the offer's 120 bytes of user data one
  by one. By `const&` they were gone. `adapter::start` has 7,145 bytes with 448 loads of
  one byte. The offer has to live in the caller while `attempt` runs.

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
- `http2` and `http3`: an awaiter that does not let go when the task that waits is
  destroyed. Read in the code by the PC while it looked at every awaiter (12m, `coro`),
  and nothing changed there. It takes somebody who destroys the task of `run()` or `serve`
  while it waits for its last handlers; a program that lets it end never meets it.
  `handlers_done` (`http2/detail/server_tasks.hpp`) leaves the frame in `wake_.waiter`,
  and `all_ended` (`http3/detail/server_impl.hpp`) in `serve_waiter_`: the last handler
  then resumes a freed frame. In `http2` the handlers' own frames go on as well, and refer
  to the connection.
- `io::no_delay` does nothing, silently, on a stream that has no such option. `uring`'s
  streams are such: they take `nodelay` at `connect` and `listen` and have no
  `set_nodelay`. A client over TLS then waits 40 ms for each new connection, because
  Nagle's algorithm holds the request until the server has acknowledged the handshake.
  `net::system_network` asks for it at both places; who opens `uring`'s streams directly
  has to. Wanted in `hal/linux/uring/include/vtr/uring/net.hpp`: `set_nodelay(bool)`, as
  the native stack's streams have it.
- Three gaps in `http::client` (`detail/client_read.hpp`), found by a reader of
  `web-client`, which works around each:
  - Bytes behind the head of an answer without a body are dropped, and `reusable()` stays
    true. `HTTP/1.1 204 No Content\r\n\r\nxxxx` in one segment, then a second request on
    the connection: the rest of what the server sends there is read as its answer. The
    same behind `Content-Length: 0` and an answer to HEAD. Proposed: in `receive`, where
    the phase becomes `done`, the check that `end_body` makes: `keep_alive = false` when
    the buffer holds more than the head. `web-client` counts the ends of heads below it
    (`head_ends` in `detail/wire.hpp`), which goes then. In `receive`, behind the line
    that sets `phase_`, untested as it stands in your component:

    ```cpp
    if (phase_ == phase::done && in_.size() > body_from_)
      head_.keep_alive = false; // more than the answer: nobody knows whose it is
    ```
  - An answer that comes before the request is out cannot be read: `receive` wants the
    phase `response`, which only a whole `finish()` gives, and after a failed send the
    client is broken. `web-client` listens beside the sending, and then plays `begin` and
    `finish` again into nothing and lets `receive` read what came (`send_and_listen`).
    Proposed: `bool stop_sending()`, which from the phases `request` and `broken` by a
    failed send goes to `response`, sets `response_started_` as `finish` does, and makes
    `keep_alive` false for good; and a `pool` buffer that `receive` begins with, for who
    has read already.
  - Interim heads add up in the caller's arena without a limit: 32 MiB of `103` heads held
    about 300 MiB. Proposed: rewind the arena after each interim head, and count them all
    against `lim.max_head`.
- `net-linux` changed with slice 2 of 0261 (2026-12-26): its ring goes before its loop,
  and its destructor first lets coroutines that nobody counts end (`net::detail::let_go`).
  Whoever has a ring and an executor of their own has the same trap: a detached coroutine
  whose read the peer has ended is resumed by `~ring`, and needs a loop that is still
  there.
- `~system_network` panics when a stream or socket is still open with an operation under
  way: "close it first". Without that, `~ring` waits without a limit for a coroutine that
  reads again after each end. **Question:** should `~ring` refuse an open descriptor
  itself? Then whoever has a ring without `net-linux` hears of it too. `uring` is yours;
  nothing was changed there.
- `x509::certificate_list` has authorities with a date since 2026-12-26: `certificates()`
  leaves them out and `trusted()` has all. `x509-linux` reads no such date, so on Linux
  nothing changes but some 3 kB of code in a program that uses `tls::connect`.
- What else `web-client`, `tls-connect` and `net-linux` found in the layers below them,
  for the owner of each:
  - `http::client`: takes no cancel token.
  - `http::client`: the cause of a failed send is lost.
  - `http::client`: a head that is too large, one that is none, and a refused arena are
    the same `io_failure`; `error()` says which only in words.
  - `http::client`: eight fields besides the prepared ones, a request head of 1,024 bytes
    unless told, and a buffer that it holds while idle.
  - `http::reason_phrase`: "Status" for a number that it does not know, which no caller
    can tell from a phrase.
  - `tls::stream`: four arrays of hand-made sizes, 70,415 bytes also when idle, and an end
    in three steps (`close`, `quiesce`, destroy); its pump is not in `stats().live_tasks`.
  - `tls`: credentials for tests are in `examples/`; `tls-connect` has a copy for
    `testing/`.
  - `uring`: `ring.init` says only that it failed; the IPv6 stream, listener and UDP types
    do not work on a machine without IPv6.
  - `exec::run`: cannot take an executor that exists and throw what the task threw;
    nothing starts a task whose frame was made before.
  - `dns::connector`: one `connect_failed` for every cause; it and `http` take stream
    sources of the older form only.
- The other half of NTP's slow start is in the network stack and the hosts, and not taken by
  the PC, with sub-items in `plan/phase-13-precision-time.md`:
  - `stack::ipv6_source_for` gives a link-local source for a global destination while the
    global address is tentative; it should give none. Read in the code; the QEMU labs show
    the effect.
  - The hosts add NTP servers before they have a usable address.
  - `ntp::pool` waits 64 s after a failed first lookup (decision 0108).
- `web::router::stream()` assigns its handler's task to an empty one in a fold. A function
  that returns the chosen task would construct it, and should save most of the 485 bytes
  (kvm-x86_64, 288 on qemu-aarch64) that `task`'s safer assignment adds to `hello_web`:
  read in the code, not tried.
