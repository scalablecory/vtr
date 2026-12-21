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

## Trial costs

Base against a trial that always waits. Clang; an image's numbers are its ELF's and its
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
