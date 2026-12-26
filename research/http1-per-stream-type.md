# HTTP/1.1's server compiled once per stream type: what it costs and what it gives

- **Observed:** 2026-12-25, vtr at commit c55a68def, Clang 20, kvm-x86_64 (-O2):
  hello_web.efi 1,815,040 bytes, hello_minimal.efi 356,864.
- **Sources:** `libraries/net/http/include/vtr/http/server.hpp` and its `detail/` bodies,
  `platforms/web-host/common/include/vtr/web_host/detail/https_server.hpp` (`run_plain`,
  `run_tls`), `alt_svc.hpp` beside it, `libraries/io/async-io/include/vtr/io/legacy.hpp`;
  decisions 0054 and 0106 for the erased stream they name (`io::any_stream`, not built).
- **Reproduced:** yes, by the prototype commit "Prototype: one HTTP/1.1 server for both
  ports" on the branch worktree-agent-a0cf4ae78432097eb (not on main). Bytes are the
  image's, from its symbol table and sections. Instructions are callgrind's, of a hosted
  Clang 20 -O2 build of the same libraries (the prototype commit's program,
  stream_type.cpp): one connection of the native stack, a client made of frames, only the
  server's step counted, 2,000 requests less one. Counts do not depend on the machine's
  load; no time was measured.

## Question

The showcase's table says of HTTP/1.1: "its server and parser, compiled twice: over TCP
and over TLS". Is it so, is it because the stream is not type-erased, and is anything
gained by it?

## What is compiled twice

| Code in hello_web | over TCP | over TLS | once |
|---|---|---|---|
| `http::connection`, the server | 44,061 | 44,507 | |
| the parser: `head_parser`, `chunked_decoder`, trailers, prepared heads, reasons | | | 11,580 |
| `web`'s and the host's streamed-handler glue, named by the server's body and response types (in the Web framework, Runtime and "Other code" rows) | 6,862 | 6,862 | |

The server is compiled twice and the parser once. HTTP/2 is there once (TLS only), HTTP/3
once; the glue exists four times, once for each of the four servers. A true sentence for
the table: "its server, compiled twice, over TCP and over TLS; its parser, once".

## Why

Two template arguments of `http::connection<Stream, Timers, Handler, Frames>` differ, not
one:

- `Stream`: `legacy_stream<net::tcp6_stream>` or `legacy_stream<tls::stream<...>>`.
- `Handler`: `announced_handler<H>` on the plain port, `h3_announced_handler<H>` on the
  TLS port. The second adds an ALTSVC text that only HTTP/2 reads.

Erasing the stream alone therefore saves 512 bytes; giving both ports one handler type
alone saves none; the two together save 73,216.

The server needs the stream's type in few places: `read` in `read_more` and `watch_peer`,
the write in `io::send_owned` (and `io::write_all`, `io::write_all_gather` for borrowed
bytes), `shutdown_write`, `close`, `abort`, and the peer's address for a handler that
asks. All else depends on it only by standing inside the class template: of 62 compiled
functions of the class that both sides have (a coroutine's resume and destroy parts
counted apart), 24, 8,991 bytes a side, are the same but for addresses, and most
coroutines have the same size to the byte.

## What is gained

Nearly nothing. Of the server's machine code, 540 of 41,337 bytes over TCP and 949 of
41,783 over TLS come from a stream's code (`llvm-symbolizer --inlines`): the wrapper that
turns throws into codes, handle checks, the start of TLS's read task. TCP's `await_ready`,
`await_suspend` and `await_resume` are compiled functions of `netstack`, called; TLS's
read and write are tasks with frames of their own, 3 a request.

The gain that is real does not come from the stream's type: Clang puts every coroutine of
a connection, down to the send, into one frame, so a buffered request over TCP allocates
none. With an erased stream it still does.

## The alternatives

