# examples

Examples that compose several libraries. An example that exercises one library lives in that
library's own `examples/` directory.

- [`contour-wav`](contour-wav/README.md): bounded WAV-to-WAV processing,
  continuous bass/treble/strength and extra peaking bands via a text configuration.

- [`web-app`](web-app/README.md): the M1 application. It configures itself with DHCPv4,
  answers mDNS for its name, and serves an HTTP response (and, in its TLS builds, HTTPS)
  with a greeting and its uptime. One application source (`app.hpp`), several
  composition roots; its README lists each entry file and the images it builds:
  - Linux process on io_uring kernel sockets (the OS owns the address, so no DHCP);
  - Linux process running the native TCP/IP stack on a TAP device, for development and
    debugging of the no-OS path;
  - bootable UEFI images on QEMU (x86-64 and AArch64), over virtio-net or the Intel NICs;
  - arm64 kernel images on QEMU: `xlnx-zcu102` over the Cadence GEM, and the Raspberry
    Pi compositions on `raspi3b` (built in `platforms/rpi-3b` and `platforms/rpi-zero-2w`);
  - the simulated twin (`sim/`), run in ctest with fixed seeds and link faults.

- [`https`](https/README.md): the `http` server and client over `tls-stream` on io_uring
  kernel sockets, with a simulated twin and the curl, OpenSSL, tlsfuzzer and testssl.sh
  interoperability tests.
- [`hosted-http-client`](hosted-http-client/README.md): `http::client` on io_uring kernel
  sockets.
- [`multicore-http`](multicore-http/README.md): one pinned executor per core, SO_REUSEPORT
  listeners, cross-core messages through rings with doorbells (decision 0029).
- [`multiqueue-echo`](multiqueue-echo/README.md): a bootable UDP echo image (x86-64 and
  AArch64) whose every core serves its own virtio-net queue pair (decision 0037).
- [`multiqueue-http`](multiqueue-http/README.md): per-core stacks on one address over
  multiqueue virtio-net, frames steered to the core that owns their flow; bootable image
  and simulated twin.
- [`sntp-tool`](sntp-tool/README.md): SNTP query and serve on io_uring, and the chrony
  interoperability test.
- [`reverse-proxy`](reverse-proxy/README.md): an HTTP server whose handler forwards each
  request upstream with `http::client`, bodies in pieces without an intermediate copy.
- [`storage-demo`](storage-demo/README.md): a bootable image that reads its own ESP over
  virtio-blk, runs the block contract on a GPT partition and writes a FAT16 partition the
  host then checks with `fsck.fat`.
