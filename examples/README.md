# examples

Examples that compose several libraries. An example that exercises one library lives in that
library's own `examples/` directory.

- [`smartvektor-wav`](smartvektor-wav/README.md): bounded WAV-to-WAV processing,
  continuous bass/treble/strength and extra peaking bands via a text configuration.

- [`web-app`](web-app/README.md): the M1 application (Phase 6, done). It configures itself
  with DHCPv4, answers mDNS for its name, and serves an HTTP response with a greeting and
  its uptime. One application source, three composition roots:
  - bootable image on QEMU, using VirtIO-net and the native TCP/IP stack;
  - Linux process on io_uring kernel sockets (the OS owns the address, so no DHCP);
  - Linux process running the native TCP/IP stack on a TAP device, for development and
    debugging of the no-OS path.

- [`hosted-http-client`](hosted-http-client/README.md): `http::client` on io_uring kernel
  sockets (phase 7).
- [`multicore-http`](multicore-http/README.md): one pinned executor per core, SO_REUSEPORT
  listeners, cross-core messages through rings with doorbells (phase 7, decision 0029).
- [`multiqueue-echo`](multiqueue-echo/README.md): a bootable UDP echo image (x86-64 and
  AArch64) whose every core serves its own virtio-net queue pair (phase 8, decision 0037).
- [`multiqueue-http`](multiqueue-http/README.md): per-core stacks on one address over
  multiqueue virtio-net, frames steered to the core that owns their flow; bootable image
  and simulated twin (phase 9).
- [`sntp-tool`](sntp-tool/README.md): SNTP query and serve on io_uring, and the chrony
  interoperability test (phase 7).
- [`reverse-proxy`](reverse-proxy/README.md): an HTTP server whose handler forwards each
  request upstream with `http::client`, bodies in pieces without an intermediate copy
  (phase 7).
- [`storage-demo`](storage-demo/README.md): a bootable image that reads its own ESP over
  virtio-blk, runs the block contract on a GPT partition and writes a FAT16 partition the
  host then checks with `fsck.fat` (phase 12).
