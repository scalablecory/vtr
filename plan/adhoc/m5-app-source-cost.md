# Buffer sources in the web application, its hosts and the images

Base 20264058. The policy is [decision 0122](../../design/decisions/0122-http-buffer-sources.md);
the library's own costs are in [m5-http-source-cost.md](m5-http-source-cost.md).

## The roots

Every one is on one executor and one core. The server settings are `http::server_config`'s
defaults: `idle_timeout`, `body_timeout` and `write_timeout` 30 s each. "Pages" is the system
page heap (`alloc::pages`): chunks from mmap on Linux, from the platform's memory in an image.

| Root | Listener | Request, response buffers | Pages from | Executor, pools | Serves |
| --- | --- | --- | --- | --- | --- |
| web host, Linux (`linux/include/vtr/web/app.hpp`) | `uring::legacy` TCP, dual-stack with `web::ipv6` | paged 16384, 4096 | pages | executor in `run_with`, drained before it goes; pools global | HTTP, or HTTPS beside it |
| web host, UEFI (`uefi/src/host.cpp`, `uefi_services.hpp`, `uefi_https.hpp`) | `net::legacy` TCP, dual-stack with `web::ipv6` | paged 16384, 4096 | pages | static, the image's life | HTTP, or HTTPS beside it |
| web host, simulated (`sim/include/vtr/web/app.hpp`) | as UEFI's, simulated network | fixed 16384 x 8, 4096 x 8 | none | the test's executor; pools in the application's bundle | HTTP, or HTTPS beside it |
| web app, Linux sockets (`linux_sockets.cpp`) | `uring::legacy` TCP | paged 16384, 4096 | pages | executor in `main`, drained; pools global | HTTP; HTTPS in the TLS build |
| web app, TAP (`linux_tap.cpp`) | `net::legacy` TCP | paged 16384, 4096 | pages | as above | HTTP; HTTPS in the TLS build |
| web app, UEFI (`uefi.cpp`) | the UEFI web host's | the UEFI web host's | pages | the UEFI web host's | HTTP; HTTPS in the TLS build |
| web app, kernel GEM (`kernel.cpp`) | `net::legacy` TCP | paged 16384, 4096 | pages | static | HTTP |
| web app, Raspberry Pi 3B and Zero 2 W (`rpi_app.hpp`) | `net::legacy` TCP | paged 16384, 8192 | pages; the twin's refusing ones | static; pools in the composition | HTTP |
| web app's twins (`sim/board_nic`, `board_gem`, `board_rpi`) | `net::legacy` TCP | paged, the board's sizes | one refusing allocator per host | the host's executor and pools | HTTP; HTTPS in one twin |

What an empty pool does in all of them today:

- **Request pool:** the connection answers 503 at once from a response buffer and closes,
  counted in `no_buffer`. An HTTP/2 connection already waits, trying again every
  `accept_backoff` (100 ms) until `idle_timeout`.
- **Response pool:** a buffered response is a 503 built in the request's buffer; a streamed
  write fails.
- The bulk services (`web::test_services`, the web app's test builds) take buffers from the
  request pool too, so their releases also publish.

## What landed

`web::buffer_waits`, off by default, on the three web hosts (decision 0123), and
`web_app_linux` and `web_app_linux_tls`, which always wait. The TAP, kernel GEM, Raspberry
Pi and UEFI builds of the web application do not select it.

**Not selected** (`footprint.py diff --symbols --base 5ec933bd`, the commit before the
option). Every section of every image is the same size:

| Program | Preset | Symbols whose size differs |
| --- | --- | --- |
| `hello_web` | kvm-x86_64, qemu-aarch64 | none |
| `hello_minimal` | kvm-x86_64 | none |
| `hello_minimal` | qemu-aarch64 | the service set's constructor, 668 to 664 bytes |
| `web_app_uefi` | kvm-x86_64 | none |
| `web_app_uefi_tls` | kvm-x86_64, qemu-aarch64 | one throwaway certificate, a byte longer (made anew in each build tree) |
| `web_app_kernel`, `web_app_rpi_3b` | qemu-aarch64-kernel | none |
| `web_app_tap` | linux-clang | none |

The Linux web host's programs do change: the server's settings moved from the `serve`
coroutine's frame, which ended while draining connections still read them, into the server.
`hello_web` is +128 bytes of text, `hello_minimal` +0 (-7 bytes of symbols).

Against 20264058 the images also have the native read's change (`read_awaiter::await_resume`,
781 to 668 bytes; text -112 on kvm-x86_64).

