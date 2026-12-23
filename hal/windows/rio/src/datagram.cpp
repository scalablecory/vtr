#include "native.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/rio/datagram.hpp>

namespace vtr::rio::detail {

namespace {
constexpr std::size_t line = 64;
constexpr std::size_t lines(std::size_t bytes) noexcept { return (bytes + line - 1) / line * line; }

// What Windows wants beside a datagram's bytes, in registered memory too: a received one's
// two addresses, or a sent one's address and its control data (the segment size).
constexpr std::size_t second_part = 32;
static_assert(sizeof(::SOCKADDR_INET) <= second_part);
constexpr std::size_t receive_extra = line;
constexpr std::size_t send_extra = 2 * line;
constexpr std::size_t control_size = RIO_CMSG_BASE_SIZE + WSA_CMSG_SPACE(sizeof(DWORD));
static_assert(control_size <= line);

// The most one datagram carries over IPv4 (RFC 768, RFC 791).
constexpr std::uint32_t largest_datagram = 65507;

// What a datagram socket's failure means where a stream's code says something else.
io::error datagram_error(std::int32_t status) noexcept {
  switch (status) {
  case WSAECONNRESET: // a port unreachable, met by an earlier send
    return io::error::connection_refused;
  case WSAENETRESET: // the TTL ran out on the way
    return io::error::host_unreachable;
  default:
    return iocp::from_win32(static_cast<std::uint32_t>(status));
  }
}

// A request that ended and waits for a receive_from.
struct arrival {
  std::uint32_t slot;
  std::int32_t status;
  std::uint32_t bytes;
};
} // namespace

struct datagram_state final : socket_state {
  datagram_state(engine& of, const datagram_limits& bounds)
      : socket_state(of), limits(bounds),
        receive_stride(lines(limits.receive_size) + receive_extra),
        send_stride(lines(limits.send_size) + send_extra),
        memory(of.lock(receive_stride * limits.receives + send_stride * limits.sends)),
        arrivals(std::make_unique<arrival[]>(limits.receives)),
        senders(std::make_unique<datagram_op*[]>(limits.sends)),
        free_sends(std::make_unique<std::uint32_t[]>(limits.sends)), free_count(limits.sends) {
    if (memory.empty())
      raise_refusal(of.last_refusal());
    for (std::uint32_t i = 0; i < limits.sends; ++i)
      free_sends[i] = i;
  }

  datagram_limits limits;
  std::size_t receive_stride;
  std::size_t send_stride;
  registered_memory memory; // the receives' slots, then the sends'
  // Datagrams that no receive_from has taken: a ring of `waiting` from `first`. The receive
  // of each is posted again when it is taken.
  std::unique_ptr<arrival[]> arrivals;
  std::uint32_t first = 0;
  std::uint32_t waiting = 0;
  std::uint32_t posted = 0;          // receives that Windows holds
  std::uint32_t queued_receives = 0; // those queued since, not counted in `posted`
  bool receives_deferred = false;    // whether commit() has receives, or sends, to tell of
  bool sends_deferred = false;
  intrusive_list<datagram_op> receivers;
  std::unique_ptr<datagram_op*[]> senders;     // by slot: whose send it is, if anyone's
  std::unique_ptr<std::uint32_t[]> free_sends; // the free slots, `free_count` of them
  std::uint32_t free_count;
  io::error receive_failure{}; // why a receive could not be posted again (deaf())
  bool cancels = false;        // an operation's cancel was asked for
  datagram_stats stats;

  void completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept override;
  bool run() noexcept override;
  void cut() noexcept override {} // only a stream waits for its peer after it was closed

