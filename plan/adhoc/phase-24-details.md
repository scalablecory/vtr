# Phase 24: the detail of its long items

Moved word for word from [the plan](../phase-24-operating-system-apis.md).

## x509-windows (guide)

`x509-windows` ([guide](../../hal/windows/x509-windows/USAGE.md)): Windows is asked for
the authority that is missing. New with batch 6 (0242 item 15).
Target example: examples/x509_windows_first.cpp as it is; only its answer gets truer.
- "A good server can be unknown here" breaks 4: `tls::connect` has Windows look for
  the missing authority on this computer. Wanted: also one that it has to fetch. A
  decision first: it asks Microsoft's server, so it blocks, and tells it something.
  - What is known (Microsoft's pages on `CertGetCertificateChain` and
    `CERT_CHAIN_PARA`, read 2026-12-26; nothing was tried). vtr calls no such
    function: `system_anchors()` lists two stores, with no flag to set, and checks
    chains itself. So nothing is fetched for us, and nothing of ours waits for it.
  - `CertGetCertificateChain` does fetch: third-party roots, their lists and missing
    intermediates come from the network unless the caller sets
    `CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL` or
    `CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE`. "Most roots should be in a
    crypt32.dll resource", and those need no request.
  - What it costs: a request inside a call that blocks. On the executor's thread it
    stops every connection of the program, so it needs a thread of its own and
    `iocp`'s doorbell. Its limit, `dwUrlRetrievalTimeout`, is documented for
    revocation alone; no page read gives one for a root.
  - It is no rare case. On the first Windows 11 machine tried, `fetch
    https://example.com/` ended with "its certificate is from nobody that is trusted
    here" (2026-12-26). Its chain leads to SSL.com TLS ECC Root CA 2022, or by a
    cross-signature to AAA Certificate Services; the store of roots had neither.
    OpenSSL on Linux accepts the same chain. So `web::client` on Windows refuses
    sites that a browser opens there.
  - Tried in a virtual machine without a network (2026-12-26): for that chain the
    call, told to make no request, gave status 0 and the root, from Windows' own
    resource. It took 55.9 ms the first time, about 1 ms after that, and 15.7 ms in
    a new process. The root is then in the machine's AuthRoot. An issuer that nobody
    has gave 0x00010000, left the store as it was, and later cost 0.07 ms.
- Microsoft's own list of distrusted certificates is read (2026-12-26). Its entries
  of 16 bytes are the MD5 of the public key's bits, the longer ones the hash of the
  signed part in the signature's own algorithm.
- "Not reviewed for production use" breaks 4: as for `crypto`.
- Holds 1: one call without options.
- Holds 2: its failure is an exception with a sentence, and never an empty list.
- Holds 3: Linux is a word in CMake away.
- Holds 5: no example reaches inside the library or works around a defect.

## iocp (guide)

`iocp` ([guide](../../hal/windows/iocp/USAGE.md)): a server in twenty lines, with text
sent as text, a time limit in one object, and names instead of addresses. Most of it
belongs to `async-io` and `executor`, and `uring` gains the same.
Target example: examples/iocp_target.cpp (new): the order desk with its time limit
and its end at Ctrl+C, and no class or loop that is there for the library.
- `std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),`
  breaks 1: wanted `co_await to.write("coming", stop);`.
- `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: wanted
  `iocp::loop loop;`.
- `loop.spawn(io::accept_loop(d.door, loop, doorman{d}, {}));` breaks 1: the policy
  is a class with five functions, two members beside it, and a `try` around
  `spawn`. Wanted `loop.spawn(io::accept_each(door, loop, serve));`.
- `io::linked_cancel_source stop(closing.token()); // when the desk closes, or`
  breaks 1: wanted
  `io::time_limit stop(loop, vtr::time::milliseconds(200), closing.token());`.
- `const std::jthread other([&] {` breaks 4: wanted
  `co_await iocp::run_elsewhere(port, cook);`.
- `std::signal(SIGINT, &on_signal);` breaks 4: wanted `co_await iocp::ctrl_c(port);`.
- "It does no name resolution" breaks 4: wanted
  `co_await iocp::connect(port, "example.com", 443);`.
- No option of `udp_options` for the receive buffer's size breaks 4: `rio`'s example
  `rio_bursts.cpp` calls Winsock's `setsockopt` itself. Wanted
  `iocp::udp_socket::bind(port, at, {.receive_buffer = 4 << 20});`, and the same in
  `uring` if it lacks it.
- "A link-local IPv6 address (`fe80::`) is out of reach" breaks 4:
  `io::ipv6_endpoint` has no scope number, and both `iocp` (`src/port.cpp`) and
  `uring` (`src/net.cpp`) give the system 0. From reading, not run. Right for the
  native stack, which has one interface; a PC has several.
- "A port belongs to one thread" breaks 3: wanted a listener that shares its
  connections out among the ports of several threads.
- Holds 2: a failure throws a kind that says what happened, and a cancel is a value.
- Holds 5: no example reaches inside the library or works around a defect.

## uring (guide)

`uring` ([guide](../../hal/linux/uring/USAGE.md)): one loop object instead of a ring,
a clock and an executor, a ring that throws why it cannot start, and failures that
name what failed. The loop and the text are `iocp`'s item's too.
Target example: examples/uring_target.cpp (new): the two hundred visitors and the
disk note, with `uring::loop`, text read as text, and a missing image that says so.
- `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: wanted
  `uring::loop loop;`.
- `if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here`
  breaks 2: wanted `uring::ring ring;` that throws `unsupported` or
  `permission_denied`, as the sockets throw; today both read `io_failure`.
- `listener.close(); // the server's accept then ends closed` breaks 1: wanted
  `io::accept_each` (`async-io`'s item) with a stop token.
- `vtr::lease answer = buffers.try_acquire();` breaks 2: wanted `no_buffer_space` from
  `receive_from` for an empty lease, which today takes the datagram as no bytes.
- `std::memset(rest.data(), 0, rest.size()); // a pool's buffer holds what it held before`
  breaks 1: wanted `block.append_zeros(n)`.
- `std::printf("  failed: %s\n", f.what());` breaks 2: wanted "no such file:
  missing.img" where it reads "I/O failure".
- `co_return std::string(reinterpret_cast<const char*>(text.data()), text.size());`
  breaks 1: wanted `got.buffer.text()` (`async-io`'s `got.text()`).
- "files other than as block devices (`block_file`): no byte-granular file I/O"
  breaks 4: wanted `co_await uring::read_file(ring, path, buffers)`.
- "Unix sockets, and files other than as block devices" breaks 4: wanted
  `uring::unix_listener::listen(ring, "/run/app.sock")`.
- Holds 3: the same conversation runs on the native stack and the simulator through
  `async-io`'s concepts; IPv6, multishot accept and the exchange stream are a type
  away.
- Holds 5: no example reaches into `detail/` or works around a defect.
- Held by the release check: `tests/block_file_test.cpp`, `tests/tap_test.cpp`.
