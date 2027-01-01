# What vtr is meant to be

The owner's intent for the project, refined from what they have said; sources are at the
end. Rules and scope are elsewhere (`plan/rules.md`, `PLAN.md`).

*Refined 2026-12-22 from the owner's answers. Confirmed in conversation so far: which of
arenas, pools and heaps to use where. The rest of the wording is unconfirmed; the owner's
own words are under Sources.*

## What it is

- **A collection of libraries that compose together.** This is the core of the
  architecture. Each library stands alone, and an application is made by combining them.
- **It can boot with no operating system.** That is one of its features.
- **A study in building with agents.** Its challenges are to give AI a hugely complex code
  base, have it orchestrate its own work for long unattended periods, and get code that a
  domain expert would consider useful, thorough and correct, optimized and architected to
  impress an enthusiast, with APIs usable in the real world and not just in a quick demo.
  Its goals are to discover the process and organization that meet all of these, and the
  mechanism by which a human's prompting or steering is captured with good intent, so that
  nobody gets exactly what they asked for and still something totally wrong; with as little
  human steering as needed and no human code review (2026-12-26).

The owner pictures themselves using it. They don't picture others building anything
serious on it, because it can't be verified to the extent they would want. The quality bar
is still production grade (`plan/rules.md`).

**Showcases** show the project doing something real. hello-web is the first and the
current face: the culmination of a highly complex integration, meant to impress someone
seeing it for the first time. It will be one of several: others are planned around audio
processing, color processing and a GPSDO, which is what those libraries are for.

## Memory

- **Allocation succeeds until the machine runs out of memory.** This is true of allocation
  in general, not only of pools.
- **A pool grows to its peak use.** With one request at a time, the first warms the pools
  and the rest reuse the same allocations. With 100 at once, the pool holds 100
  coroutines.
- **A pool may keep that memory.** A peak that was needed once may be needed again. A
  limit on its free list can stop a burst from leaving it at a ridiculous size, and it can
  shrink when the system is short of memory.
- **Arenas, pools and heaps are balanced,** each used where it is the right one: an arena
  for what dies together, such as one request's data; a pool for things of one size that
  are reused constantly, such as coroutines and I/O buffers; a heap for the rest.
- **When memory runs out, the system crashes.** The owner, 2027-01-01: "The system should
  crash when it runs out of memory. If you tell me that anything is handled any
  differently, by any sort of error handling beyond a log message attempt, then you are
  failing at your goal." The system is configured so that it does not happen, by limiting
  the work that is let in.

## Limits

A limit is looked at carefully before anything is built to cope with it. The right ones
are the common knobs of existing servers. In an HTTP server:

- the receive buffer size, which TCP turns into backpressure on the peer;
- the total size of the headers received, which bounds what must be buffered (for HTTP/2's
  HPACK, for example);
- the number of connections and of concurrent requests, configured to suit the hardware.

These bound the work, and so the memory. They are set at run time and can go as high as
the machine allows. The minutiae of buffer pools are not where to think about limits.
Content is processed as a stream, not buffered without bound.

Some limits need two levels, soft and hard. With 1,000 concurrent requests configured,
number 1,001 might get an error response, and at 1,200 the server might stop accepting
connections. If nobody configures a limit, there is none, and an overloaded application is
expected to run out of memory and crash.

## One concept over many ways of doing I/O

Packets with no OS, TAP, Linux sockets, io_uring's registered buffers, IOCP and Registered
I/O all work differently. They decompose into one shared concept that covers all of them,
so that what is built on top is written once.

The concept names what every platform has in some form, and each platform makes it as
special as it needs to be. An "I/O buffer pool" is registered memory on io_uring and
Windows Registered I/O; on IOCP and with no OS it is an ordinary pool, which the code
would probably want anyway. That is how one API and high performance are both met, rather
than traded against each other.

New APIs aim to be best in class. They learn from existing ones, the project's own
included, without having to look like them.

## Protocols in two layers

A protocol library has a layer with no I/O in it, and a layer composed on top that joins
it to I/O. The first makes thorough testing trivial, and leaves the project free to
experiment with I/O APIs without touching the protocol. Behaviour is tested against real
peers, such as curl.

## Each layer knows its user

DNS is the example the owner holds up: "i think the DNS API we have is really nice." The
same is wanted elsewhere: "a compositional layer that takes fine-grained protocol work and
exposes it with a refined mondern easy to consume API. the underlying layers also need to
look beautiful, but they may then have a different target consumer. it's important for each
library to understand its user." (2026-12-26.) Unconfirmed reading: most programs start at
the finished layer; the fine-grained one stays public, for people who bring their own I/O,
memory or policy, and is judged by what they need, not by how short its first program is.

## Async code

What the owner looks at first: where it allocates, how large the coroutine object is, and
whether error handling is simple.

