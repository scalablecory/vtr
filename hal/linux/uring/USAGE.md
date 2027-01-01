# uring: Linux's sockets, files and TAP devices on one thread, through io_uring

A Linux server with two hundred connections has two hundred conversations half done. With
blocking sockets and a thread for each, the code reads well, but there are two hundred
threads and every call is a system call. With io_uring, one thread puts its reads, writes,
accepts and connects into a ring that the kernel shares, and many of them go in with one
entry to the kernel; each conversation becomes a request in a ring and a completion to
match. With this library, a conversation is a coroutine again, and it is written for
`async-io`'s concepts: the same function runs on the native stack with no Linux under it,
and in the simulator.

What speaks for it: one thread, so nothing your connections share needs a lock; every
wait can have a time limit; running out of memory or descriptors is an answer at once,
never a wait. [vtr's HTTP server](../../../libraries/net/http/README.md), TLS, DNS and the
web app's Linux builds run over these sockets.

**The others may suit you better.**

- **For a few connections, take blocking sockets,** with a thread each. They need no
  library. We wrote the first program below that way in 55 lines, without its time limit
  (it is longer here, with its comments and the limit): under `strace -f` it made 6475
  system calls, 1800 of them on sockets and 400 to start threads, where this one made 885
  (206 entries to the ring, 201 sockets opened, 407 closed). We did not time them on a
  quiet machine.
- **[liburing](https://github.com/axboe/liburing)** is the kernel's own C library over
  the same ring, with every operation the kernel has; this one offers sockets, files and
  TAP only, and no third-party code (decision 0017). We have not compared them.
- **[Asio](https://think-async.com/Asio/)** has coroutines too, names, timers, pipes and
  signals, and runs on any system. This library does none of that, and is Linux only.

## A first program

Two hundred visitors at once, on one thread: each connects, sends its number and waits a
second at most for it to come back from an echo server, all of it through one ring:

<!-- example: examples/uring_first.cpp -->
```cpp
// Two hundred visitors at once, on one thread: an echo server and its clients over TCP on
// this machine, every read, write, accept and connect through one io_uring. At the end it
// says how many operations went through the ring and how many entries to the kernel
// (io_uring_enter) they took; opening and closing a socket are system calls of their own.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace io = vtr::io;
namespace uring = vtr::uring;

namespace {

constexpr int visitors = 200;
int answered = 0;

// Sends back whatever comes, until the visitor hangs up.
vtr::task<void> echo(uring::tcp_stream stream, vtr::buffer_pool& buffers) {
  try {
    for (;;) {
      vtr::lease got = buffers.try_acquire();
      if (got.empty())
        co_return; // no memory: hang up
      auto read = co_await stream.read(std::move(got));
      if (!read.status || *read.status == 0)
        co_return;
      auto sent = co_await io::write_all(stream, std::move(read.buffer));
      if (!sent.status)
        co_return;
    }
  } catch (const vtr::failure&) { // a reset, or a socket that failed: this visitor only
  }
}

// Gives each visitor a task of its own, until the listener is closed.
vtr::task<void> serve(vtr::exec::executor& loop, uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers) {
  for (;;) {
    auto stream = co_await listener.accept();
    if (!stream) {
      if (stream.error() == io::error::closed)
        co_return;
      // No descriptor or memory free now: wait before the next accept, so it is no spin.
      co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(10), {});
      continue;
    }
    try {
      (void)loop.spawn(echo(std::move(*stream), buffers)); // false: no memory, hung up
    } catch (const vtr::out_of_space&) { // no memory for echo's frame: hung up as well
    }
  }
}

// One visitor: connects, says its number and reads it back. True when it came back.
vtr::task<bool> heard_back(uring::ring& ring, io::ipv4_endpoint at, vtr::buffer_pool& buffers,
                           int number, io::cancel_token stop) {
  auto stream = co_await uring::connect(ring, at, stop);
  vtr::lease line = buffers.try_acquire();
  if (!stream || line.empty())
    co_return false;
  char text[16];
  const int n = std::snprintf(text, sizeof text, "%d\n", number);
  line.append({text, static_cast<std::size_t>(n)});
  auto sent = co_await io::write_all(*stream, std::move(line), stop);
  if (!sent.status)
    co_return false; // canceled, or no memory for the write
  vtr::lease back = buffers.try_acquire();
  while (!back.empty() && back.size() < static_cast<std::uint32_t>(n)) {
    auto read = co_await stream->read(std::move(back), stop);
    back = std::move(read.buffer);
    if (!read.status || *read.status == 0)
      break;
  }
  co_return back.size() == static_cast<std::uint32_t>(n);
}

int still_visiting = 0; // visits not ended yet; the last to end closes the listener

// A visit, with a second to come back in; then, if it is the last, the server's end.
vtr::task<void> visit(vtr::exec::executor& loop, uring::ring& ring, uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers, int number) {
  try {
    const bool heard = co_await io::within(loop, vtr::time::seconds(1), [&](io::cancel_token stop) {
      return heard_back(ring, listener.local_endpoint(), buffers, number, stop);
    });
    answered += heard ? 1 : 0;
  } catch (const vtr::failure& f) { // a reset, or no descriptor for its socket
    std::printf("visitor %d: %s\n", number, f.what());
  }
  if (--still_visiting == 0)
    listener.close(); // the server's accept then ends closed
}

// All the visitors at once, one task each, and the server beside them.
vtr::task<void> visit_all(vtr::exec::executor& loop, uring::ring& ring,
                          uring::tcp_listener& listener, vtr::buffer_pool& buffers) {
  for (int i = 0; i < visitors; ++i) {
    try {
      still_visiting += loop.spawn(visit(loop, ring, listener, buffers, i)) ? 1 : 0;
    } catch (const vtr::out_of_space&) { // no memory for this visitor: the others go on
    }
  }
  if (still_visiting == 0)
    co_return;
  co_await serve(loop, listener, buffers);
}

} // namespace

int main() {
  uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  uring::tcp_listener listener;
  try {
    listener = uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0},
                                           visitors);
  } catch (const vtr::failure& f) {
    std::printf("cannot listen: %s\n", f.what());
    return 1;
  }
  uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{512};
  vtr::exec::run(loop, visit_all(loop, ring, listener, buffers), ring);
  vtr::exec::drain(loop, ring); // the echoes and visits still running
  std::printf("%d of %d visitors heard their number back, on one thread\n", answered, visitors);
  const auto& stats = ring.stats();
  std::printf("%llu ring operations in %llu entries to the kernel\n",
              static_cast<unsigned long long>(stats.sqes),
              static_cast<unsigned long long>(stats.enters));
  std::printf("fewer entries than operations: %s\n", stats.enters < stats.sqes ? "yes" : "no");
}
```

<!-- output: examples/uring_first.out -->
```text
200 of 200 visitors heard their number back, on one thread
... ring operations in ... entries to the kernel
fewer entries than operations: yes
```

The counts on the second line depend on how the kernel schedules; that there are fewer
entries than operations does not. `ring.init()` sets the ring up, or returns the error
that stopped it (`io_failure` for an old kernel and for a container whose seccomp
profile forbids io_uring alike). Everything after it runs on the ring: `exec::run` runs
the executor, waiting on the ring when nothing is ready, until `visit_all` ends, and
`exec::drain` until the tasks it spawned have.

Every operation takes an `io::cancel_token` last (`connect`, `read`, `write_all`,
`accept`), and `io::within` (`vtr/io/within.hpp`) gives a call a limit by cancelling it
when the time is up. The call has to return something that can say no: a `bool`, a
`std::optional`, a `std::expected`, or an enumeration with `canceled` and `timed_out`; a
call that returns a `std::string` does not compile under it. A read gives the bytes of
that read in `*read.status`, 0 at the end of the stream; a stream closes when it is
destroyed.

The server ends when the last visitor closes the listener: `accept` then gives `closed`.
Any other refused accept (no descriptor or no memory free) is a value too, and `serve`
waits before the next, so that a failure does not turn into a spin; `io::accept_loop` is
that loop with its back-off, for a server of your own. A visitor that cannot connect or
is not answered is cut off by its limit, so the program ends whatever the kernel refuses
(with `ulimit -n 150` it ends after a second, "0 of 200").

`echo` and `heard_back` take `uring::tcp_stream`, but nothing in them is io_uring's but
the type: written as a template over `io::byte_stream`, they run on the native stack as
well ([`async-io`'s guide](../../../libraries/io/async-io/USAGE.md) does it, with visitors
who say nothing or reset).

What a write says of its bytes ([more, write or
flush](../../../libraries/io/async-io/USAGE.md#say-whether-more-is-coming)) decides when
the kernel gets it. Plain writes go when the loop has nothing else to do, in the system
call in which it sleeps, one for all that your connections wrote until then; a loop that
stays busy sends them one pass later. `io::more` does the same here. With `io::flush` the
kernel has the bytes before the call returns, so they leave although a long computation
follows at once. That takes a system call for each: flush what somebody waits for while
you do something else, and let the rest go together. The kernel may hold a short write
until the peer has acknowledged the one before, a flush too, unless `tcp_options::nodelay`
is set.

What it costs: a read, a write or an accept is an awaiter, with no frame of its own. It
takes a slot in the ring's table of operations, which grows by 16 KiB pages with the load
and gives them back, and the buffer you give it (512 bytes each here, the
`paged_buffer_pool`'s argument), which comes back in its result. A pending read holds its
buffer while the peer is silent; `tcp_exchange_stream`, over a `buffer_ring`, is the
stream whose idle connections hold none. The server's `echo` for each connection is a
frame of 464 bytes with GCC 14 and `write_all` one of 640; Clang 20 gives `echo` 264 with
`write_all` folded into it. A visitor's `heard_back` is 608 with GCC, 656 with Clang
(`write_all` inside); `uring::connect` is 368 with GCC, 240 with Clang. A full ring of
operations or no memory for a slot is `no_buffer_space` at once; calling a coroutine with
no memory for its frame throws `vtr::out_of_space`, which `serve` and `visit_all` catch
around each spawn.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Ask over UDP, with a time limit

A datagram can be lost, and the one who was asked may never answer. `ask` sends a
question and takes the first answer from that address, until its token says stop:

<!-- example: examples/uring_udp.cpp#ask -->
```cpp
// Sends the question and waits for an answer from `to` until the token says stop. Returns
// the answer's text, or nothing: the time was up, no memory was free, or the question could
// not go (no route to `to`).
vtr::task<std::optional<std::string>> ask(uring::udp_socket& socket, vtr::buffer_pool& buffers,
                                          io::ipv4_endpoint to, io::cancel_token stop) {
  vtr::lease question = buffers.try_acquire();
  if (question.empty())
    co_return std::nullopt;
  question.append("temperature?");
  auto sent = co_await socket.send_to(std::move(question), to, stop);
  if (!sent.status)
    co_return std::nullopt;
  for (;;) {
    vtr::lease answer = buffers.try_acquire();
    if (answer.empty())
      co_return std::nullopt; // an empty buffer would take the datagram into no bytes
    auto got = co_await socket.receive_from(std::move(answer), stop);
    if (!got.status)
      co_return std::nullopt; // canceled at the limit, or no slot for the receive
    if (got.status->source != to || got.status->truncated)
      continue; // somebody else's datagram, or one too long: not the answer
    const auto text = got.buffer.bytes();
    co_return std::string(reinterpret_cast<const char*>(text.data()), text.size());
  }
}
```

`io::within` gives it a limit; when the time is up it cancels the receive, which
completes `canceled`, and `ask` returns `std::nullopt`. A thermometer on this machine
answers; a port where nobody listens never does:

<!-- example: examples/uring_udp.cpp#limit -->
```cpp
const io::ipv4_endpoint thermometer_at = server.local_endpoint();
for (const io::ipv4_endpoint to : {thermometer_at, nobody}) {
  const auto answer =
      co_await io::within(loop, vtr::time::milliseconds(100), [&](io::cancel_token stop) {
        return ask(client, buffers, to, stop);
      });
  std::printf("%s: %s\n", to == thermometer_at ? "the thermometer" : "a port nobody listens on",
              answer ? answer->c_str() : "no answer in 100 ms");
}
```

Binding a port that is taken throws `state_conflict` (`address_in_use`):

<!-- example: examples/uring_udp.cpp#taken -->
```cpp
try {
  uring::udp_socket::bind(ring, server.local_endpoint());
  std::puts("the thermometer's port, bound twice");
} catch (const vtr::state_conflict& f) {
  std::printf("binding the thermometer's port again: %s\n", io::to_string(f.code()).data());
}
```

<!-- output: examples/uring_udp.out -->
```text
binding the thermometer's port again: address in use
the thermometer: 21.5 C
a port nobody listens on: no answer in 100 ms
```

A datagram from another address is not the answer, and `ask` waits on for its own; so is
one larger than the buffer, which the kernel cuts (`truncated`). The socket hears of no
ICMP error, so a port nobody listens on looks like a silent one: only the limit ends the
wait. Ask the pool before each receive: an empty buffer is not refused, and the datagram
goes into it as no bytes.

## Keep data in a file, block by block

`block_file` is a file or a block device as an `io::block_device`, the interface that
vtr's FAT and exFAT libraries and a log write to. A demo that writes to a medium writes
only where it finds its own mark, and checks it on the same open file that it writes:

<!-- example: examples/uring_disk.cpp#disk -->
```cpp
// Whether the image's first block starts with the mark; nothing when the block could not be
// read now (no memory for it). The mark says only that this program made the image: a file
// of somebody else's that starts with the same bytes would be taken for one.
vtr::task<std::optional<bool>> marked(uring::block_file& disk, vtr::buffer_pool& buffers) {
  vtr::lease block = buffers.try_acquire();
  if (block.empty()) // an empty buffer is refused (invalid_argument), not "no memory"
    co_return std::nullopt;
  auto read = co_await disk.read_blocks(0, 1, std::move(block));
  if (!read.status)
    co_return std::nullopt;
  const auto got = read.buffer.bytes();
  co_return got.size() >= mark.size() && std::memcmp(got.data(), mark.data(), mark.size()) == 0;
}

// Writes the note to block 1, on the medium when the write completes, and reads it back.
vtr::task<void> keep_note(uring::block_file& disk, vtr::buffer_pool& buffers,
                          std::string_view note) {
  vtr::lease block = buffers.try_acquire();
  if (block.empty() || block.tailroom() < disk.geometry().block_size ||
      note.size() > disk.geometry().block_size) {
    std::printf("  no memory for a block\n");
    co_return;
  }
  block.append(note);
  const auto rest =
      block.append(disk.geometry().block_size - static_cast<std::uint32_t>(note.size()));
  std::memset(rest.data(), 0, rest.size()); // a pool's buffer holds what it held before
  auto wrote = co_await disk.write_blocks(1, std::move(block), {}, io::block_write::fua);
  if (!wrote.status) {
    std::printf("  not written: %s\n", io::to_string(wrote.status.error()).data());
    co_return;
  }
  vtr::lease back = buffers.try_acquire();
  if (back.empty())
    co_return; // written, but no memory to read it back now
  auto read = co_await disk.read_blocks(1, 1, std::move(back));
  if (read.status)
    std::printf("  block 1 reads: %.*s\n", static_cast<int>(note.size()),
                reinterpret_cast<const char*>(read.buffer.bytes().data()));
}
```

<!-- example: examples/uring_disk.cpp#visit -->
```cpp
vtr::task<void> visit(uring::ring& ring, vtr::buffer_pool& buffers, const char* path) {
  try {
    // One open for the look and the write: the mark is checked on the file that is written.
    auto disk = uring::block_file::open(ring, path);
    const io::block_geometry g = disk.geometry();
    std::printf("  %llu blocks of %u bytes\n", static_cast<unsigned long long>(g.block_count),
                g.block_size);
    const std::optional<bool> ours = co_await marked(disk, buffers);
    if (!ours) {
      std::printf("  could not read its first block now: left alone\n");
      co_return;
    }
    if (!*ours) {
      std::printf("  no mark: not ours, left alone\n");
      co_return;
    }
    co_await keep_note(disk, buffers, "the kettle is on");
  } catch (const vtr::failure& f) { // a file missing, too small or forbidden; a failed device
    std::printf("  failed: %s\n", f.what());
  }
}
```

Its own image (made when absent), a file of somebody else's (the example's source) and
one that is not there:

<!-- output: examples/uring_disk.out -->
```text
uring_guide.img:
  128 blocks of 512 bytes
  block 1 reads: the kettle is on
uring_disk.cpp:
  ... blocks of 512 bytes
  no mark: not ours, left alone
missing.img:
  failed: I/O failure
```

A regular file has the block size you ask (`block_options::block_size`, 512 by default)
and as many whole blocks as it holds, a partial last block not addressable (the source's
count changes as it is edited, hence the `...`). A device node has its own block size,
which is why the buffers are 4096 bytes. `io::block_write::fua` makes the write's
completion mean that the block is on the medium (the kernel's `RWF_DSYNC`); without it,
call `flush()` before you rely on it. The one open is for writing, so a file you may only
read fails to open ("I/O failure"); a look that must not write opens with
`{.read_only = true}`, and a write to it throws `state_conflict` (`read_only`). An empty
buffer is refused (`invalid_argument`), so ask the pool first, as `marked` does.

## When it goes wrong

In the result, as values:

| You see | When | What to do |
|---|---|---|
| a read of 0 | the peer finished sending | answer what you have, or hang up |
| `canceled` | your token asked for it, or `within`'s limit | end the conversation |
| `no_buffer_space` | no slot or SQE for the operation, or the kernel short of memory | refuse at once, never wait |
| an accept's `closed` | the listener was closed | end the accept loop |
| an accept's `no_descriptors`, `connection_aborted` or `connection_reset` | out of descriptors; a client gave up before it was taken | wait a little, accept the next |
| a `send_to`'s `network_unreachable` or `host_unreachable` | no route to the address | the peer is out of reach |

Thrown, each a `vtr::failure`:

| Kind | When |
|---|---|
| `connection_failure` | reset, aborted, timed out; `connect` refused or with no route |
| `out_of_space` | no descriptor or kernel memory for a new socket (`connect`, `listen`, `bind`) |
| `state_conflict` (`address_in_use`) | `listen` or `bind` to a port that is taken |
| `state_conflict` (`not_connected`) | a write that shuts down, to a peer that reset meanwhile |
| `state_conflict` (`closed`) | a read or write pending at `close()`, or after it; a write after the shutdown |
| `state_conflict` (`read_only`) | a block write to a file opened read-only |
| `invalid_argument` | a read into a buffer with no room, an empty one included; a datagram too large; a block size or a file that `open` refuses |
| `io_failure` | another errno; a short block transfer; a missing or forbidden file |

Catch them around a whole conversation, not around each read. When the ring cannot submit
at all (`io_uring_enter` failing in a submission with anything but `EAGAIN`, `EBUSY` or
`EINTR`), it panics: operations already in the kernel may still write into their
buffers, so nothing can be failed and reused. Declare the ring first and drain before
anything is destroyed: a ring destroyed with operations pending resumes their
coroutines, canceled, after the executor and the pool are gone.

## Testing your program

Listen and bind on `127.0.0.1` with port 0, as every program here does, and ask for the
`local_endpoint()`: two tests never want the same port. Time is real in such a test, and
io_uring must be there: this component's tests are registered except under qemu-user and
on Windows, and fail in a container that forbids io_uring.

For a test without a kernel, where an hour takes no time and the network loses what you
send, write the conversation over `io::byte_stream` and run it on
[`vtr::simulation`](../../../libraries/io/simulation/USAGE.md)'s streams, or step it with
[`io::testing::scripted_stream`](../../../libraries/io/async-io/USAGE.md#testing-your-program).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It carries the web app's Linux builds: TCP and UDP in both families, the shared contract
suites for every socket, a TAP and files, and a ring that grows with its load. What a
program writes by hand around it is the loop and the text: the ring, a clock and an
executor to make, a server's end, bytes to turn into text, and a failure that does not say
which file was missing.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: a ring, a clock and
  an executor, where the program wants one loop. Wanted: `uring::loop loop;`.
- `if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here`
  breaks 2: the ring alone gives its failure as a value (`io::result`), and an old kernel
  and a forbidden one read alike, `io_failure`; the sockets throw. Wanted:
  `uring::ring ring;` that throws `unsupported` or `permission_denied`.
- `listener.close(); // the server's accept then ends closed` breaks 1: a demo's server ends by a
  count of visits that the program keeps by hand. Wanted: `io::accept_each` (`async-io`'s
  item) with a stop token.
- `std::memset(rest.data(), 0, rest.size()); // a pool's buffer holds what it held before`
  breaks 1: a block of zeros after the note is written by hand. Wanted:
  `block.append_zeros(n)`.
- `std::printf("  failed: %s\n", f.what());` breaks 2: a missing file reads "I/O
  failure", with neither the path nor the reason. Wanted: "no such file: missing.img".
- `co_return std::string(reinterpret_cast<const char*>(text.data()), text.size());`
  breaks 1: a datagram's bytes become text by hand (as in `async-io`'s item). Wanted:
  `got.buffer.text()`.
- `vtr::lease answer = buffers.try_acquire();` breaks 2: a receive into an empty buffer
  is not refused, and takes the datagram as no bytes, where a stream's read throws.
  Wanted: `no_buffer_space` from `receive_from` for an empty lease.
- "files other than as block devices (`block_file`): no byte-granular file I/O" breaks
  4: a program that reads a configuration file, or serves one, has no call here. Wanted:
  `co_await uring::read_file(ring, path, buffers)`.
- "Unix sockets, and files other than as block devices" breaks 4: a local service that
  talks over a socket file has none. Wanted:
  `uring::unix_listener::listen(ring, "/run/app.sock")`.
- Held by the release check: `tests/block_file_test.cpp`, `tests/tap_test.cpp`.