  std::byte* receive_slot(std::uint32_t i) const noexcept {
    return memory.bytes().data() + receive_stride * i;
  }
  std::byte* send_slot(std::uint32_t i) const noexcept {
    return memory.bytes().data() + receive_stride * limits.receives + send_stride * i;
  }
  // Nothing waits, and no receive is left that could bring anything.
  bool deaf() const noexcept {
    return receive_failure != io::error{} && waiting + posted + queued_receives == 0;
  }
  // The memory of a closed socket goes back with its last request, however long its handle
  // stays.
  void free_if_ended() noexcept {
    if (!open && outstanding == 0)
      memory = registered_memory{};
  }
  void post(std::uint32_t slot) noexcept;
  void take(datagram_op& op) noexcept;
  bool serve_receivers() noexcept;
  void commit() noexcept;
  bool end_receivers(io::error code, bool all) noexcept;
  bool end_canceled_sends() noexcept;
  io::error start(datagram_op& op, const iocp::socket_address& to, std::uint32_t segment) noexcept;
};

// Queues the receive of `slot`; commit() tells Windows.
void datagram_state::post(std::uint32_t slot) noexcept {
  std::byte* at = receive_slot(slot);
  RIO_BUF from = part(memory, at, sizeof(::SOCKADDR_INET));
  RIO_BUF to = part(memory, at + second_part, sizeof(::SOCKADDR_INET));
  RIO_BUF data = part(memory, at + receive_extra, limits.receive_size);
  const auto id = std::uint64_t{slot};
  if (functions().RIOReceiveEx(requests(), &data, 1, &to, &from, nullptr, nullptr, RIO_MSG_DEFER,
                               reinterpret_cast<void*>(id)) == FALSE) {
    receive_failure = last_error();
    on->due(*this);
    return;
  }
  ++queued_receives;
  receives_deferred = true;
  on->started(*this);
  on->due(*this);
}

// Hands the oldest datagram that waits to `op`, and its receive back to Windows.
void datagram_state::take(datagram_op& op) noexcept {
  const arrival next = arrivals[first];
  first = first + 1 == limits.receives ? 0 : first + 1;
  --waiting;
  const std::byte* at = receive_slot(next.slot);
  // One that was longer than the slot fills it, and says so.
  if (next.status == 0 || next.status == WSAEMSGSIZE) {
    op.size = std::min(next.bytes, op.buffer.tailroom());
    op.truncated = next.status != 0 || op.size != next.bytes;
    if (op.size != 0)
      std::memcpy(op.buffer.append(op.size).data(), at + receive_extra, op.size);
    std::memcpy(op.source.bytes.data(), at, op.source.bytes.size());
    std::memcpy(op.arrived.bytes.data(), at + second_part, op.arrived.bytes.size());
  } else {
    op.code = datagram_error(next.status);
  }
  post(next.slot);
}

bool datagram_state::serve_receivers() noexcept {
  bool resumed = false;
  while (waiting != 0 && !receivers.empty()) {
    datagram_op& op = *receivers.pop_front();
    op.cancel.unregister();
    take(op);
    resumed |= resume(op.waiter);
  }
  return resumed;
}

void datagram_state::commit() noexcept {
  if (!open)
    return;
  if (std::exchange(receives_deferred, false)) {
    posted += std::exchange(queued_receives, 0);
    ++on->counts().commits;
    const BOOL done = functions().RIOReceiveEx(requests(), nullptr, 0, nullptr, nullptr, nullptr,
                                               nullptr, RIO_MSG_COMMIT_ONLY, nullptr);
    VTR_ASSERT(done != FALSE); // it fails only for a queue that is not one
  }
  if (std::exchange(sends_deferred, false)) {
    ++on->counts().commits;
    const BOOL done = functions().RIOSendEx(requests(), nullptr, 0, nullptr, nullptr, nullptr,
                                            nullptr, RIO_MSG_COMMIT_ONLY, nullptr);
    VTR_ASSERT(done != FALSE);
  }
}

// Ends the waiting receives, or only the canceled ones, with `code`. True when a coroutine
// was resumed.
bool datagram_state::end_receivers(io::error code, bool all) noexcept {
  bool resumed = false;
  for (;;) {
    datagram_op* found = nullptr;
    receivers.for_each([&](datagram_op& op) {
      if (found == nullptr && (all || op.canceled))
        found = &op;
    });
    if (found == nullptr)
      return resumed;
    intrusive_list<datagram_op>::erase(*found);
    found->cancel.unregister();
    found->code = code;
    resumed |= resume(found->waiter); // it may change the list: searched again
  }
}

// Ends the canceled sends. Their datagrams go out.
bool datagram_state::end_canceled_sends() noexcept {
  bool resumed = false;
  for (std::uint32_t i = 0; i < limits.sends; ++i) {
    datagram_op* op = senders[i];
    if (op == nullptr || !op->canceled)
      continue;
    senders[i] = nullptr;
    op->send_slot = 0;
    op->code = io::error::canceled;
    resumed |= resume(op->waiter);
  }
  return resumed;
}

bool datagram_state::run() noexcept {
  commit();
  bool resumed = false;
  if (std::exchange(cancels, false)) {
    resumed |= end_receivers(io::error::canceled, false);
    resumed |= end_canceled_sends();
  }
  free_if_ended();
  if (!open)
    resumed |= end_receivers(io::error::closed, true);
  else if (deaf())
    resumed |= end_receivers(receive_failure, true);
  return resumed;
}

void datagram_state::completed(std::uint64_t id, std::int32_t status,
                               std::uint32_t bytes) noexcept {
  free_if_ended();
  if (id < limits.receives) {
    if (!open)
      return;
    // Windows may start a queued receive before it is told to.
    if (posted == 0)
      posted = std::exchange(queued_receives, 0);
    --posted;
    if (status == 0 || status == WSAEMSGSIZE)
      ++stats.received;
    if (posted == 0)
      ++stats.dry;
    std::uint32_t last = first + waiting;
    if (last >= limits.receives)
      last -= limits.receives;
    arrivals[last] = {static_cast<std::uint32_t>(id), status, bytes};
    ++waiting;
    serve_receivers();
    return;
  }
  const auto slot = static_cast<std::uint32_t>(id - limits.receives);
  free_sends[free_count++] = slot;
  stats.sent += status == 0;
  datagram_op* op = std::exchange(senders[slot], nullptr);
  if (op == nullptr)
    return; // canceled or dropped
  op->cancel.unregister();
  op->send_slot = 0;
  op->size = bytes;
  if (status != 0)
    op->code = open ? datagram_error(status) : io::error::closed;
  resume(op->waiter);
}

// --- what the socket calls ----------------------------------------------------------------

namespace {
void on_cancel(io::cancel_registration* registration) noexcept {
  datagram_op& op = *static_cast<datagram_op::registration*>(registration)->op;
  op.canceled = true;
  op.state->cancels = true;
  op.state->on->due(*op.state);
}
bool ended(datagram_op& op, io::error code) noexcept {
  op.code = code;
  return true;
}
} // namespace

datagram_op::~datagram_op() {
  cancel.unregister();
  if (linked())
    intrusive_list<datagram_op>::erase(*this);
  if (send_slot != 0)
    state->senders[send_slot - 1] = nullptr;
}

bool start_receive(datagram_op& op) noexcept {
  datagram_state* state = op.state;
  if (state == nullptr || !state->open)
    return ended(op, io::error::closed);
  if (op.token.requested())
    return ended(op, io::error::canceled);
  if (state->receivers.empty()) {
    // At most as many as there are receives: the next ones come with a pass of the loop.
    if (state->waiting != 0) {
      state->take(op);
      return true;
    }
    if (state->deaf())
      return ended(op, state->receive_failure);
  }
  state->receivers.push_back(op);
  op.token.register_callback(op.cancel, &on_cancel);
  return false;
}

// Queues the send of `op`; commit() tells Windows. Returns the code it failed with.
io::error datagram_state::start(datagram_op& op, const iocp::socket_address& to,
                                std::uint32_t segment) noexcept {
  const auto bytes = op.buffer.bytes();
  if (segment > largest_datagram)
    return io::error::invalid_argument; // no_segment too
  if (bytes.size() > limits.send_size || (segment == 0 && bytes.size() > largest_datagram))
    return io::error::message_too_long;
  if (free_count == 0)
    return io::error::no_buffer_space;
  const std::uint32_t slot = free_sends[free_count - 1];
  std::byte* at = send_slot(slot);
  if (!bytes.empty())
    std::memcpy(at + send_extra, bytes.data(), bytes.size());
  std::memset(at, 0, sizeof(::SOCKADDR_INET));
  std::memcpy(at, to.bytes.data(), static_cast<std::size_t>(to.size));
  RIO_BUF data = part(memory, at + send_extra, bytes.size());
  RIO_BUF remote = part(memory, at, sizeof(::SOCKADDR_INET));
  RIO_BUF control = part(memory, at + line, control_size);
  if (segment != 0) {
    std::memset(at + line, 0, control_size);
    auto* list = reinterpret_cast<RIO_CMSG_BUFFER*>(at + line);
    list->TotalLength = static_cast<ULONG>(control_size);
    ::WSACMSGHDR* header = RIO_CMSG_FIRSTHDR(list);
    header->cmsg_len = WSA_CMSG_LEN(sizeof(DWORD));
    header->cmsg_level = IPPROTO_UDP;
    header->cmsg_type = UDP_SEND_MSG_SIZE;
    const DWORD size = segment;
    std::memcpy(WSA_CMSG_DATA(header), &size, sizeof size);
  }
  const std::uint64_t id = std::uint64_t{limits.receives} + slot;
  if (functions().RIOSendEx(requests(), &data, 1, nullptr, &remote,
                            segment != 0 ? &control : nullptr, nullptr, RIO_MSG_DEFER,
                            reinterpret_cast<void*>(id)) == FALSE)
    return datagram_error(::WSAGetLastError());
  --free_count;
  senders[slot] = &op;
  op.send_slot = slot + 1;
  sends_deferred = true;
  on->started(*this);
  on->due(*this);
  return {};
}

bool start_send(datagram_op& op, const iocp::socket_address& to, std::uint32_t segment) noexcept {
  datagram_state* state = op.state;
  if (state == nullptr || !state->open)
    return ended(op, io::error::closed);
  if (op.token.requested())
    return ended(op, io::error::canceled);
  if (const io::error code = state->start(op, to, segment); code != io::error{})
    return ended(op, code);
  op.token.register_callback(op.cancel, &on_cancel);
  return false;
}

datagram_state* open_datagram(engine& on, iocp::native_socket socket,
                              const datagram_limits& limits) {
  constexpr std::uint32_t most = std::numeric_limits<std::uint32_t>::max() / 2;
  if (limits.receives == 0 || limits.receive_size == 0 || limits.sends == 0 ||
      limits.send_size == 0 || limits.receives > most || limits.sends > most)
    io::raise_failure(io::error::invalid_argument);
  auto state = std::make_unique<datagram_state>(on, limits);
  if (!on.open_queue(*state, socket, limits.receives, limits.sends))
    raise_refusal(on.last_refusal());
  on.handle_made();
  datagram_state& made = *state.release();
  for (std::uint32_t i = 0; i < limits.receives; ++i)
    made.post(i);
  made.commit(); // what arrives before the first pass finds them posted
  return &made;
}

void close_datagram(datagram_state* state) noexcept {
  if (state == nullptr || !state->open)
    return;
  // The caller closes the socket itself next, which ends the requests.
  state->on->socket_closed(*state);
  state->on->due(*state);
}

void release_datagram(datagram_state* state) noexcept {
  if (state == nullptr)
    return;
  state->on->handle_gone();
  state->handle_gone = true;
  state->on->release_if_done(*state);
}

datagram_stats datagram_counts(const datagram_state* state) noexcept {
  return state != nullptr ? state->stats : datagram_stats{};
}
std::size_t datagram_bytes(const datagram_state* state) noexcept {
  return state != nullptr ? state->memory.bytes().size() : 0;
}

} // namespace vtr::rio::detail