**Selected**, Clang, against 5ec933bd. The two hello programs were measured with the option
added to their `run` call for the measurement alone:

| Program | text | rodata | data | bss | .efi | Connection task's frame |
| --- | --- | --- | --- | --- | --- | --- |
| `hello_minimal`, kvm-x86_64 | +7,968 | +3,440 | +176 | 0 | 337,920 to 350,720 (+12,800) | 7,720 |
| `hello_web`, kvm-x86_64 | +21,760 | +6,656 | +240 | +4,096 | 1,436,672 to 1,470,464 (+33,792) | plain 17,360; TLS 21,048 |
| `web_app_linux`, linux-clang | +8,624 | +3,120 | -152 | +448 | | 6,896 |
| `web_app_linux_tls`, linux-clang | +14,432 | +6,192 | -104 | +432 | | plain 7,512; TLS 8,520 |

## Tests

- `hello_web_waits_twin` (13 cases) and `hello_web_waits_plain_twin` (11): linux-gcc,
  linux-clang, linux-asan. `hello_web_waits_linux` and `_plain_linux`: the same presets.
- `hello_web_waits_qemu` and `_plain_qemu`: kvm-x86_64 (54.0 s, 18.6 s), qemu-aarch64
  (58.8 s, 24.1 s).
- `m1_sim_waits`, its `_every_fault` row and its two shortages: linux-gcc, linux-clang,
  linux-asan.
  Two minutes with the request pool empty: 96 timeouts, `no_buffer` unchanged; with the
  response pool empty, 32 and unchanged. The ordinary twin refuses 1,141 in the first case.
- examples/hello-web/tests/waits_mutations.json (removed by 11b's L1): 10 of 10 killed.

A response's wait that runs out is tested in the twins alone: waiting is FIFO and a client
holds a response buffer for 30 s at most, so real clients cannot starve one for the 60 s
its deadline takes. The web application's own process is not run out of memory: its pools
draw on the system's pages, and its twin stands for it.

## Trial costs

From before the option was built, to choose its default. Base against a trial that always
waits. Clang; an image's numbers are its ELF's and its
`.efi` file's. The frame is the connection task's whole block (`serve_with`'s `run`,
`run_plain`, `run_tls`), with the size class the default pool gives it.

| Program | text | rodata | data | bss | .efi | Largest connection frame |
| --- | --- | --- | --- | --- | --- | --- |
| `hello_minimal`, linux-clang | 86,427 to 94,395 (+7,968) | +3,072 | +192 | +432 | | 5,376 to 7,440 |
| `hello_minimal`, kvm-x86_64 | 257,227 to 264,939 (+7,712) | +3,472 | +208 | 0 | 337,920 to 350,720 (+12,800) | 5,712 to 7,720 |
| `hello_web`, kvm-x86_64, plain port only | 1,075,265 to 1,086,129 (+10,864) | +3,536 | +224 | +4,096 | 1,437,184 to 1,454,592 (+17,408) | plain 11,656 to 17,360; TLS 14,056, unchanged |
| `hello_web`, kvm-x86_64, both ports | 1,075,265 to 1,096,657 (+21,392) | +6,656 | +272 | +4,096 | 1,437,184 to 1,469,440 (+32,256) | plain 11,656 to 17,360; TLS 14,056 to 21,048 |

- `hello_web`'s waiting connection is over 16,384 bytes on both ports. The default pool then
  gives it a 20,480-byte block (plain, 12,288 before) or a 24,576-byte one (TLS, 14,336
  before): 8 and 10 KiB more per connection. The pool's buckets go to 32 KiB.
- 5,488 of those bytes are `response_stream::finish`, which awaits `wait_response` from
  three places (1,256 bytes each).
- The HTTPS server with the sources' branch compiled but not selected: `hello_web` and
  `hello_minimal` on kvm-x86_64 have every symbol, section size and frame of the base.

## What publishes a release

A lease of the request or the response pool given back, on every host: one signal for
both, since a slab one gives back may be the pages the other was refused. Nothing else.
The page heap (`page_heap`, `chunk_page_heap`) has no release hook, so pages given back by
the other pools, the TCP buffers, the request arenas, the coroutine frames, the TLS slots
or the platform are not published.

So a connection can wait to its deadline although pages came back: when its pool was
refused pages, no request or response buffer is given back in that time, and what freed
the pages was something else. A twin that lifts its refusal must publish by hand.
