# tests

Tests that span libraries. Unit, property, simulation and fuzz tests for a single library
live with that library (`libraries/<area>/<name>/tests/`, `fuzz/`); the simulated twins of
compositions live with the composition (`examples/<name>/sim.cpp`, or the directory
`examples/web-app/sim/`); standards conformance
is tracked in the compliance matrices (`research/protocols/compliance/`), each row naming
the test that proves it.

- `freestanding/`: built under every freestanding profile (`VTR_FREESTANDING`).
  `probe.cpp` compiles the freestanding-capable libraries without a hosted runtime, and
  `fat_probe.cpp` and `exfat_probe.cpp` every member of a FAT and an exFAT volume, on 32-bit
  profiles too;
  `link_probe.cpp` links every compiled portable library and driver in whole against the
  profile's platform runtime (no section garbage collection), so a missing runtime symbol
  fails in the library's own phase (`freestanding_link_probe_qemu`). `driver_options.cpp`
  instantiates `sdhci` with its options and `dwc2` in the same image, so that they compile
  for the 32-bit profiles, which have no other user of them. `unwind_frames.cpp` (x86-64,
  AArch64 and RV32 profiles; the one file built with `-fexceptions`) runs the `unwind`
  library on real frames: a backtrace, a two-phase raise through compiler-emitted landing
  pads, a forced unwind and an unhandled raise (`unwind_frames_qemu`).
- `interoperability/`: differential tests against independent implementations.
  `tcp_differential.cpp` compares the native TCP with Linux's through a TAP device (ctest
  `tcp_differential_netns`, in a network namespace): the M1 feature set, and timestamps
  and PAWS, SACK and D-SACK, ECN; each scenario over IPv4 and IPv6. `tcp_with_linux.cpp`
  (ctest `tcp_with_linux_netns`) connects the two: while either end leaves an upload
  unread, the answers go on and nothing is sent twice, and a reset arrives.
  `fat_exfat_format.cpp` (`fat_exfat_format_test`) formats a device with `fat` or `exfat`
  over a volume of either, whole and cut at each write, and mounts what is left with both,
  before and after a repair: one finds a volume at most, the old one whole or an empty
  one. `whose_disk.cpp` (`whose_disk_test`) puts a partition table of either kind, a FAT
  volume and an exFAT volume over each other and over a blank disk, whole and cut at each
  write, and asks every reader: the new owner alone finds the disk, or after a cut at most
  one.
- `consumer/`: vtr in a project of someone else's, copied out of the repository, then
  configured, built and run (`consumer_include`, `consumer_subdirectories`,
  `consumer_package`), and programs with a page source of their own
  (`consumer_own_pages`). `consumer_traced` is throw-trace's guide's project, whose
  program prints where it threw. `consumer_every_library` configures a project that
  requires all that a hosted build has, fails on a target that is no library, and compiles
  every public header that runs here, in one file, with the compiler's extensions on
  (CMake's default) and off; the `windows-clang` preset configures it too, for what the
  registry lists for Windows. Mutations: `consumer/mutations.json`.
  `include/CMakeLists.txt` is the text shown in `libraries/USAGE.md`, and the files of
  `first/` (`consumer_first`) are those shown in the root `README.md`.
- `hello-minimal/`: `minimal.cpp` (`hello_minimal`), hello-web's plain routes with no host
  option, built on the Linux and UEFI web hosts (decision 0108 item 31). Its
  `hello_minimal_footprint_no_<part>` gates prove that an application asking for none of
  hello-web's parts (TLS, the X.509 writer, HTTP/2, mDNS, IPv6, NTP, the event log, the
  display, traces, the test services, a fetcher) links none of their code. Its image keeps
  the function-name table that every VM image carries, so a panic names its frames: 22,036
  bytes of the kvm-x86_64 `.efi`'s 382,464, and 1,824 bytes of `.text` that read it
  (`hello_minimal_footprint_trace_names`).
  `sourceless.cpp` (`hello_sourceless`) has the error page compiled without source lines:
  `hello_sourceless_footprint` and `hello_sourceless_no_source` find neither what shows
  them nor their text in it. `inlined.cpp` (`hello_inlined`) has short handlers that
  throw, two of them the same type and one through a helper; `hello_inlined_linux` and
  `hello_inlined_qemu` find each on the error page by its name, place and source line.
  Mutations: hello-web's list.
- `integration/`: `netns_probe.py`, the check that a machine can build the M1 test
  network without root (user and network namespace, TAP, dnsmasq, QEMU on the smoke
  image); `tools/ci.sh` runs it. The QEMU and namespace tests of the compositions are
  registered with the compositions themselves.
- `windows/`: the layers above the sockets over Windows' completion port
  (`hal/windows/iocp`), their sources as they are. `include/` gives the names of
  `vtr::uring` to `vtr::iocp`, so the HTTP client, the HTTPS examples (HTTP/1.1 and
  HTTP/2) and QUIC's `hq.cpp` compile for Windows without an edit and run their
  `--self-test`, and `integration/http_failure_test.cpp` compiles and runs there too.
  `layers_test.cpp` (`iocp_layers_test`, 9 cases) runs DNS, NTP and DHCP, and
  `quic_test.cpp` (`iocp_quic_test`, 3 cases) QUIC with TLS, each also under a flood of
  port unreachables. Mutations: `windows/mutations.json`. `loop_bench.cpp`
  (`windows_loop_bench`) measures an idle pass of the event loop over the port.
  `guarded_programs.py` (`windows_programs_guarded`) reads the build and names each
  program that links `iocp` without the guard against listening where other computers
  reach it, or `x509-windows` without the guard against asking this computer's own engine
  for a certificate chain.
- `wasm/`: `answers.cpp` prints digests of what `fmath`, `color`, `charconv` and `theme`
  answer for thousands of inputs, and the colors of one theme. Each hosted Linux preset
  runs it as a program (`wasm_answers_native_runs`) and the preset `wasm` in a headless
  browser (`wasm_answers_test`), both against `answers.txt`, so all of them agree bit for
  bit. After a change that is meant to change an answer, write the file anew with
  `tools/usage/run_example.py --write tests/wasm/answers.txt --` and the built program,
  and look at which lines differ.

A new kind of cross-library test gets its directory here when its first test is written.

`audio-model/` contains a test-only executable model of the proposed audio/filter
contracts and high-precision circuit fixtures. `contour_model_test` verifies
software feasibility using the independently shipped `signal-filter` kernel;
its frame/stream/crossfade adapters remain test-only. It does not implement the
generic streaming framework or establish ZO fidelity.

The same target additionally checks allocation-free composition of the public
WAV/conversion/design/cascade components. The runnable file processor and its
shared memory-I/O twin live in `examples/contour-wav/`.