Long computations share their core by giving way, not by moving to another thread: "I don't
want background threads if I can avoid it. Resizing an image might await between rows etc."
(2026-12-29.) Unconfirmed reading: a background thread is for a library that blocks and
can't be cut; serving on every core is something else.

## Performance

- Comparable to or better than modern high-performance frameworks (tokio, for example),
  not only old established web servers.
- Latency and throughput both, at low, middle and high load and in overload, with
  percentiles (P50, P75, P99 and so on).
- Instructions are shaved where a profile points, not everywhere.

## Paying only for what is used

This is the C++ principle, and it is mostly about CPU time: an abstraction resolved at
compile time is preferred to one resolved at run time. Memory left in a warm pool is not a
cost in this sense. Fast paths stay inlinable; slow ones, such as an arena taking a new
page, can live in a `.cpp`.

## Usable by people

Things are made actually usable by people, and the hello-web showcase should shine.

- Logs are informative and pleasant to read. The mDNS line, for example, lists the
  addresses being advertised, because that is what someone reading it needs.
- Examples and screenshots make plain what the feature does for the person looking.
- Every library shows how it is used in the real world, and that usage has "beautiful
  exciting UX with a confident flexibility and feature set" (2026-12-23). The owner
  expects most libraries to be closer to "informed demo" than "shippable", and wants APIs
  improved "from the perspetive of a shippable highly concise and understandable example"
  (2026-12-23; phases 12l and 12m). Unconfirmed reading: the APIs improved are those of
  the libraries short of shippable.
- The showcase makes its concurrency visible and beautiful: "i want beautiful UX. i want
  a showcase that is impressive in both functionality and how easy it is to
  understand", one "designed to instantly hook interest with something real"
  (2026-12-24). Operations show as log lines that evolve from start to finish. Logging
  stays "cheap to emit" and "easy to turn off (like log level filters at runtime *and*
  compiletime)" (2026-12-24; 12g (j)). Its colors come from the media color library, "a
  color theme with fantastic color theory" (2026-12-24). That theory lives in its own
  compile-time theming library: themes extrapolated from a few colors, constraints such
  as contrast checked, overrides allowed (2026-12-24). Its companion is a static theming
  website running the library itself as WebAssembly, where a theme is made visually and
  given as C++: "genuinely useful, it dogfoods the library, it is an ambitious showcase"
  (2026-12-24; phase 12o).

## Testing

- A tier's budget is the length of one run, cold builds included, not a point at which
  testing pauses to be resumed (2026-12-23). Unconfirmed reading: a run that hits its
  budget is a defect of the tier to fix, never a reason for a second run.
- Each library is tested alone well enough that a change needs no end-to-end run across
  half a dozen compilers to be trusted; every compiler belongs in the longest run, the
  last line (2026-12-23). Unconfirmed reading: the outer tier runs the changed
  components' own tests on one compiler, then as many of their dependents as its budget
  leaves room for, nearest first; the dependents it does not reach, every compiler and the
  images are the last line's. The last line is one run: one compiler builds and tests the
  whole tree, and each other compiler and preset runs the libraries' own tests or what
  differs on it, since the libraries are tested alone.

## Turned down

- Waiting for a free buffer, slot or frame: a workaround for a fixed size (decision 0124).
- A share of memory as a limit: it can't balance the whole system.
- Connection tables sized at compile time.
- Response fields declared on the route: they belong to the handler and its response.
- A type-erased allocator anywhere but behind a PMR adapter.
- Memory-card recovery as a pursuit of its own (2026-12-28): "Note the purpose of this
  repo is not SD card recovery. Maybe this is getting an inappropriate level of focus".
  Claude's reading: a supporting part (storage, a board's USB port) is made sound and then
  left; a rare fault there is refused in a sentence, not answered with new machinery.

## What would disappoint

- **Where the owner has leaned in the most:** I/O, protocol, allocation and async
  patterns, and the performance of I/O and protocols. They know these areas deeply and
  would be most disappointed to see them wrong. The risk is an instruction followed in a
  way they did not mean.
- **Where they have not leaned in:** those parts may be further off, in ways they would
  never find out. They will probably not lean in, and would look closely only at a
  specific concern. Agents have to bring the attention to detail there that the owner
  brings elsewhere.

## Sources

The owner's answers of 2026-12-22, in full: `plan/adhoc/anti-monkeys-paw.md`. Earlier
directions: `plan/rules.md` and `plan/rules-memory.md` (arenas, streaming, connection
counts, real peers, the share of memory, a budget is the run's length),
`plan/adhoc/gap-review.md` (one way to do I/O, best-in-class APIs),
`plan/phase-13i-general-heap.md` (pools without a ceiling),
`plan/done/phase-12g-showcase.md` (what is shown),
`plan/done/phase-12h-showcase-performance.md` (connection tables),
`plan/phase-12d-application-libraries.md` (response fields) and decision 0040
(allocators).
