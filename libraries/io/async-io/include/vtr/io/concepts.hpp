// The I/O abstractions (decision 0011). Each is a concept satisfied by a Linux
// implementation (uring), a no-OS implementation (native stack / drivers) and a simulated
// one, all checked by the contract suites in vtr/io/testing/.
//
// Common rules for every operation that takes a lease:
// - The operation owns the lease from the call until terminal completion, and returns it in
//   the completion (also on error and cancellation).
// - Operations are awaiters (returned by value and awaited at once). The awaiter must not
//   be awaited twice.
// - Destroying a suspended awaiter abandons the operation: the backend cancels it and
//   keeps the buffer until terminal completion.
// - The optional cancel_token requests early termination with error::canceled. Data
//   already transferred is not lost: a read canceled after receiving bytes reports them.
// - Completions are delivered from the backend's poll(), never from inside the call that
//   started the operation or from inside request_cancel().
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

template <class A>
using await_result_t = decltype(std::declval<A&>().await_resume());

template <class A, class R>
concept awaiter_of = requires(A& a) {
  { a.await_ready() } -> std::convertible_to<bool>;
  { a.await_resume() } -> std::same_as<R>;
};

// How a write ends (decision 0027). It takes effect once the write has accepted its whole
// region; a write that accepts only part ignores it, and write_all passes it again with
// the rest, so it applies to the last bytes.
//  none: the stream may hold the bytes (a buffering layer, or TCP's Nagle when it is on).
//  flush: everything written so far goes downstream now, and the downstream is flushed in
//    turn. Completion still means "accepted", not "acknowledged". A stream that does not
//    buffer treats it as none.
//  flush_and_shutdown_write: flush, then no more writes; the peer reads EOF after this
//    data (TCP: the FIN rides with the last segment when it fits). After it succeeds,
//    later writes fail with error::invalid_argument; when it fails, the shutdown did not
//    happen (some of the bytes may have been sent: close the stream).
enum class write_option : std::uint8_t { none, flush, flush_and_shutdown_write };

