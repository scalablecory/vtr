# Out of memory: what means memory, and what has to go

Step 1 of [the plan](phase-16-out-of-memory.md), for the workers who delete what step 2
leaves dead. The rule is [decision 0295](../../design/decisions/0295-out-of-memory-is-a-crash.md).
Read from the code on 2027-01-01 at f87cd924a, by grep and by opening the places named
here; a row that was not opened says so.

## How to read a "no"

| Where it comes from | Means | After step 2 |
| --- | --- | --- |
| `pages`, `default_pool`, `free_list_heap::allocate`, `gheap`, an arena, a frame, `operator new` | memory | never comes: the source has panicked |
| `buffer_pool::try_acquire`, `object_pool::acquire` | memory, a fixed pool's too | never comes, but from a pool over `alloc::limited` |
| `alloc::limited`, a pool or a container over it | a limit that the program configured | stays: an empty lease, null, `out_of_space` |
| `free_list_heap::try_allocate`, `first_of` | this heap is full, take the other | stays |
| `op_table<Payload, N>`, `op_queue`, an sqe, a ring, a card, a device's queue | full | stays, `no_buffer_space` |
| `growing_op_table` over pages, `slot_chunks` | memory, but for a limit in its count | the page source's "no" goes, the count's stays |
| `stack_limits`, `max_*`, a body's or a head's limit | configured | stays |
| `dma_domain::map` refuses | the domain's table is full | stays, as a full ring |
| `no_descriptors`, a port that is taken, a thread that the system refuses | the system's limits | stays |
| a file or a disk: `no_space`, `too_large`, `disk_full` | a full volume, a size refused before it is allocated | stays |
| an output span that the caller gave (`x509`'s writer, `write_css`, a text's buffer) | the caller's buffer is too small | stays |
| the kernel's `ENOMEM`, Windows' `WSA_NOT_ENOUGH_MEMORY`, `ERROR_COMMITMENT_LIMIT` | the system is out of memory | **open**, see below |
| the kernel's `ENOBUFS`, `EAGAIN`, `WSAENOBUFS` | its queue is full | stays |

`no_buffer_space` keeps one meaning: **full** (a card, a ring, a socket, a queue). Memory
has no code.

