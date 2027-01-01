# web-app

The M1 application ([M1 definition](../../plan/milestones.md#m1-definition)): it configures its address with DHCPv4 where
the composition owns addressing, answers mDNS for `vtr.local`, and serves HTTP/1.1 with a
greeting and its uptime. Decision 0020. For tests and measurements the test builds also
serve TCP discard (port 9) and chargen (port 19), two sessions each (`<vtr/web_host/bulk.hpp>`, decision
0022), and the counters at `/stats`. The native builds ship without them: `web_app_tap`
and `web_app_uefi` are the defaults, `web_app_tap_test` and `web_app_uefi_test` (defined
`VTR_WEB_APP_TEST_SERVICES`) the builds the composition, interop and performance tests
run. The footprint gates check that the defaults link no bulk service; `m1_linux_tap_shipped`
and `m1_uefi_shipped` check that they refuse ports 9 and 19 and answer `/stats` with 404.
The UEFI image still writes its counters to the serial console every 30 s. The Linux
builds take `--discard-port` and `--chargen-port`, so an unprivileged run outside a
namespace needs ports above 1023 for those too. A bulk session whose read (discard) or
write (chargen) makes no progress for 30 s (`bulk_idle_timeout`) is closed and counted
in `bulk_timeouts`, so a client that connects and goes silent does not hold one of the
two sessions (found by the phase 6c review, fixed in phase 7).

## Builds

One application (`app.hpp`), built per platform and NIC. The native builds come in pairs:
the shipped target, and the same with `_test` appended, which adds the test services
(`web_app_uefi_tls` and `web_app_uefi_tls_test`). The Linux sockets builds always serve
them and have no pair, nor does `web_app_rpi_3b_lan`. The names: targets are
`web_app_*`, their tests `m1_*` (footprint gates `m1_footprint_*`, or `<board>_footprint`
under `platforms/`), and the twins `m1_sim_*` (namespace `m1_sim`).

| Target | Entry file | Defined in | Preset | Macros | Network | Twin | Acceptance tests |
|---|---|---|---|---|---|---|---|
| `web_app_linux` | `linux_sockets.cpp` | `cmake/linux.cmake` | `linux-*` | | kernel sockets (`uring`) | none | `m1_linux_sockets`, `interop_linux_sockets` |
| `web_app_linux_tls` | `linux_sockets.cpp` | `cmake/tls.cmake` | `linux-*` | `TLS` | kernel sockets | none | `m1_linux_sockets_https`, `m1_tls_startup_refused` |
| `web_app_tap` | `linux_tap.cpp` | `cmake/linux.cmake` | `linux-*` | | native stack on TAP (`uring/tap.hpp`) | `m1_sim` | `m1_linux_tap(_shipped)`, `interop_linux_tap(_netem_*)` |
| `web_app_tap_tls` | `linux_tap.cpp` | `cmake/tls.cmake` | `linux-*` | `TLS` | native stack on TAP | `m1_sim_https` | `m1_linux_tap_https(_shipped)` |
| `web_app_uefi` | `uefi.cpp` on `platforms/web-host/uefi` | `cmake/uefi.cmake` | `kvm-x86_64`, `qemu-aarch64` | | virtio-net (`hal/virtio`) | `m1_sim` | `m1_uefi(_shipped, _idle)`, `interop_uefi(_netem_*)`, `run_serve_uefi` |
| `web_app_uefi_tls` | `uefi.cpp` on `platforms/web-host/uefi` | `cmake/tls.cmake` | `kvm-x86_64`, `qemu-aarch64` | `TLS`, `TLS_CREDENTIALS` | virtio-net | `m1_sim_https` | `m1_uefi_https(_shipped)`, `m1_tls_credentials_*` |
| `web_app_uefi_e1000e`, `_igb` | `uefi.cpp` on `platforms/web-host/uefi` (`e1000e_nic`, `igb_nic`) | `cmake/intel.cmake` | `kvm-x86_64` | `NIC_E1000E`, `NIC_IGB` | Intel 82574L, 82576 (`hal/e1000`) | `m1_sim_e1000e`, `m1_sim_igb` | `m1_uefi_e1000e(_shipped)`, `m1_uefi_igb(_shipped)` |
| `web_app_kernel` | `kernel.cpp` | `cmake/kernel.cmake` | `qemu-aarch64-kernel` | | Cadence GEM and its PHY (`hal/cadence`, `phy`) on `xlnx-zcu102` | `m1_sim_gem` | `m1_kernel_zcu102(_shipped, _idle)` |
| `web_app_rpi_3b` | `rpi.cpp` | `platforms/rpi-3b` | `qemu-aarch64-kernel` | `BOARD_RPI_3B` | CDC-ECM behind a hub on DWC2 (`hal/dwc2`, `usb`) | `m1_sim_rpi_3b` | `m1_rpi_3b(_shipped)`, `rpi_3b_*_qemu` |
| `web_app_rpi_3b_lan` | `rpi.cpp` | `platforms/rpi-3b` | `qemu-aarch64-kernel` | `BOARD_RPI_3B`, `NIC_LAN95XX` | LAN9514 (`hal/lan95xx`) on DWC2; not booted, QEMU has none | `m1_sim_rpi_3b_lan` | footprint gate only |
| `web_app_rpi_zero_2w` | `rpi.cpp` | `platforms/rpi-zero-2w` | `qemu-aarch64-kernel` | `BOARD_RPI_ZERO_2W` | CDC-ECM on the DWC2 root port, no hub | `m1_sim_rpi_zero_2w` | `m1_rpi_zero_2w(_shipped)`, `rpi_zero_2w_*_qemu` |
| `web_app_hyperv` | `hyperv.cpp` | `platforms/hyperv-x86_64` | `kvm-x86_64` | | NetVSC on the VMBus (`hal/hyperv`); virtio-net where Hyper-V offers no adapter, as on QEMU | `m1_sim_hyperv` | `m1_hyperv(_shipped, _no_bus)`, `web_app_hyperv_*_qemu` |

Every shipped build has a footprint gate (`tools/check.py list footprint` lists them).
What differs below the table is in the entry file: the pools' buffer sizes are its
`paged_buffer_pool` definitions, which take pages as they are used (decision 0113;
`rpi_app.hpp` for the Pi, `hyperv_app.hpp` for Hyper-V; on UEFI the machine's are
`platforms/web-host/uefi/src/host.cpp`'s), and its comments say where entropy and link
changes come from. In short: entropy from `getrandom` on Linux, RDSEED/RDRAND or RNDR in
the UEFI image, the platform's `entropy` in the kernel images (FEAT_RNG, the BCM2835 RNG
or `/chosen/rng-seed`), the seed in a twin; link changes by an MSI-X vector in the UEFI
image, a PHY poll once a second on the GEM, the USB function's notifications on the Pi,
none on TAP.

### Variant macros

Each is `VTR_WEB_APP_<name>`. A build defines them in CMake (`target_compile_definitions`
in the file of its "Defined in" column) unless the row says otherwise.

| Macro | Set by | Selects |
|---|---|---|
| `TEST_SERVICES` | the `_test` images, the Pi twins and `m1_sim_hyperv` | discard, chargen and `/stats` (`<vtr/web_host/bulk.hpp>`; on UEFI, `web::test_services`); for Hyper-V also TCP echo (`hyperv_echo.hpp`) |
| `TLS` | the `_tls` builds, `m1_sim_https` | HTTPS on 443 beside HTTP (`https.hpp`). It also changes constants in shared headers: 48 connections, not 32 (`native.hpp`), and 4 accept loops, not 3 (`app.hpp`), so every file of one build must agree on it |
| `TLS_TEST` | the `_tls_test` builds, `m1_sim_https` | the public test credentials are allowed (`credentials_check.hpp`), and `/stats` |
| `TLS_CREDENTIALS="file"` | `web_app_uefi_tls(_test)`; for the shipped image, the CMake cache variable of the same name | the header that holds the certificate chain and key |
| `TLS_THROWAWAY_CREDENTIALS` | the CMake cache variable (the `kvm-x86_64` and `qemu-aarch64` presets set it), passed to `web_app_uefi_tls` | lets a shipped image take throwaway credentials made in the build tree |
| `TLS_CREDENTIALS_ARE_THROWAWAY` | the header `tools/crypto-vectors/web_app_credentials.py --throwaway` writes | marks those credentials, refused without the previous macro |
| `NIC_E1000E`, `NIC_IGB` | the Intel UEFI images | the UEFI host's NIC parameter (`uefi.cpp`: `e1000e_nic` or `igb_nic`; virtio-net without either, and both refuse to compile) |
| `NIC_LAN95XX` | `web_app_rpi_3b_lan`, `m1_sim_rpi_3b_lan` | the board's LAN9514 instead of CDC-ECM |
| `BOARD_RPI_3B`, `BOARD_RPI_ZERO_2W` | the Pi images and their twins | the board: a hub or not, the SD card |
| `SIM_HTTPS` | `m1_sim_https` | the TLS scenarios and peers of the twin |
| `SIM_E1000E`, `SIM_IGB`, `SIM_GEM`, `SIM_HYPERV` | the Intel, GEM and Hyper-V twins | the twin's board; `sim/board_nic.hpp` derives `SIM_INTEL` |
| `SIM_SMALL` | `sim/host.hpp`, under AddressSanitizer | the twin's long scenarios at a smaller size |

## Entry files

- `app.hpp`: the application, written once against an environment type's capabilities.
  Its routes are a `web::routes` table (`libraries/net/web`): `/`, and `/stats` in a
  build with the test services. `front`, the handler the server is given, counts every
  request for the greeting and hands it to the router. Where the composition has a wall
  clock it is one of the router's state objects (`env_clock`), so responses carry
  `Date`. The router answers HEAD from GET, 405 with `Allow: GET, HEAD` for another
  standard method on `/` or `/stats`, 501 for a method no standard defines, 200 with
  `Allow: GET, HEAD` for `OPTIONS *`, and 404 for any other path.
- `linux_sockets.cpp` (`web_app_linux`): io_uring kernel sockets; no DHCP, no native stack.
- `linux_tap.cpp` (`web_app_tap`): native stack, DHCP client and the app over a TAP device
  driven by io_uring.
- `uefi.cpp` (`web_app_uefi`, `kvm-x86_64` and `qemu-aarch64` presets; and
  `web_app_uefi_e1000e`, `web_app_uefi_igb`, x86-64 only): bootable images on the UEFI
  web host's machine (`platforms/web-host/uefi`, `<vtr/web_host/uefi.hpp>`), which seeds
  the generator, brings up the NIC, the native stack and DHCP, prints the boot lines and
  runs the loop. The host's set with options (`uefi_host::option_services`, decision
  0104) serves mDNS (`web::mdns`, with the ready line), HTTP and, by macro, the test
  services (`web::test_services`) or HTTPS (`web::https`); the file is the app's own part:
  its routes behind `front`, `/stats`, the counters and the 30 s dump. The NIC is the host's template parameter, chosen at compile
  time (decision 0060): virtio-net, or QEMU's Intel 82574L (`VTR_WEB_APP_NIC_E1000E`) or
  82576 (`VTR_WEB_APP_NIC_IGB`), one driver per image.
- `cmake/`: the builds, one file per service or board (`common.cmake`: the app's
  components, the footprint symbol lists and the twins' helpers; `uefi.cmake`,
  `intel.cmake` with the Intel twins, `tls.cmake`, `kernel.cmake` with the GEM twin,
  `linux.cmake`, `twins.cmake`: `m1_sim`, `m1_sim_https` and the Pi twins, and
  `hyperv.cmake`: `m1_sim_hyperv`), included by `CMakeLists.txt`.
- `kernel.cpp` (`web_app_kernel`, `qemu-aarch64-kernel` preset; decision 0066): the arm64
  kernel image on QEMU xlnx-zcu102, the Cadence GEM (`hal/cadence`) and its PHY (`phy`):
  the first GEM the tree enables, its GIC SPI bound, its MDIO clock from its pclk, the PHY
  its `phy-handle` names (else the first on the MDIO port), negotiated and polled once a
  second (QEMU raises no interrupt for a link change; an MDIO port that hangs is polled
  less often, up to every 64 s, and a PHY that is gone is a link down until it is back),
  entropy from `/chosen/rng-seed` (QEMU fills the tree's placeholder at reset). The PHY's
  bring-up, the poll and the `gem` and `phy` counter groups are `gem_link.hpp`, which the
  twin compiles too; the poll is an event source of the run loop with a deadline, not a
  task on the executor's timers. `m1_kernel_zcu102` (and `_shipped`) run
  `m1_test.py kernel` with the link flap; `m1_kernel_zcu102_idle` checks the idle image's
  wakeups between two counter dumps: one timer (the dump) and 30 PHY polls (2026-12-13: 1
  timer, 31 idle waits, 30 polls in 30 s); `m1_footprint_kernel` checks it holds the GEM
  and the clause 22 PHY and none of virtio, the Intel NICs, io_uring, storage, IPv6 or
  TLS. Its twin is `m1_sim_gem`; `m1_sim_gem_phy_loss` (`sim/gem.cpp`) takes its PHY's power
  away and gives it back.
- `rpi.cpp` (`qemu-aarch64-kernel` preset): the Raspberry Pi kernel images, built by
  `platforms/rpi-3b` (`web_app_rpi_3b`, a CDC-ECM function behind a USB hub) and
  `platforms/rpi-zero-2w` (`web_app_rpi_zero_2w`, the function on the root port, no hub
  linked), both over DWC2 on QEMU `raspi3b`; `m1_test.py kernel` runs them in the lab.
  The machine above the controller (pools, the ECM device and its supervisor, the stack,
  DHCP, the app and the link watch) is `rpi_app.hpp` and the USB path `rpi_usb.hpp`, both
  compiled by the twins `m1_sim_rpi_3b` and `m1_sim_rpi_zero_2w`; `rpi.cpp` keeps the
  platform's part (tree, power domain, controller init, interrupt, counter dump). The 3B
  reads its SD card at boot (`rpi_sd.hpp`, shared with its twins; the card pins and the
  SDHCI from the tree in `rpi.cpp`). `web_app_rpi_3b_lan` is the 3B built for the
  board's LAN9514 (`VTR_WEB_APP_NIC_LAN95XX`, `hal/lan95xx`; not booted, QEMU has none;
  twin `m1_sim_rpi_3b_lan`).
- `hyperv.cpp` (`web_app_hyperv`, `kvm-x86_64` preset; decision 0207): the image for a
  Generation 2 virtual machine on Hyper-V, built by `platforms/hyperv-x86_64`, on the
  hypervisor's clock, timer and interrupts. It takes its network device at boot: NetVSC,
  or virtio-net where no adapter is offered. The machine above the device is
  `hyperv_app.hpp`, the boot disk's first blocks read `hyperv_disk.hpp`, the test image's
  echo service `hyperv_echo.hpp`; the adapter kept running and the reset of an image that
  cannot go on are the web host's (`<vtr/web_host/hyperv_adapter.hpp>`,
  `<vtr/web_host/hyperv_boot.hpp>`), which hello-web's Hyper-V image uses too. The twin
  `m1_sim_hyperv` compiles all of them.
