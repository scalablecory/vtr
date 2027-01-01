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
//   keeps the buffer until terminal completion. The USB network devices (usb::cdc::ecm_device,
//   lan95xx::device) panic instead: cancel their receive, then await it.
// - The optional cancel_token requests early termination with error::canceled. Data
//   already transferred is not lost: a read canceled after receiving bytes reports them.
// - Completions are delivered from the backend's poll(), never from inside the call that
//   started the operation or from inside request_cancel().
//
// What throws and what stays a value (decision 0096 item 4, its classes cited as 4.n; the
// kinds are vtr/core/failure.hpp's). Each concept's comment below lists its operations'
// values and throws. Common to every operation:
// - `canceled` is a value (4.5): the awaiter must see it to reclaim the buffer.
// - `no_buffer_space` is a value (4.4, as decision 0124 amends it): out of memory for
//   this operation; the caller answers it at once (a refusal, a 503, a dropped datagram)
//   and never waits for a buffer to come back.
// - A failure is thrown from the awaiter's await_resume, after the operation's lease went
//   back to its pool; error.hpp's raise_failure gives each code its kind, and
//   completion.hpp's raise_failures is the step.
// - An operation pending when its object is closed, or started after, throws
//   state_conflict (closed) (4.6): it could not do what it promised, and the way to end
//   an operation early and keep the value form is its cancel token. A listener's accept is
//   the exception (its comment says why).
// - close(), abort(), destructors and moves are noexcept and never throw (item 15); a
//   clock's now() is noexcept (item 15); poll() and wait() of an event source run the
//   completions, a noexcept boundary (item 6).
// - Opening an object (bind, listen, connect, a device's start) is the implementation's
//   own function, outside these concepts; it throws: state_conflict (address_in_use,
//   already_connected), invalid_argument (address_unavailable, a configuration refused),
//   connection_failure (connect: refused, timed out, unreachable), io_failure (a device
//   that did not start).
//
// The transition: an implementation is converted concept by concept, all of a concept's
// implementations together. One not yet converted still returns every code as a value (io::result);
// a slot_awaiter policy converts by declaring `outcome` (slot_awaiter.hpp). byte_stream accepts
// both forms of shutdown_write() until the last stream converts.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/io/write_mode.hpp> // IWYU pragma: export
#include <vtr/time/time.hpp>