(a) is a stream of two pointers: the stream and a constant table of its functions. Its
awaiter holds the stream's own awaiter in place (160 bytes), so no operation allocates. It
is used only by `https_server`, which always serves both ports; one handler type for both.
(b), the parts that touch no stream moved to a base class, was not written by hand: the
linker's folding of identical functions (`--icf=safe`) does the same to the functions that
are the same today, and the difference between folding with and without (a) is what it
finds in HTTP/1.1.

| | today | (a) erased, one handler type | (b) shared plain parts |
|---|---|---|---|
| hello_web.efi | 1,815,040 | 1,741,824 (-73,216, 4.0%) | about -15,900 |
| - of it code | 1,340,650 | -49,968 | |
| - read-only data | 146,792 | -15,232 | |
| - unwind tables | 181,960 | -8,108 | |
| - function names | 79,064 | -46 | |
| HTTP/1.1's row | 101,694 | 57,094 | |
| hello_minimal.efi | 356,864 | 356,864, every section the same | not measured |
| a connection's frame, TCP | 12,288 | 13,968 | as today |
| a connection's frame, TLS | 13,336 | 14,160 | as today |
| - the pool's block for either | 14,336 | 14,336 | 14,336 |
| frames a request, TCP / TLS | 0 / 3 | 0 / 3 | as today |
| instructions, 17-byte answer, TCP | 9,681 | 9,779 (+1.0%) | as today |
| the same, TLS (AES-128-GCM, AES-NI) | 15,315 | 15,261 (-0.4%) | as today |
| instructions, three flushed pieces, TCP | 19,164 | 19,355 (+1.0%) | as today |
| the same, TLS | 33,191 | 32,768 (-1.3%) | as today |

"As today" for (b) is reasoned, not measured: the shared functions are already called out
of line. The instructions include the stack's receive and transmit, which are more than
half of a TCP request (HTTP itself is about 2,800 of the 9,700), but not a router, an
event log or a device, so in hello_web the shares are smaller. TLS gets cheaper because
the erased write replaces `io::write_all`'s coroutine by a plain awaiter.

An image with one of the two ports has nothing to erase: `http::serve` keeps the stream's
own type, and hello_minimal does not change.

## Folding in the linker

`--icf=safe` alone, one linker flag, takes hello_web.efi to 1,746,432 (-68,608) and
hello_minimal.efi to 354,304 (-2,560); with (a), hello_web.efi is 1,689,088 (-125,952). It
folds few of HTTP/1.1's functions, because lld never folds one that has an exception
table. Of the 52,231 bytes of code it removes, 34,479 are in `vtr::tls`: the handshake is
a template over the cipher suite, so its code for AES-128-GCM and for ChaCha20-Poly1305 is
the same, both with SHA-256. Keying those functions by the hash would save that without
the linker. Folding's price is that a stack trace names the function that was kept: 21 of
the 96 functions folded have another name than the one kept (1,888 bytes). An image linked
so was not booted.

## Recommendation

Do (a): 4.0% of the image for at most 1% of a small request's instructions over TCP, and
none over TLS. Keep `Stream` a template parameter of `http::connection`; the choice is
`https_server`'s alone, so that a program with one kind of stream pays nothing. (b) gives
a fifth of it for a larger change.

What the real work would hold, about one worker's batch:

- the erased stream in `async-io` (about 200 lines), through the shared stream contract
  suite over the simulated, TCP and TLS streams, with cancellation and destruction in each
  state;
- `write_owned` over a stream without one: the prototype relies on TLS taking the whole
  region unless canceled. The library must loop, or state that as a requirement;
- `write_gather`: the prototype has none, so borrowed bodies over TCP would go out in more
  than one write. hello_web has no such call; the library needs the operation;
- one handler type in `https_server`, also for a host with `web::h2` and no `web::h3`,
  whose two ports differ by `announced_handler<H>` and `H`;
- the frame budgets: a TLS connection's frame is 168 bytes below the 14,336-byte block's
  end, so any growth takes the next block (16,384);
- the same measurement on qemu-aarch64, and the showcase's table.

Independent of it, and as large: TLS's functions keyed by the hash, not by the suite.
