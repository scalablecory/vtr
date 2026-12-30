# examples

Examples that compose several libraries. An example that exercises one library lives in
that library's own `examples/` directory.

- [`contour-wav`](contour-wav/README.md): bounded WAV-to-WAV processing,
  continuous bass/treble/strength and extra peaking bands via a text configuration.
- [`contour-windows`](contour-windows/README.md): Contour as a DLL for Windows' audio engine,
  which has not loaded it yet; built and tested by the `windows-clang` preset alone.

- [`web-app`](web-app/README.md): the M1 application. It configures itself with DHCPv4,
  answers mDNS for its name, and serves an HTTP response (and, in its TLS builds, HTTPS)
  with a greeting and its uptime. One application source (`app.hpp`), several
  composition roots (Linux sockets, Linux TAP, UEFI, arm64 kernel images) and their
  simulated twins (`sim/`); every build is a row of its README's
  [build table](web-app/README.md#builds).

- [`hello-web`](hello-web/README.md): the one-screen REST hello world on `web`, built by
  `vtr_app` as a Linux process, a UEFI image and a simulated twin; `/now` fetches by name.
- [`fridge`](fridge/README.md): a device that reports its temperature to a web server, by
  name: one program on Linux, on Windows, on a PC without an operating system and in a test.
- [`plant-pot`](plant-pot/README.md): a plant pot in the network, whose program runs on a
  Linux computer first and then, with one line changed, on a PC with nothing else on it.
- [`every-core`](every-core/README.md): a program on all processor cores of a PC without
  an operating system, at one address and one port (decision 0289).
- [`clipboard`](clipboard/README.md): a clipboard for everybody in a network, as a virtual
  machine of Hyper-V with nothing else on it.
- [`theme-studio`](theme-studio/README.md): a static page that makes a color theme with
  `vtr::theme`, compiled to WebAssembly, and writes the C++ for it.
- [`website`](website/README.md): the project's website for GitHub Pages: hello-web's
  program beside its recorded screen, the theme studio, Contour, the libraries, the boards.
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
- [`collector`](collector/README.md): the device-reading collector written first as the
  application framework's target; its specification, routes and framework asks are in its
  README, and its source is not built yet.
- [`storage-demo`](storage-demo/README.md): a bootable image that reads its own ESP over
  virtio-blk, runs the block contract on a GPT partition and writes a FAT16 partition the
  host then checks with `fsck.fat`.