namespace vtr::io {

template <class A>
using await_result_t = decltype(std::declval<A&>().await_resume());

template <class A, class R>
concept awaiter_of = requires(A& a) {
  { a.await_ready() } -> std::convertible_to<bool>;
  { a.await_resume() } -> std::same_as<R>;
};

// What a write says to the layer it is given to (decision 0293; the types: write_mode.hpp).
// Each level speaks of these bytes and all before them in the order:
//  io::more: "hold it if you like, I'm not done." The layer may send any of it at any time,
//    and completes the write without waiting for what is promised, since the caller goes on
//    only then. The caller owes a later io::write, io::flush or end.
//  io::write: "don't hold it, pass it to the next layer." That is all: it sets no boundary
//    below, where the next layer may join these bytes with others.
//  io::flush: "to the wire now", through all layers, waiting for no other caller, batch or
//    turn. When the write is taken, the device or the kernel has the bytes and is told. What
//    it can't pass: a window of the peer, the congestion window, a full ring, and what this
//    connection passed down earlier. Bytes that stop there go as soon as it opens. The caller
//    isn't told of it.
//  io::end, beside a level: no more writes; the peer reads EOF after this data (TCP: the FIN
//    rides with the last segment when it fits). It forces nothing. Nobody can redeem a
//    promise after it, so io::more | io::end is io::write | io::end. After it succeeds, later
//    writes throw state_conflict (closed) (an unconverted stream: fail with
//    error::invalid_argument); when it fails, the end did not happen (some of the bytes may
//    have been sent: close the stream).
// The level takes effect once the write has accepted its whole region: a write that accepts
// part ignores it, and write_all passes it again with the rest.
// Completion means at every level that the memory is the caller's again, never that the bytes
// were sent. Bytes of one stream never pass each other, whatever their levels. An error after
// the bytes were taken comes with the next operation. io::end and shutdown_write() redeem a
// promise as io::write does. close() and destruction don't: what is still promised then may
// arrive or not. abort() and a reset drop what was not sent, and a failed stream owes nothing.
// A layer with several callers (HTTP/2 with its streams) holds what it was given with io::more
// only while another caller has bytes that may go now: never for what a caller may do later.

// Reliable, ordered, connected byte stream (TCP).
//  read(lease): appends received bytes to the lease's spare region (commit()s them);
//    status is the number of bytes read, 0 meaning the peer finished sending (EOF).
//  write(lease, token = {}, mode = io::write): sends the lease's active region; status is
//    bytes accepted, which may be less than the region (callers loop, see write_all). One whose
//    token was requested before it began is `canceled`: it sends nothing, however much room there
//    is, and without bytes it neither flushes nor ends the output. What must still go after a
//    stop has a token of its own. So with write_owned and write_gather.
//  shutdown_write(): no more writes; the peer reads EOF after the data already written.
//    Repeating it does nothing.
//  close(): releases the stream; pending operations end (they throw, below).
// Values: a read's byte count, 0 at end of stream (4.2: how a stream ends); a write's
//   bytes accepted; canceled; no_buffer_space.
// Throws, from read and write: connection_failure (connection_reset, connection_aborted,
//   timed_out) when the connection failed (4.6: a reset or timed-out connection's stream;
//   a peer resets at connection rate, not per packet, R3); state_conflict (closed) pending
//   at close() or started after it, and a write after the write side was shut down (R10);
//   invalid_argument for a read into a lease with no spare room; io_failure from the
//   device or kernel. shutdown_write() returns void and throws state_conflict (closed) on a
//   closed stream. An unconverted stream returns every code in the status and
//   shutdown_write() returns io::result<void>.
template <class S>
concept byte_stream =
    std::movable<S> && requires(S& s, vtr::lease l, cancel_token t, write_mode mode) {
      { s.read(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write(std::move(l), t, mode) } -> awaiter_of<completion<std::size_t>>;
      requires std::same_as<decltype(s.shutdown_write()), void> ||
                   std::same_as<decltype(s.shutdown_write()), result<void>>;
      { s.close() } -> std::same_as<void>;
    };

// Whether `S`'s failures throw (decision 0096): its shutdown_write() returns void. For the
// contract suite and adapters during the transition; removed with the old form.
template <class S>
concept converted_stream =
    byte_stream<S> && std::same_as<decltype(std::declval<S&>().shutdown_write()), void>;

// A byte stream that can end abortively: the peer learns the stream failed, rather than
// reading an end of stream that would make what it got look complete (decision 0096 item
// 19: the HTTP server aborts a cut response that only the close would end, over HTTP/1.0).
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
//    Waits while the stream cannot take another lease. Values and throws as write(); on a
//    throw the lease is released (or kept by the stream until it lets go of the bytes).
template <class S>
concept owned_write_stream =
    byte_stream<S> && requires(S& s, vtr::lease l, cancel_token t, write_mode mode) {
      { s.write_owned(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
      { s.write_owned(std::move(l), t, mode) } -> awaiter_of<completion<std::size_t>>;
    };

// A byte stream that sends several ranges in one write (gather.hpp), so framing around a
// borrowed body leaves in one send instead of three.
//  write_gather(lease): the lease holds an io::gather table; the stream sends a prefix of
//    its unsent ranges, in order, at least one byte unless it fails (a partial write, as
//    write() may make). Status is the bytes taken; the lease comes back with the table
//    unchanged (the caller advances it). The mode applies when all of it is taken.
//    Borrowed ranges must stay valid until the write completes. A table with nothing
//    left to send is not passed here: io::write_all_gather carries its mode with an
//    empty write() instead. Values and throws as write().
template <class S>
concept gather_write_stream =
    byte_stream<S> && requires(S& s, vtr::lease l, cancel_token t, write_mode mode) {
      { s.write_gather(std::move(l), t, mode) } -> awaiter_of<completion<std::size_t>>;
    };

// Accepts inbound streams. Its endpoints are `L::endpoint_type` (an io::endpoint:
// `ipv4_endpoint` or `ipv6_endpoint`; decision 0026).
// Values (error.hpp's is_accept_outcome): the stream; canceled; no_buffer_space (4.4:
//   descriptors or connection slots; the accept loop backs off); closed, the listener's end,
//   whether it was closed before or during the accept (4.2: it ends an accept loop as end of
//   stream ends a read, so it is the one close that stays a value); connection_aborted and
//   connection_reset for a connection the peer gave up before it was taken (R3: a refused
//   accept is a value).
// Throws: io_failure from the device or kernel. Opening the listener (listen, bind) throws.
template <class L>
concept stream_listener = requires(L& l, cancel_token t) {
  typename L::stream_type;
  requires byte_stream<typename L::stream_type>;
  typename L::endpoint_type;
  requires endpoint<typename L::endpoint_type>;
  { l.accept(t) } -> awaiter_of<outcome<typename L::stream_type>>;
  { l.local_endpoint() } -> std::same_as<typename L::endpoint_type>;
};

// Unreliable message socket (UDP). Message boundaries are preserved; a datagram larger
// than the lease's spare space is truncated and reported with info.truncated. Its
// endpoints are `D::endpoint_type` (decision 0026).
// Values (error.hpp's is_datagram_outcome): the datagram's info (truncation is part of
//   it) and a send's size; canceled; no_buffer_space (4.4: a send queue or slot was full);
//   connection_refused, host_unreachable and network_unreachable, what ICMP reported for
//   an earlier datagram or a route missing now (4.3: an off-path sender can forge the ICMP
//   error, so it chooses how often; 4.2: one exchange of a retrying loop).
// Throws: invalid_argument (message_too_long) for a send larger than the socket can
//   carry (the caller's argument); state_conflict (closed) pending at close() or started
//   after it; io_failure from the device or kernel. bind() (the implementation's) throws
//   state_conflict (address_in_use) and invalid_argument.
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
// Values (packet.hpp's is_packet_outcome): a received frame's size; canceled;
//   no_buffer_space from try_transmit (4.4: the ring drains) and from receive (slots);
//   message_too_long from receive, a frame longer than the lease, dropped (4.3: the peer
//   chooses its length). A frame that is malformed, truncated or fails its checksum is
//   delivered, not refused: the stack above counts and drops it (4.3).
// Throws (packet.hpp's raise_packet_failure): io_failure from receive and try_transmit
//   once the device has failed (a broken ring, a device that went away: 4.6), the lease
//   released; invalid_argument from try_transmit for a frame the device cannot carry
//   (empty, or longer than the MTU and header, a VLAN tag's 4 bytes allowed: frame_fits)
//   (R10); state_conflict (closed) on a device that was stopped.
template <class P>
concept packet_device = requires(P& p, vtr::lease l, cancel_token t) {
  { p.receive(std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { p.try_transmit(std::move(l)) } -> std::same_as<outcome<void>>;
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
//    length to each piece's). Values and throws as try_transmit; a frame the device cannot
//    segment (no TCP segment, extension headers, over tso_max_frame) throws
//    invalid_argument (R10).
template <class P>
concept segmenting_packet_device =
    packet_device<P> && requires(P& p, vtr::lease l, std::uint32_t segment_size) {
      { p.try_transmit_segmented(std::move(l), segment_size) } -> std::same_as<outcome<void>>;
    };

// A packet device that says whether its transmit queue has room, so that who makes packets can
// ask before it makes them (net::udp_socket::room_to_send):
//  has_room(frames): whether the next `frames` calls of try_transmit find a place, as far as the
//    device can tell: another reason may still refuse one. It may look at what was sent since,
//    and release those leases. True on a device that doesn't run or has failed: there the send
//    says what is wrong. Nobody is told when room comes back.
// One without it counts as having room, and refuses the frame (no_buffer_space) when it hasn't.
template <class P>
concept bounded_packet_device = packet_device<P> && requires(P& p, std::size_t frames) {
  { p.has_room(frames) } noexcept -> std::same_as<bool>;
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
// All or nothing: a short transfer is io_failure. A full queue is no_buffer_space, at
// once. No order between operations in flight; a read after a completed write sees it.
// After power loss a write neither flushed nor FUA may be absent, present or partly
// present (whole blocks, any subset, a block torn), in any order relative to other such
// writes. Cancellation is best effort: canceled, or the real result; a canceled write
// leaves its range unspecified.
// Values (is_outcome): the bytes moved; canceled; no_buffer_space for a full queue (4.4:
//   the caller waits for a completion and resubmits). flush() keeps the same two.
// Throws (block.hpp's raise_block_failure, from the awaiter's await_resume; every
//   implementation's policies derive from block_failures): invalid_argument
//   (invalid_argument) for a bad range, size, count, alignment or a transfer over
//   max_transfer_blocks, before the device sees it (R10: misuse throws, it does not become
//   a panic); state_conflict (read_only) for a write to a read-only device;
//   invalid_argument (unsupported) for a request the device says it does not support;
//   io_failure for a device fault, a short transfer, a command that timed out or a medium
//   that went away, its code kept (4.6: the caller, a file system, cannot go on as if it
//   had the blocks); state_conflict (closed) on a device that was stopped. The lease is
//   released on a throw: back in its pool, and the device serves the next request.
//   Opening the device (the implementation's) is outside the concept.
template <class B>
concept block_device = requires(B& b, const B& cb, std::uint64_t lba, std::uint32_t n, vtr::lease l,
                                cancel_token t, block_write o) {
  { cb.geometry() } -> std::same_as<block_geometry>;
  { b.read_blocks(lba, n, std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { b.write_blocks(lba, std::move(l), t) } -> awaiter_of<completion<std::size_t>>;
  { b.write_blocks(lba, std::move(l), t, o) } -> awaiter_of<completion<std::size_t>>;
  { b.flush(t) } -> awaiter_of<outcome<void>>;
};

// Something that delivers completions: a ring, a device, a protocol stack, the simulator.
//  poll(): deliver whatever is ready without blocking; true if anything was done. A
//    failure it meets is delivered to the operations it concerns, as their completions;
//    poll() itself throws nothing (item 6: the executor loop is a noexcept boundary).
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