// Reliable, ordered, connected byte stream (TCP).
//  read(lease): appends received bytes to the lease's spare region (commit()s them);
//    status is the number of bytes read, 0 meaning the peer finished sending (EOF).
//  write(lease, token = {}, option = none): sends the lease's active region; status is
//    bytes accepted, which may be less than the region (callers loop, see write_all).
//  shutdown_write(): no more writes; the peer reads EOF after the data already written.
//  close(): releases the stream; pending operations complete with an error.
template <class S>
concept byte_stream =
    std::movable<S> && requires(S& s, vtr::lease l, cancel_token t, write_option o) {
      { s.read(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write(std::move(l), t, o) } -> awaiter_of<completion<std::size_t>>;
      { s.shutdown_write() } -> std::same_as<result<void>>;
      { s.close() } -> std::same_as<void>;
    };

// A byte stream that can end abortively: the peer learns the stream failed, rather than
// reading an end of stream that would make what it got look complete (decision 0096 item
// 19: the HTTP server aborts a response whose handler threw after its head went out).
//  abort(): releases the stream as close() does, but tells the peer it failed (TCP: a
//    reset, RFC 9293 3.10.5's ABORT): unsent data is dropped; the peer's reads return
//    what had arrived before the reset, then fail with error::connection_reset, never
//    end of stream. Queues the reset and returns without awaiting; `noexcept`, so a
//    caller may use it right after a `catch`. A no-op on a closed stream.
// Not part of byte_stream: a stream with no way to signal failure (a serial line) closes.
template <class S>
concept abortable_stream = byte_stream<S> && requires(S& s) {
  { s.abort() } noexcept -> std::same_as<void>;
};

// A byte stream that can take ownership of what it sends, avoiding a copy into its own
// buffer (M1b: TCP send without the ring copy).
//  write_owned(lease): hands the lease over; the stream sends the whole active region and
//    releases the lease (back to its pool) when it no longer needs the bytes, which for
//    TCP is when the peer has acknowledged them. Status is the region size on success;
//    the returned lease is empty. On error the lease comes back; part of it may have
//    been sent (a stream that failed partway, such as io_uring's MSG_WAITALL send cut
//    short by a reset or a cancel, cannot take bytes back), so after an error the
//    stream's output is not resumable: close it. A stream that still cannot reuse the
//    bytes when it reports the error (a zero-copy send the kernel has not let go of)
//    returns an empty lease and releases the bytes itself later.
//    Waits while the stream cannot take another lease.
template <class S>
concept owned_write_stream =
    byte_stream<S> && requires(S& s, vtr::lease l, cancel_token t, write_option o) {
      { s.write_owned(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write_owned(std::move(l), t, o) } -> awaiter_of<completion<std::size_t>>;
    };

// A byte stream that sends several ranges in one write (gather.hpp), so framing around a
// borrowed body leaves in one send instead of three.
//  write_gather(lease): the lease holds an io::gather table; the stream sends a prefix of
//    its unsent ranges, in order, at least one byte unless it fails (a partial write, as
//    write() may make). Status is the bytes taken; the lease comes back with the table
//    unchanged (the caller advances it). The option applies when all of it is taken.
//    Borrowed ranges must stay valid until the write completes. A table with nothing
//    left to send is not passed here: io::write_all_gather carries its option with an
//    empty write() instead.
template <class S>
concept gather_write_stream =
    byte_stream<S> && requires(S& s, vtr::lease l, cancel_token t, write_option o) {
      { s.write_gather(std::move(l), t, o) } -> awaiter_of<completion<std::size_t>>;
    };

// Accepts inbound streams. Its endpoints are `L::endpoint_type` (an io::endpoint:
// `ipv4_endpoint` or `ipv6_endpoint`; decision 0026).
template <class L>
concept stream_listener = requires(L& l, cancel_token t) {
  typename L::stream_type;
  requires byte_stream<typename L::stream_type>;
  typename L::endpoint_type;
  requires endpoint<typename L::endpoint_type>;
  { l.accept(t) } -> awaiter_of<result<typename L::stream_type>>;
  { l.local_endpoint() } -> std::same_as<typename L::endpoint_type>;
};

// Unreliable message socket (UDP). Message boundaries are preserved; a datagram larger
// than the lease's spare space is truncated and reported with info.truncated. Its
// endpoints are `D::endpoint_type` (decision 0026).
template <class D>
concept datagram_socket =
    endpoint<typename D::endpoint_type> &&
    requires(D& d, vtr::lease l, typename D::endpoint_type ep, cancel_token t) {
      {
        d.receive_from(std::move(l), t)
      } -> awaiter_of<completion<datagram_info<typename D::endpoint_type>>>;
      { d.send_to(std::move(l), ep, t) } -> awaiter_of<completion<std::size_t>>;
      { d.local_endpoint() } -> std::same_as<typename D::endpoint_type>;
    };

struct packet_capabilities {
  std::uint16_t mtu = 1500;           // payload bytes, excluding the 14-byte Ethernet header
  bool rx_checksum_validated = false; // device verified L3/L4 checksums
  bool tx_checksum_offload = false;
  // TCP segmentation offload: the largest frame (Ethernet header included) that
  // try_transmit_segmented takes, 0 when the device has none (segmenting_packet_device).
  std::uint32_t tso_max_frame = 0;
};

// Ethernet frame device (VirtIO-net, TAP, simulated link).
//  receive(lease): completes with one frame in the returned lease's active region. The
//    returned lease may be different storage from the one passed in (devices with posted
//    receive buffers swap them).
//  try_transmit(lease): queues one frame (the active region) and takes ownership of the
//    lease until the device is done with it. error::no_buffer_space when the transmit
//    queue is full; the frame is dropped and the lease released.
template <class P>
concept packet_device = requires(P& p, vtr::lease l, cancel_token t) {
  { p.receive(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { p.try_transmit(std::move(l)) } -> std::same_as<result<void>>;
  { p.mac() } -> std::same_as<mac_address>;
  { p.capabilities() } -> std::same_as<packet_capabilities>;
};

// A packet device that segments TCP (TSO), when capabilities().tso_max_frame says so:
//  try_transmit_segmented(lease, segment_size): the active region is one Ethernet frame
//    holding an IPv4 or IPv6 TCP segment (no IPv6 extension headers, no IPv4 options)
//    whose payload is longer than `segment_size`. The device sends it as segments of
//    `segment_size` payload bytes each (the last may be shorter), each with the TCP
//    header and its options, the sequence number advanced, FIN and PSH only on the last,
//    the IP length (and the IPv4 identification, incremented) and every checksum
//    rewritten. The TCP checksum field holds the pseudo-header sum over the whole
//    segment's length, as with tx_checksum_offload (Linux's GSO adjusts it from that
//    length to each piece's). Errors as try_transmit.
template <class P>
concept segmenting_packet_device =
    packet_device<P> && requires(P& p, vtr::lease l, std::uint32_t segment_size) {
      { p.try_transmit_segmented(std::move(l), segment_size) } -> std::same_as<result<void>>;
    };

// Block device: a disk, a partition of one, a file (decision 0051; types in block.hpp).
//  geometry(): block size and count, the transfer limit, the buffer alignment, the queue
//    depth, read-only, whether there is a volatile cache and whether FUA is native.
//  read_blocks(lba, count, lease): appends count blocks to the lease's active region
//    (into its spare region, which must hold them and start aligned). Status: bytes read.
//  write_blocks(lba, lease, token, option = none): writes the active region, a whole
//    number of blocks starting aligned. Status: bytes written. With block_write::fua the
//    write is durable when it completes.
//  flush(): every write completed before the flush was issued is durable when it
//    completes.
// All or nothing: a short transfer is io_failure. Bad ranges, sizes, counts, alignment
// or a transfer over max_transfer_blocks fail with invalid_argument before reaching the
// device (lease returned unchanged); a write to a read-only device with unsupported; a
// full queue with no_buffer_space, at once. No order between operations in flight; a read
// after a completed write sees it. After power loss a write neither flushed nor FUA may
// be absent, present or partly present (whole blocks, any subset, a block torn), in any
// order relative to other such writes. Cancellation is best effort: canceled, or the real
// result; a canceled write leaves its range unspecified.
template <class B>
concept block_device = requires(B& b, const B& cb, std::uint64_t lba, std::uint32_t n, vtr::lease l,
                                cancel_token t, block_write o) {
  { cb.geometry() } -> std::same_as<block_geometry>;
  { b.read_blocks(lba, n, std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { b.write_blocks(lba, std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { b.write_blocks(lba, std::move(l), t, o) } -> awaiter_of<completion<std::size_t>>;
  { b.flush(t) } -> awaiter_of<result<void>>;
};

// Something that delivers completions: a ring, a device, a protocol stack, the simulator.
//  poll(): deliver whatever is ready without blocking; true if anything was done.
template <class S>
concept event_source = requires(S& s) {
  { s.poll() } -> std::same_as<bool>;
};

// A source that can also put the core to sleep until it has work or `deadline` passes.
// Exactly one blocking source drives an event loop; the others are polled.
template <class S>
concept blocking_event_source = event_source<S> && requires(S& s, vtr::time::instant deadline) {
  { s.wait(deadline) } -> std::same_as<void>;
};

} // namespace vtr::io