**Open, for step 3:** `ring.cpp` and `port.cpp` map "the system has no memory" and "the
queue is full" to one code. Claude's reading: the first is memory and panics, but where the
call has a limit of its own that answers so (`RLIMIT_MEMLOCK` at a ring's setup).

## Arenas over a room that a peer could fill

An arena that has only a caller's room panics too when the room is full. So a size that a
peer names has to be refused before it reaches one. Two places rest on the room's "no"
today, and both change in the same commit as the arena's panic or before it:

- `http/detail/server_response.hpp:723` looks ahead into the next request with room for 16
  fields: count the fields first.
- `http/pipeline.hpp:1132` reads a dropped response's head into a pool buffer's rest: an
  arena that grows, under the limits of a head.

`examples/https/https_h2.hpp:71` keeps a server's answer fields in 1 KiB: an arena that
grows, as a program would write it.

## What goes, by component

In this order: the top first, so that nobody deletes a source's answer that a caller still
reads. "Sweep": a test that refuses each block in turn (`refuse_nth.hpp`, `fail_after`).

### The servers and what is above them

| Component | Memory: goes | Stays |
| --- | --- | --- |
| `web-server` | the nine pairs of `catch (out_of_space)` and `catch (bad_alloc)` in `detail/server.hpp`, `found_as.hpp`'s three; null rooms in `https.hpp`, `given_identity.cpp`, `own_text.cpp`, `quic_places.cpp`; empty leases in `first_bytes.hpp`, `over_quic.hpp`, `own_identity.cpp` | `tell_full` for `no_descriptors` and a full accept; the connection limit |
| `web`, `web-json` | `handler_task`'s empty task and `get_return_object_on_allocation_failure`; `json.hpp:230` | `time_page.cpp:320` and the match limits |
| `http` | every empty lease in `server*.hpp`, `client*.hpp`, `pipeline*.hpp`, `handler.hpp`, `response_more.cpp` with its 503 or `no_buffer_space`; the catches in `server_accept.hpp` and `server_rooms_send.hpp`; the probes of `cached_bytes == 0 && try_acquire().empty()`; `lent_room.hpp:72` | limits of a head, a body, trailers; `gather` full |
| `http2` | the same; `stream_run`'s empty object; `refused_no_buffer`, `arena_refusals` | `refused` streams over the configured count |
| `http3` | the same; `request_run`'s empty object; `chunk_ == nullptr` | an empty lease from a pool over `limited` (`web::h3::buffer_bytes`) |
| `platforms/web-host` | the eight catches in `https_server.hpp`, `delivery.hpp` and `bulk.hpp`; null pages in `live_log.hpp`, `console_queue.hpp`, `host_log.hpp`, `host_zoned_display.hpp`, the NICs' rings | `h3_buffers` over `limited`; `self_signed.hpp` when the text is too long |
| `examples/hello-web`, `web-app` | twins that starve a pool (`page_limit`, `twin_limits.cpp`) | the connection limit's 503 |

`web::h3::buffer_bytes` has no limit unless a program sets one (`https_h3.hpp:72`), so an
empty lease there is always somebody's configured limit.

### QUIC and TLS

| Component | Memory: goes | Stays |
| --- | --- | --- |
| `quic` | `reserve_` and its refill, held turns for want of a buffer, the second `has_room()` in `serve`, `carrier`'s empty object, `on_demand.cpp`'s `leave_one`, `id_table.cpp:54` | the 1 to 16 ms pause for a full card; an empty lease from a pool over `limited` |
| `tls-stream` | the pump that didn't start, `stream_pages.hpp:35` null | |
| `tls-connect`, `dns-over-tls` | `secure_block.hpp:212`, `kept_connections.hpp`'s rooms and its three catches | `privacy_error` for a full system |

`quic_adapter_test`'s "with no buffer at all, a send stays with the connection and is tried
again a millisecond later" asserts the old way.

### The network stack and its clients

| Component | Memory: goes | Stays |
| --- | --- | --- |
| `netstack` | `new_frame()`'s empty frame and every branch on it (`begin_ipv4`, echo, UDP, TCP); `free_conn`'s missing buffers; the reassembly's missing lease; `receive_loop`'s and `sorting_receive_loop`'s waits for a pool; `room_for_others` and the 64 KiB that it keeps | `send_frame()`'s "card full", through `why_not()` in `transmitter.hpp`; `no_space` for a full table of `stack_limits` |
| `net-config` | `take_again_`, `count_no_buffer`, `telling_pages`, `paged_array`'s null, the catches in `core_network.hpp`, `crew.hpp:450`, `service_browser.hpp` | `core_card.hpp`'s answer for a full card, a full ring between cores |
| `network`, `net-linux`, `net-windows` | `catch (bad_alloc)` turned into `out_of_space` (`doors.hpp`, `on_core.hpp`, `run_cores.hpp`), `together.hpp`'s null | `no_descriptors`, a thread that the system refuses |
| `dns` | `race_child`'s empty object, `shared_ports.hpp:179`, the empty leases in `resolver_impl.hpp`, the three catches | the repeated send for a full card (`ran_short`) |
| `mdns`, `dhcp`, `dhcp6`, `ntp`, `ntp-keeper`, `neighbors` | empty leases with their waits; `neighbors`' catches and null nodes | pauses for a full card; `service_book`'s count |
| `postgres`, `memcached`, `web-client` | null blocks, `start_detached`'s `false`; in `postgres` the two catches for a full arena (`calls.hpp:188`, `batch.cpp:115`) with `error::no_memory` | an answer over the configured size |

### The systems below, the executor

| Component | Memory: goes | Stays |
| --- | --- | --- |
| `async-io` | `growing_op_table`'s refusal, `reader.hpp`'s empty copy, `is_outcome`'s text for memory | a fixed table that is full, a short gather list |
| `executor`, `simulation` | the branches on `start_detached` in `event_loop.hpp`, `executor.hpp`, `scope.hpp`, `with_scope.hpp`, `world.cpp` | |
| `sync` | a job or a message without memory | `threads.cpp:158`, a thread that the system refuses |
| `uring`, `iocp`, `rio`, `ioring` | `nothrow` arrays in `buffer_ring.cpp` and `multishot.cpp`, empty leases, null pages, `take_pages` | no sqe, `in_flight >= tx_queue_`, a full completion queue |
| `virtio`, `e1000`, `cadence`, `nvme`, `xhci`, `dwc2`, `lan95xx`, `hyperv`, `hyperv-board` | `no_memory` of a card's rings, an empty lease while a ring is filled, `guest_error::no_memory`, a spawn that says no | a full ring, a full send buffer, `too_many_shares`, a buffer that is too small |
| `bcm2835`, `designware`, `sifive`, `rp1`, `rp2350`, `arm`, `i2c`, `spi`, `i2s`, `adc` | nothing found | all of it is "the queue is full" |
| `usb`, `raspberry-pi` | the twenty `catch (out_of_space)` (18 in `usb`, 2 in `network_socket_impl.hpp`), those for a frame, the empty scratch leases | a halted endpoint's retry |

### Formats, storage, media, security

| Component | Memory: goes | Stays |
| --- | --- | --- |
| `json`, `wav`, `uri`, `audio*`, `telemetry`, `x509*` | `bad_alloc` in `Throws:` lines, `json/text.hpp:26`, `audio/rate.hpp:212` | too long, too large |
| `block`, `drive`, `kept`, `fat`, `exfat`, `partition`, `spi-nor`, `sd` | `no_buffer_space` for a null page (`read_write.hpp:75`, `cause.hpp:83`, `place.hpp:69`, `simulated_disk.hpp:120`, `repair_table.hpp:94`) | `no_space`, `too_small` |
| `crypto`, `passwords` | `bad_alloc` of Argon2's memory | a cost over the configured `most`, refused before |
| `audio-effect-windows` | its `bad_alloc` and the catches that turn it into an HRESULT. It ends Windows' audio process (the lead's answer, 2027-01-01: as everything else) | |