- `sim/` (`m1_sim`, `m1_sim_week`): the simulated twin. The same app, native stack, DHCP
  client and mDNS responder on the virtio-net driver over the simulated device model
  (event indexes, checksum offload and segmentation offload negotiated; the stack gets the
  image's pool of large frames, review P9R-5), bridged onto a simulated Ethernet segment
  with a DHCP server, an mDNS resolver and 1,000 HTTP clients on ten hosts, all in virtual
  time with fixed seeds. `sim/host.hpp` is what the application hosts share and the board
  a build selects: `board_nic.hpp`/`.cpp` (virtio-net, e1000e, igb, with
  `env.hpp`/`.cpp`), `board_gem.hpp`/`.cpp` (the GEM kernel image), `board_rpi.hpp`/`.cpp`
  (the Pi images' `rpi_app.hpp` over the DWC2 model), `board_hyperv.hpp`/`.cpp` (the
  Hyper-V image's `hyperv_app.hpp` over the simulated VMBus host); `sim/twin.hpp` the
  world and the declarations of its peers, defined in `peers.cpp` (DHCP server, mDNS
  resolver, HTTP and HTTPS clients, attackers); `scenarios.cpp` the fault matrix, /stats
  and resource exhaustion; `long_runs.cpp` the long runs, the idle app and the bulk
  services' idle timeouts; `https.cpp` the TLS build's scenarios; `rpi.cpp` the Pi boards'
  USB bring-up; `hyperv.cpp` the ways the Hyper-V host ends the adapter and changes the
  disk.
- `native.hpp`: what the native-stack compositions share (Linux TAP, UEFI, the GEM kernel
  image, the Pi images through `rpi_app.hpp`, and the twins): the stack's table sizes
  (`native_limits`: 32 connections, 4 listeners, 4 UDP sockets) and the TCP buffers
  (receive 128 KiB, so connections advertise a window scale, here a shift of 2; send
  16 KiB). That is 4.5 MiB of TCP memory.
- `linux_common.hpp`: what the two Linux entry files share: argument parsing, the
  signal-driven stop and the stderr telemetry.
- `report.hpp`: the counters of the libraries every composition links, as telemetry
  groups for the periodic or exit dumps and `/stats`; `report_net.hpp` adds the native
  stack's and the DHCP client's, for the compositions that own addressing.

## HTTPS (M4)

Each composition has a TLS build that serves plain HTTP on port 80 and HTTPS (TLS 1.3, the
project's `tls` over `tls-stream`) on port 443 at once, from the same handler:
`web_app_linux_tls`, `web_app_tap_tls`, `web_app_uefi_tls` and the twin `m1_sim_https`
(`https.hpp`, selected by the env's `https()` and `https_listener()`; `VTR_WEB_APP_TLS`).
The server is the web host's (`web_host::https_server`, `<vtr/web_host/https.hpp>` in
`platforms/web-host/common`, decision 0103): the budget, the TLS slots, the handshake
deadline and the counters below are its, as are the Linux builds' file credentials
(`<vtr/web_host/linux_tls.hpp>`) and the image's DRBG and clock
(`<vtr/web_host/uefi_https.hpp>`); the app keeps its credentials and its names for them.
The plaintext builds are unchanged and their footprint gates forbid `vtr::tls::`,
`vtr::x509::`, `vtr::crypto::` (every primitive: hashes, MACs, AEADs, key exchange,
signatures), `hmac_drbg` and the HTTPS composition (`https_server`, `connection_budget`);
the TLS builds' gates (`m1_footprint_*_tls*`) require the TLS server, the stream adapter,
the DRBG and `https_server`, and forbid the TLS client. As with the plaintext builds, the
TAP and UEFI TLS builds come shipped (`web_app_tap_tls`, `web_app_uefi_tls`: no `/stats`)
and as test builds (`web_app_tap_tls_test`, `web_app_uefi_tls_test`, `VTR_WEB_APP_TLS_TEST`:
`/stats` with an `https.` group); the Linux sockets build serves `/stats` and the bulk
services, as `web_app_linux` does, and the TAP and UEFI ones serve no bulk service. DNS-SD
advertises `_https._tcp` on 443 beside `_http._tcp` on 80 (checked by `m1_test.py` and
`m1_sim_https_dnssd`).

- **Configuration, no defaults.** The server takes `web::tls_credentials` (the chain,
  DER, leaf first, and the leaf's P-256 scalar), the entropy source its DRBG reseeds from
  and the clock; none has a default, so a composition that forgets one does not compile.
  The Linux builds read
  `--tls-chain FILE` (DER certificates, concatenated, leaf first) and `--tls-key FILE` (64
  hex digits and whitespace, nothing else) and refuse to start without them, or when the
  key is not the leaf's (`web_host::key_matches_leaf`; `--https-port`, default 443), before they open
  anything; port options (`--port`, `--https-port`, `--discard-port`, `--chargen-port`)
  take decimal 1 to 65535 and nothing else (`m1_tls_startup_refused`: a wrong key, PEM,
  `0x`-prefixed and short key files, a PEM chain, and bad ports, on both Linux TLS
  builds; review M4RR-5). The key file is
  read with read(2) onto the stack and wiped there with `crypto::wipe`; the parsed scalar
  is wiped once the server has built its key from it. The image compiles in the header `VTR_WEB_APP_TLS_CREDENTIALS` names (`uefi.cpp`
  has no default and does not compile without it): `test_only`, `chain` (leaf first, then
  intermediates) and `key` (`credentials_check.hpp`). `web_app_uefi_tls_test` and the twin
  use `test_credentials.hpp` (a vtr.local leaf, the intermediate CA that signed it and the
  root, `tests/test_ca.pem`, valid until 2126, written by
  `tools/crypto-vectors/web_app_credentials.py`; its key is public, never deploy it). A
  shipped build refuses them at compile time (`test_only`, checked by
  `m1_tls_credentials_refused_*`); the shipped `web_app_uefi_tls` takes the CMake cache
  variable `VTR_WEB_APP_TLS_CREDENTIALS` (a deployment's header). Without one, configuring
  fails (`credentials.cmake`, `m1_tls_credentials_required`; review M4RR-4) unless the
  build asks for throwaway credentials by name with
  `-DVTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON` (the `kvm-x86_64` and `qemu-aarch64`
  presets do, for CI and development): the build then makes them
  (`web_app_credentials.py --throwaway`, fresh random keys in the build tree, a root no
  client trusts), the image says so on its console at boot, and it can be booted in CI
  (`m1_uefi_https_shipped`). A throwaway header in a build that did not ask is refused at
  compile time (`m1_tls_credentials_refused_2/3`).
  `https_server` refuses at construction (a panic) a key that is not the leaf's.
  The DRBG (HMAC-DRBG, SP 800-90A) is instantiated from getrandom(2) on Linux, RDSEED/RDRAND
  (RNDR on AArch64) on the image, the seed in the twin. The image has no wall clock;
  the server issues no tickets, so its clock (milliseconds since power-on) reaches no client.
- **One connection budget.** `connection_budget`: 32 connections at once over both
  listeners (`max_http_connections`, as in the plaintext builds), each listener guaranteed
  8 (`listener_reserve`). A listener takes a connection only if the other could still
  reach its reserve afterwards (`active[i] + 1 + max(active[other], 8) <= 32`), so either
  holds at most 24 and a flood on one port never starves the other. Over the budget, a
  plain connection gets a 503 and a TLS one is closed. The 503 is graceful for up to
  `lingering_rejections` (2) at once, as in the plaintext builds: the 503, FIN, the
  request drained, so a client whose request had arrived reads the 503 rather than a reset
  (`m1_sim_https_reject`); past them, the 503 and an immediate close. Counters:
  `https.plain_active`, `tls_active`, `plain_peak`, `tls_peak`, `plain_refused`,
  `tls_refused`, `handshakes`, `handshake_failures`; `https.aes_instructions` is 1 where
  AES-GCM runs on the CPU's instructions and 0 where it runs portable. The native stack's
  table has 48 connections in the TLS builds (32 for the budget, 16 for those that wait to
  be accepted and those that a flood opens past the budget while they are refused and
  closing). When the table is full, a connection the app has closed is reset for a new one
  if its peer stopped acknowledging (a peer that vanished after the handshake;
  decision 0064) or if it was closed more than 2 s ago and still has data or its FIN
  unacknowledged (a peer that reads slowly; the app's drain limit,
  `native_orphan_drain_limit`, decision 0065), counted in `tcp.orphans_reset`. So peers
  that vanish, or read the server's flight a few bytes at a time, on one port cannot fill
  the table against the other's reserve (`m1_sim_https_vanishing`,
  `m1_sim_https_slow_readers`; `m1_test.py` on the compositions). A closed connection
  whose peer keeps a zero window and answers the probes is reset only past the drain
  limit, never on the stack's own initiative (RFC 9293 MUST-37).
- **Per-connection cost.** A TLS connection holds a slot (`tls_slot`,
  `https_server::slot_bytes`) of 41,104 bytes on x86-64 while it is served: received
  records 16,645 (`max_record`), records to send 8,192 (the first flight; the chain may be
  up to 7 KiB, `max_chain_bytes`, checked at construction), plaintext held while the
  transport is busy 4,096, ClientHello reassembly 8,192, the `tls::server` 3,680, the
  stream state 280, its owner and alignment. A slot comes from the heap of the request
  arenas when its connection is admitted, so 24 at most (the budget's on port 443), and an
  idle server holds none. When the heap refuses one the connection is closed
  (`slot_refusals`). The handshake runs under a 10 s deadline (the server's
  `handshake_timeout`), then `http::connection` over the TLS stream. The slot goes back,
  wiped, once the stream's last send has completed and the system no longer reads into it.
  Coroutine frames come from the default pool (`web_app::frame_source`), as plain
  connections' do, and the stream's pump takes its starter frame there too.
- **Image sizes** (`kvm-x86_64`, clang 20 -O2, 2026-12-11): `web_app_uefi` (plaintext)
  307,200 bytes of PE image, `.text` 277,387, `.rodata` 19,280, `.data` 3,680, `.bss`
  8,445,986; `web_app_uefi_tls` 574,464 bytes of PE image, `.text` 526,279, `.rodata`
  36,656, `.data` 4,000, `.bss` 11,821,090. The TLS 1.3 server (the default provider's
  three AEAD suites and three key-exchange groups, P-256 signing, the DRBG and the stream
  adapter) adds 249 KB of code.

Tests: `m1_linux_sockets_https`, `m1_linux_tap_https`, `m1_uefi_https` run
`tests/m1_test.py --https`: mDNS resolution (and DHCP on the native and UEFI builds), two
curl GETs over HTTP and over HTTPS (TLS 1.3, the chain verified for vtr.local) with the
uptime advancing, 8 HTTP and 8 HTTPS curls at once, each port flooded with 30 silent
connections while the other answers, the budget counters in `/stats` (each flood peaked at
24 and was refused past it), `_https._tcp` and `_http._tcp` in DNS-SD, 56 peers that stop
acknowledging after the handshake on 443 while port 80 is still served, and on the image
an HTTPS GET after a link flap. The floods' silent peers are cooperative (they acknowledge
the server's FIN); the vanishing peers are not. `m1_linux_tap_https_shipped` and
`m1_uefi_https_shipped` run the shipped TLS builds (no `/stats`). The twin: `m1_sim_https`
and `m1_sim_https_<row>` (1,000 HTTP and 40 HTTPS clients through the link fault matrix
with fixed seeds and a link flap, one test per row; DHCP renews, mDNS answers, every client
of both kinds served), `m1_sim_https_budget` (30 silent connections on
443, then on 80, two minutes each, beside 200 HTTP and 40 HTTPS clients: the flood holds
exactly 24, the other port's clients are all served), `m1_sim_https_vanishing` (56 peers
vanish after the handshake on 443, then 56 on 80; the other port is served throughout,
two minutes each), `m1_sim_https_slow_readers` (48 peers read the server's flight slowly
after it closes them: the table reaches 48 of 48 and the plain clients are served
throughout, both ports after), `m1_sim_https_keyupdate` (24 clients that ask for 1,100
KeyUpdates each through a 512-byte window and never read give their slots back at the
idle deadline; 3 under ASan, where every long scenario runs at a smaller size:
`sanitized` in `sim/host.hpp`),
`m1_sim_https_deadline` (a silent TLS connection closed at 10 s, not before),
`m1_sim_https_reject`, `m1_sim_https_dnssd`, `m1_sim_https_key`, and the
`m1_sim_https_exhausted_*` cases (each pool and the transmit ring
exhausted for two minutes: the HTTPS clients are served again afterwards, and the TLS
slots and budget return to their quiet values). The timer heap has no row since
decision 0093: arming a timer cannot fail.

Run by hand inside a namespace, for example:

```sh
unshare -Urn sh -c 'ip link add eth0 type dummy && ip addr add 192.168.100.1/24 dev eth0 &&
  ip link set eth0 up multicast on && ip route add 224.0.0.0/4 dev eth0 &&
  build/linux-gcc/vtr/web-app/web_app_linux --interface eth0'
```

## Performance
`tests/perf_test.py` measures the three compositions end to end, with the Linux kernel stack
as the reference (`perf_test.py --help`; it needs the linux-clang and kvm-x86_64 builds and
takes about five minutes). Targets: [decision 0023](../../design/decisions/0023-m1b-performance-targets.md).
2026-12-08 (the phase 6c rerun), Intel Core i7-4810MQ (4 cores, 8 threads, shared, no
other heavy work; load average 1.0 before the builds, 5-minute average 2.1 at the start
and 2.3 at the end, the run's own load included), best of 3 runs of 10 s:

| Measure | Linux kernel stack (sockets) | native stack on TAP | bootable image (QEMU/KVM, virtio) |
|---|---|---|---|
| Ready (start to first HTTP 200) | 0.03 s | 10.90 s | 12.07 s |
|   image: firmware, then ready (mDNS announced) |  |  | 1.89 s, 13.68 s |
| wrk, 1 connection: req/s | 42250 | 38693 | 26285 |
|   p50 / p99 | 20.00us / 39.00us | 23.00us / 38.00us | 33.00us / 77.00us |
| wrk, 8 connections: req/s | 178190 | 182861 | 135763 |
|   p50 / p99 | 42.00us / 57.00us | 40.00us / 62.00us | 53.00us / 83.00us |
| wrk, 24 connections: req/s | 186130 | 190003 | 173071 |
|   p50 / p99 | 123.00us / 171.00us | 122.00us / 151.00us | 128.00us / 227.00us |
| chargen download, 64 MiB | 436.1 MB/s | 273.5 MB/s | 417.1 MB/s |
| discard upload, 64 MiB | 3471.3 MB/s | 482.7 MB/s | 342.9 MB/s |

Every 0023 target holds: against the kernel column, TAP serves 92%, 103% and 102% of its
request rate at 1, 8 and 24 connections and the image 62%, 76% and 93%; p99 at 8
connections is 62 and 83 us; ready takes 10.9 s on TAP and 11.8 s in the image after
firmware. The quieter machine raised every column, the kernel's by about 30%, so the
ratios, not the absolute rates, are the comparison with the run below.

2026-12-07, load average 5.9: kernel, TAP and image at 31.8k, 28.7k and 17.3k req/s
(1 connection), 135k, 147k and 98k (8), 146k, 160k and 137k (24); chargen 398, 202 and
142 MB/s; discard 2617, 313 and 202 MB/s; image p99 at 24 connections 1.72 ms. Against
the morning's baseline (load 5.6), discard on
TAP went from 208 to 313 MB/s and chargen from 181 to 202 MB/s: received TCP data skips the
ring when a reader waits, and four TAP reads are kept in flight. The image's 1-connection
p99 went from 497 to 107 us, which no change aimed at, so it is probably the machine. Ready times rose by the RFC 5227 address probing (4-7 s)
added for compliance.

Chargen and HTTP responses then went to owned sends (`io::send_owned`): the native stack
sends from the lease itself and releases it when the peer acknowledged it, so the copy into
the send ring is gone. Same day, the two builds run back to back, best of 3: chargen on TAP
192 to 267 MB/s (load 5.5) and 265-268 MB/s in a second pair (load 4.0-4.4); in the image
62-142 MB/s before, 283-410 MB/s after. HTTP rates did not move (image, 8 and 24
connections: 105.9k and 146.9k req/s with HTTP writing by copy, 108.5k and 144.8k with owned
sends), as the responses are a few hundred bytes.

The machine is shared, and under load the absolute numbers fall for every composition,
the kernel's included. At load 11.4 the kernel stack managed 32k req/s at 8 connections,
the TAP stack kept 105% of that and the image 40%. Compare ratios to the kernel column
before suspecting a regression.

## Soak
The 24-hour soak of the bootable image (an M1b release criterion) is deferred
indefinitely by the owner, and no long run has been made since. The last soak run
(`tools/soak/`, 2026-12-07, `build/soak/m1b-final`) covers 0.55 h of uptime under
continuous load: every pool and gauge flat from first to last dump, no failure lines,
and the trouble counters that grew were peer resets from the load generator (+60) and
dropped receive frames (+6). The long-run evidence is the simulator instead:
`m1_sim_week` runs seven virtual days with 1,000 clients, link loss and a link flap every
12 hours, and checks that pools, connections, timers and tasks on day 7 equal day 1, and
that the lease was renewed throughout and never lost. It does not exercise the real
devices, firmware or KVM.

## Tests
- `host_https_slot_test` (`tests/host_https_slot_test.cpp`, two cases): a TLS connection's
  slot goes back to its heap wiped, and not before a read that a handler gave up has
  ended.
- `host_https_reason_test` (`tests/host_https_reason_test.cpp`, ten cases) drives the
  real host handshake failure paths, and a connection whose task's frame is refused on
  each port. `host_https_reason_carrier` checks first-reason
  retention before cleanup, public error/alert metadata and the eight-line bound through
  M1's failure-output function; `host_https_reason_throwing_refused` rejects throwing
  diagnostic hooks. The Linux `web_app_linux_tls` demo selects
  `host_https_reports.hpp`: at most eight 192-byte reason lines through log-linux's
  nonblocking output, with no packet bodies or secrets. If a nonblocking output cannot
  be obtained, it drops diagnostics rather than wait for a reader.
  `host_https_reason_success` runs the existing sixteen verified clients against the
  actual Linux demo and requires eight handshakes, zero failures, zero held slots and no
  error report. Mutations: `tests/host_https_reason_mutations.json`.
- `host_https_diagnostics` (`tests/host_https_diagnostics_test.py`, eight fixtures): forced
  TLS EOF phase reporting, bounded server and failed-client transcripts, and response
  stdout kept separate from verbose curl stderr, even beyond pipe capacity. The concurrent
  HTTPS check writes each client's stderr to a file and copies the failed client's last
  4000 bytes into CTest output. Curl adds its public local/remote tuple to stderr alone.
  Linux HTTPS scenarios collect bounded TCP control metadata through
  tools/netns/tcp_control.py: confirmed SLL2 with separate 60/80-byte IPv4/IPv6 snapshots
  excludes application payload. Failure output retains the primary flow's control
  events before unrelated noise, with readiness, truncation, packet-cap and drop status.
  Collector errors preserve the original functional failure. Four collector fixtures
  cover readiness, failed start/profile, bounded retention and owned-child cleanup;
  the scenario fixtures exercise the actual M1 failure carrier and pre-connect errors.
  Mutations: `tests/host_https_diagnostics_mutations.json`.
- `tests/m1_test.py <linux-sockets|linux-tap|uefi|kernel> <binary or image>`: the M1
  acceptance test (`m1_linux_sockets`, `m1_linux_tap`, `m1_uefi`, `m1_kernel_zcu102`); its
  docstring lists every flag (`--shipped`, `--idle`, `--arch`, `--nic`, `--https`, `--ca`,
  and for kernel `--machine`, `--board`, `--dtb`). In an unprivileged network
  namespace it starts the composition (with dnsmasq on a TAP for the native ones), resolves
  `vtr.local` over mDNS (an independent querier cross-checked with `dig`), makes two curl
  requests and checks the uptime advanced, then uses Python's `http.client` on a kept-alive
  connection and pings the address.
  For uefi it then takes the virtio link down and up through the QEMU monitor and requires
  the image to report both, confirm its lease (a second DHCPACK) and serve again, with no
  second ready line (the name is the same; a rename prints a fresh one). `Date` is
  checked: present and current on Linux, absent from the clockless image.
  `--nic e1000e|igb` runs the image built for that NIC with QEMU's `-device e1000e` or
  `-device igb` (`m1_uefi_e1000e`, `m1_uefi_igb` and their `_shipped` forms), link flap
  included.
  `--idle` (`m1_uefi_idle`) boots the shipped image and makes no request: between its two
  30 s counter dumps the executor fires one timer (the dump's own). Nothing in the
  compositions polls: the address reaches the console and the mDNS responder from the DHCP
  host's hook (`notifying_dhcp_host`, `address_events`), readiness from the responder's
  observer (`on_mdns_state`), and Linux signals from a signalfd read on the ring.
- `run_serve_uefi` (`kvm-x86_64`; `tools/tests/run_serve.py`): `tools/run.py web-app
  --host uefi-x86_64` boots the shipped image on QEMU's user-mode network, where the
  image takes its address from QEMU's own DHCP server (10.0.2.15), answers GET / through
  the forwarded host port, and stops on Ctrl-C; a killed runner takes its guest with it.
- `m1_sim` and `m1_sim_<row>` (every preset): the link fault matrix, one virtual hour per
  row with five-minute leases, one test per row: clean (`m1_sim`), 2% loss, 2%
  duplication, 1% corruption, 1% corruption that the device vouches for (garbage
  headers with valid checksums, as a hostile peer sends them), 3 ms jitter (reordering),
  and all of them together (`_every_fault`), each with a 30 s link flap; the same for
  `m1_sim_e1000e_<row>` and `m1_sim_igb_<row>`. Every row: the lease renewed and
  kept across the flap (INIT-REBOOT), mDNS answers always the leased address, all 1,000
  clients served, no client gives up after five tries, and a /stats response (several
  segments) arrives whole through the faults, sent as a large frame the device model
  cuts. One more column in every row: every pool of the app emptied for 10 s; after it,
  sessions succeed again within five minutes and nothing spins. In the simulated twin
  the app has its own executor, as on the images, apart from the simulated hosts'.
  (The timer-heap column went with decision 0093: arming a timer cannot fail.)
- `m1_sim_exhausted_<resource>` (every preset): one resource at a time, kept exhausted
  for two virtual minutes under the load of 200 clients (100 under ASan; the TLS twin's
  `m1_sim_https_exhausted_<resource>` adds 10 HTTPS ones), one test case and one ctest
  test each: the connection,
  response, mDNS, DHCP, transmit, device receive, receive swap, reassembly and
  segmentation (large frame) pools empty (without large frames /stats still arrives
  whole, in ordinary frames), the device's transmit ring full (the device model stops
  consuming it), every page of the app host refused (`_application_pages`: each pool held
  to the slabs it has, so a new connection takes the buffers of one that ended, and no
  client is turned away) and the request arenas' heap refused (`_request_arena`: every request read
  is answered 503, and the clients count the 503s). An empty connection or response pool
  is answered 503 at once (the first counted in `no_buffer`). Every board's pools grow, as the
  images' do, over one `sim::faulty_allocator` per app host (`sim/host.hpp`'s
  `host_pages`; `twin_pages` is one pool's view, which a starved pool refuses alone).
  Coroutine frames have no case: they come from the default pool, which refuses only when
  the pages run out, and a frame refused panics.
  The app's work while exhausted must follow its traffic (a loop that retries without
  waiting fails it; one that never lets virtual time advance is stopped and counted),
  DHCP renews at most twice across the shortage (a refused timer once made its wait for
  T1 return at once: 2.3 million renewals in two virtual minutes, each a received frame,
  so the work bound let it through; DHCP's wait for T1 made to return at once fails
  `m1_sim_exhausted_mdns_buffer`, though by the 120 s ctest timeout, not by that check:
  `tools/mutate.py`, 2026-12-13), and afterwards every client is served again, names
  resolve, the lease is held and pools, connections, timers and tasks at a quiet point
  equal the earlier sample.
  It found the stack retrying blocked TCP output every millisecond for as long as the
  transmit pool or ring stayed full (120,000 scans of every connection in two minutes);
  the retry now backs off to 64 ms.
- `m1_sim_exhaustion` (every preset): eight attacker hosts run 200 slowloris
  connections (a request head one byte every 5 s) against the app's 32 connection slots
  for 150 virtual seconds, then add a spoofed SYN flood (200 a second from addresses
  nobody answers ARP for), mDNS queries and 1,000-byte pings (100 a second each) for 150
  more, while 200 clients carry on (60 s each phase and 50 clients under ASan). The app
  must stay bound and refuse what it cannot take (head timeouts; five in six flood SYNs
  or more answered with cookies, dropped or displacing half-open ones); afterwards every
  client is served again and pools, slots, timers and tasks at a quiet point equal the
  pre-attack sample (2026-12-12: 861 slowloris connections, 30,001 SYNs, 319 sessions
  served during the attack; five minutes a phase with 1,000 clients until then). First
  run: under slowloris the clients got 68 sessions through in
  ten minutes (about 3,000 normally), mDNS answered 2 of 4 queries under the query flood,
  and everything recovered. Fixed-slot servers lose to slowloris from enough addresses;
  the requirement is that it is load shed, not a failure.
  It found two neighbor-cache leaks: frames parked for an ARP resolution that the full
  cache evicted were never released, and a resolution's final give-up was never
  scheduled, so its frames waited for unrelated traffic.
- `m1_sim_week` (label `long`, run by the linux-clang CI stage): seven and a half virtual
  days with one-hour leases (360 renewals), 0.2% loss and 200 us jitter, a link flap every
  12 hours, all clients starting within one second, about 89,000 sessions. Pool, slot,
  timer and task counts sampled at quiet points on day 1 and day 7 must be equal; one
  DISCOVER in the whole run. Under ASan (`sanitized`) the same days, flaps and renewals
  with 300 clients (about 27,000 sessions): the run's time is the clients' traffic. Alone
  at a load of 1 to 2: 14 s on linux-gcc, 7 s on linux-clang, 18 s on linux-asan.
- `m1_sim_idle` and the boards' `_idle`: an idle app (lease far from renewal, name
  announced, no clients) for ten virtual minutes; what wakes it must be its board's polls
  and nothing else: none on virtio-net and the Intel NICs (link changes interrupt), 60 a
  minute on the GEM (the PHY), 720 on the Pi boards (the ECM device reads the function's
  interrupt endpoint every 100 ms and the supervisor checks it every 250 ms; they fall
  together twice a second), 48 on Hyper-V (NetVSC looks for a host that fell silent).
- `m1_sim_port` and the boards' `_port`: a segment port that fails
  (`sim::packet_port::fail()`) under the board's bridge and under the flood's drain; each
  failed receive is counted and waited out (`port_retry`, so about 100 a second, not a
  spin, which a forked child's alarm would catch), and each frame sent to it is dropped
  and counted (`sim/host.hpp`'s `port_failures`).
- The boards' twins (`m1_sim_e1000e`, `m1_sim_igb`, `m1_sim_gem`, `m1_sim_rpi_3b`,
  `m1_sim_rpi_zero_2w`, `m1_sim_rpi_3b_lan` for the 3B's LAN9514 build, `m1_sim_hyperv`,
  with its host's scenarios in `m1_sim_hyperv_host`; CMake's
  `m1_sim_board`) run what depends on the device path: the
  fault matrix (with the link flap through the board's link path: an interrupt, the
  PHY poll, ECM's notification; no vouched row where the device vouches for no
  checksum), `/stats` with the board's own groups, `_idle`, `_port`, the shortages of what the
  driver touches (`_exhausted_transmit_buffer`, `_receive_swap`, `_device_transmit_ring`,
  `_application_pages`, and `_request_arena`, which each board's host routes;
  `_device_receive` on the Intel NICs, `_usb_request_pool` on the Pi
  boards with CDC-ECM; the LAN9514 build has neither that nor `_device_transmit_ring`),
  each followed by a link flap that must reach DHCP and mDNS (a DHCP reboot and an mDNS
  reprobe), and `_long`: 60
  virtual hours with three flaps and 200 clients (8 hours, two flaps and 20 clients on
  the Pi boards, whose USB model moves a packet a pass and wakes 12 times a second), pools,
  slots, timers and tasks equal at the two samples. What stays with the virtio twin does
  not depend on the device: the app's own pools (connection, response, mDNS, DHCP,
  reassembly, segmentation), slowloris and the floods (the stack's and
  the app's load shedding), the week, and the bulk services' timeouts and accept errors.
  (The Pi twins' full-timer-heap row, which found the USB path's waits spinning while
  the heap stayed full, finding P13B-C1 in `plan/done/phase-13b-emulated-devices.md`,
  went with decision 0093.) Each Pi twin loses its function on the bus
  and gets it back (`_usb_loss`: unplugged from the hub's port on the 3B, from the root
  port on the Zero 2 W; the supervisor tears it down and brings it back, the link goes
  down and up to DHCP and mDNS, the clients are served again), the LAN9514 build
  (`m1_sim_rpi_3b_lan_usb_loss`) included. Every twin runs the images' 30 s counter dump
  (`report.hpp`'s `every()`): `_idle` counts it, and each shortage checks that it goes on
  afterwards (with `while (co_await ex.sleep_for(...))` it ended at the first refused
  timer: finding P13B-C2). The twins' full heap takes a slot a timer frees before any
  task runs, so no task keeps one. The 3B twins also hold the SD slot (the SDHCI
  and card models): `_usb` checks the boot read, `_no_card` an empty slot. Alone on
  linux-gcc the rows take 2 to 9 s and the Pi `_long` 10 s (Zero 2 W, the LAN9514 build)
  to 30 s (the 3B with CDC-ECM) at load 16 on 2026-12-13; the GEM's `_long` 11 s.
- `tests/interop_test.py <kind> <target> [--netem|--netem-only 1|2]`
  (`interop_linux_sockets`, `interop_linux_tap`, `interop_uefi`, and the impairment rows
  alone, three to a test, as `interop_linux_tap_netem_1`/`_2` and
  `interop_uefi_netem_1`/`_2`, split so that each test stays under a minute; label
  `interop`): the same compositions against
  other implementations. BusyBox udhcpd serves DHCP with 30 s leases (renewed during the
  test); Avahi (avahi-daemon on a private D-Bus in a mount namespace,
  `tools/netns/avahi_shim.c`) resolves `vtr.local`; wrk drives HTTP with 16 keep-alive
  connections and must see no errors; chargen downloads (checked against RFC 864) and
  discard uploads run with the Linux peer's SACK, timestamps, ECN and window scaling
  toggled; with `--netem` (TAP and image), `tc netem` delay, loss, duplication,
  corruption and reordering on the TAP in both directions (ingress through an ifb
  device), each row resolving, serving and moving 2 MiB each way. First run
  (2026-12-07, debug build, under load): every row passes; the numbers it prints are
  for the record, not criteria.
- `m1_footprint_linux`, `m1_footprint_tap`, `m1_footprint_uefi`: the cross-linkage gates
  (no native stack, driver, DHCP or platform code in the sockets build; no io_uring code in
  the image; no streaming HTTP or date code in the image). `m1_footprint_uefi_e1000e` and
  `m1_footprint_uefi_igb` (and their `_test`): each Intel image runs on the UEFI web host
  and holds its own chip and neither the other nor virtio-net (nor, in the test images,
  virtio-net's segmentation pool); `m1_footprint_uefi` forbids the Intel driver and
  `uri`'s full parse (`parse_authority`, `parse`: the router splits an
  absolute-form target with `uri::split_absolute_target`).

The simulated twin found two bugs the TAP and QEMU tests had not: a peer advertising a
tiny MSS made the server send one byte per segment and hold connection slots for minutes
(now `tcp::config::min_mss`, 64), and a connection reset while waiting in the accept
backlog made `accept` report `canceled`, which ended the HTTP accept loop for good (now
`connection_aborted`). The interoperability test found three more: the response to the
1,000th request on a connection did not say `Connection: close`, a listener's half-open
budget (then 8) let 16 clients reconnecting together evict each other, and connections
completing while the accept backlog was full were not queued until they sent something.

Boot-to-ready on QEMU/KVM (2026-12-06): firmware about 5.5 s, platform 50 ms, DHCP bound at
about 9.5 s after power-on (dnsmasq checks the offered address before offering), mDNS
serving about 3 s later. The image prints these milestones on the serial console and
counters every 30 s.
