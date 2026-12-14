# hello-web

The one-screen REST hello world: `hello.cpp` (33 lines) serves a greeting, items by id
(404 for an unknown one) and `/now`, the Date field of `example.com`'s answer fetched by
name (504 when DNS or the server does not answer in time, 502 when anything else fails).
The same file builds, through `vtr_app` (`cmake/vtr-app.cmake`), on each web host
(`platforms/web-host/README.md`):

| Build | Preset | Run it |
|---|---|---|
| `hello_web`, a Linux process on io_uring | linux-gcc, linux-clang | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.img`, a UEFI image | kvm-x86_64, qemu-aarch64 | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim`, the twin's library | hosted presets | `tools/check.py test hello_web_twin` |

Under `tools/run.py`'s QEMU serve mode (user networking) the image leases 10.0.2.15 and
its DNS server is slirp's 10.0.2.3; `/now` there is untried (the tests use the netns lab).

## Verification

- `hello_web_twin` (`sim/twin_test.cpp`): hello.cpp on the simulated host with a scripted
  DNS server and upstream: the routes; `/now`'s 200 with the upstream's Date; 502 for
  NXDOMAIN, a truncated answer, SERVFAIL and a refused connection; 504 for a silent DNS
  server and a silent upstream; four `/now` at once; three seeds of loss, duplication and
  reordering; a stop while `/now` waits (10 cases, `router_stats::no_room == 0` in each).
- `hello_web_qemu` (`tests/hello_qemu_test.py`, labels netns and qemu): the image in a
  network namespace, dnsmasq leasing the address and answering `example.com` with the
  host, where a test server answers; the routes, `/now` 200, 502 with the upstream
  stopped, 504 with dnsmasq stopped; it prints the ready time since power-on (kvm-x86_64:
  about 12 s, most of it OVMF and the DHCP address probe).
- `hello_web_serve_uefi`: `tools/run.py hello-web` in serve mode, GET /, Ctrl-C.
- Mutations: `tests/mutations.json`.