## Tests

110 files match a grep for the helpers that refuse memory; those that empty a fixed pool
are not in that count. Step 2's batch deletes the cases that assert survival, in all
components, `http`, `http2`, `http3`, `web-server`, `tls-stream` and `quic` last. The code
that they covered and that is more than a few lines stands untested until its row above is
done.

## The stack's receive queues, and who bounds each

A stranger can fill each of these, and none grows without a limit.

| Queue | Bound | Who sets it |
| --- | --- | --- |
| Frames posted to the card | the ring's size | the composition, at the card's start |
| A UDP socket's datagrams | 8, or `hold_datagrams(most)`; sockets by `stack_limits::udp_sockets` | the program |
| Frames that wait for a neighbor's address | `stack_limits::arp_pending` | the composition |
| Datagrams being put together | `stack_limits::reassembly`, `ipv6_reassembly`, and `reassembly_timeout` | the composition |
| A connection's received bytes | the window, 64 KiB at first; `tcp::config::largest_window` if it is set | the reader, by reading |
| Connections, half open ones too | `stack_limits::connections` | the composition |
| Frames passed between cores | 256 to each core (`crew_ring` in `crew.hpp`) | a constant |

The pools behind them grow in every image that has a network; the fixed pools that were
found are in tests, twins, benchmarks, small examples and `storage-demo`, in which no
network code was found. So no image is known in which a burst alone empties a pool.
