#include "native.hpp"

#include <array>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::rio {

namespace {
// Fills functions(). Throws: invalid_argument (unsupported) without Registered I/O.
void find_functions() {
  RIO_EXTENSION_FUNCTION_TABLE& found = functions();
  if (found.cbSize != 0)
    return;
  const SOCKET socket = ::WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0,
                                     WSA_FLAG_REGISTERED_IO | WSA_FLAG_NO_HANDLE_INHERIT);
  if (socket == INVALID_SOCKET)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  RIO_EXTENSION_FUNCTION_TABLE table{};
  GUID id = WSAID_MULTIPLE_RIO;
  DWORD size = 0;
  const int code = ::WSAIoctl(socket, SIO_GET_MULTIPLE_EXTENSION_FUNCTION_POINTER, &id, sizeof id,
                              &table, sizeof table, &size, nullptr, nullptr);
  ::closesocket(socket);
  if (code != 0 || table.cbSize < sizeof table)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  found = table;
}

// The limits, if they can be served.
const engine_limits& checked(const engine_limits& limits) {
  if (limits.requests == 0 || limits.requests > RIO_MAX_CQ_SIZE / 2 || limits.close_wait.ns <= 0 ||
      (limits.buffers != 0 && limits.buffer_size == 0))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  find_functions();
  return limits;
}
// What a pool without buffers is made with.
constexpr std::uint32_t size_of(const engine_limits& limits) noexcept {
  return limits.buffers == 0 ? 1 : limits.buffer_size;
}
} // namespace

RIO_EXTENSION_FUNCTION_TABLE& functions() noexcept {
  static RIO_EXTENSION_FUNCTION_TABLE table{};
  return table;
}

// --- registered memory --------------------------------------------------------------------

registered_memory::registered_memory(std::size_t bytes) {
  if (bytes > std::numeric_limits<DWORD>::max())
    vtr::raise<vtr::invalid_argument>(io::error::out_of_range);
  void* pages = alloc::pages::allocate(bytes);
  if (pages == nullptr)
    throw std::bad_alloc();
  RIO_BUFFERID id =
      functions().RIORegisterBuffer(static_cast<char*>(pages), static_cast<DWORD>(bytes));
  if (id == RIO_INVALID_BUFFERID) {
    const io::error code = last_error();
    alloc::pages::deallocate(pages, bytes);
    io::raise_failure(code);
  }
  base_ = static_cast<std::byte*>(pages);
  size_ = bytes;
  id_ = id;
}

registered_memory::~registered_memory() {
  if (base_ == nullptr)
    return;
  functions().RIODeregisterBuffer(static_cast<RIO_BUFFERID>(id_));
  alloc::pages::deallocate(base_, size_);
}

// --- the engine ---------------------------------------------------------------------------

struct engine::notice : iocp::packet_source {
  engine* self = nullptr; // null once the engine is gone
  ::OVERLAPPED unused{};  // Windows wants one for the packet, and does not write it
};

engine::engine(iocp::port& port, const engine_limits& limits)
    : port_(port), limits_(checked(limits)),
      memory_(unread_bytes + buffer_pool::memory_required(size_of(limits), limits.buffers)),
      pool_(memory_.bytes().subspan(unread_bytes), size_of(limits), limits.buffers) {
  auto made = std::make_unique<notice>();
  made->self = this;
  made->pass = [](iocp::packet_source& s, bool blocking) noexcept {
    return static_cast<notice&>(s).self->pass(blocking);
  };
  made->packet = [](iocp::packet_source& s) noexcept {
    auto& arrived = static_cast<notice&>(s);
    if (arrived.self == nullptr) {
      delete &arrived;
      return false;
    }
    arrived.self->notified_ = false;
    return arrived.self->collect();
  };
  RIO_NOTIFICATION_COMPLETION how{};
  how.Type = RIO_IOCP_COMPLETION;
  how.Iocp.IocpHandle = port.handle();
  how.Iocp.CompletionKey = static_cast<iocp::packet_source*>(made.get());
  how.Iocp.Overlapped = &made->unused;
  // Twice the requests that open sockets may have: those of closed ones may still arrive.
  RIO_CQ queue = functions().RIOCreateCompletionQueue(limits.requests * 2, &how);
  if (queue == RIO_INVALID_CQ)
    io::raise_failure(last_error());
  queue_ = queue;
  notice_ = made.release();
}

engine::~engine() {
  VTR_ASSERT(handles_ == 0); // every stream and socket is destroyed before the engine
  while (oldest_ != nullptr)
    cut_off(*oldest_, stats_.closed_evicted);
  while (outstanding_ != 0 || due_head_ != nullptr) {
    run_due();
    if (!collect())
      ::SwitchToThread();
  }
  port_.withdraw(*notice_);
  functions().RIOCloseCompletionQueue(static_cast<RIO_CQ>(queue_));
  if (notified_ && packet_sure_) {
    notice_->self = nullptr; // it frees itself when the port takes the packet
    return;
  }
  if (notified_) // nothing ended since it was asked for, and nothing will
    port_.packet_withdrawn();
  delete notice_;
}

bool engine::reserve(std::uint32_t requests) noexcept {
  if (requests > limits_.requests)
    return false;
  while (reserved_ + requests > limits_.requests) {
    if (oldest_ == nullptr)
      return false;
    cut_off(*oldest_, stats_.closed_evicted);
  }
  // What closed sockets have not finished still needs its room in the queue.
  if (reserved_ + requests + draining_ > limits_.requests * 2)
    return false;
  reserved_ += requests;
  return true;
}

bool engine::open_queue(detail::socket_state& state, iocp::native_socket socket,
                        std::uint32_t receives, std::uint32_t sends) noexcept {
  RIO_CQ queue = static_cast<RIO_CQ>(queue_);
  RIO_RQ made =
      functions().RIOCreateRequestQueue(socket, receives, 1, sends, 1, queue, queue, &state);
  if (made == RIO_INVALID_RQ)
    return false;
  state.queue = made;
  state.open = true;
  state.share = receives + sends;
  return true;
}

void engine::due(detail::socket_state& state) noexcept {
  if (std::exchange(state.is_due, true))
    return;
  state.due_next = nullptr;
  (due_tail_ != nullptr ? due_tail_->due_next : due_head_) = &state;
  due_tail_ = &state;
  port_.serve(*notice_);
}

void engine::started(detail::socket_state& state) noexcept {
  ++state.outstanding;
  ++outstanding_;
  port_.serve(*notice_);
}

void engine::socket_closed(detail::socket_state& state) noexcept {
  state.open = false;
  reserved_ -= std::exchange(state.share, 0);
  draining_ += state.outstanding;
}

void engine::begin_closing(detail::socket_state& state) noexcept {
  state.is_closing = true;
  state.closing_until = iocp::monotonic_clock{}.now() + limits_.close_wait;
  state.older = newest_;
  state.newer = nullptr;
  (newest_ != nullptr ? newest_->newer : oldest_) = &state;
  newest_ = &state;
  ++closing_;
  port_.serve(*notice_);
}

void engine::end_closing(detail::socket_state& state) noexcept {
  if (!std::exchange(state.is_closing, false))
    return;
  (state.older != nullptr ? state.older->newer : oldest_) = state.newer;
  (state.newer != nullptr ? state.newer->older : newest_) = state.older;
  --closing_;
}

void engine::cut_off(detail::socket_state& state, std::uint64_t& count) noexcept {
  ++count;
  end_closing(state);
  detail::in_event(state, [&] { state.cut(); });
}

void engine::release_if_done(detail::socket_state& state) noexcept {
  if (state.handle_gone && !state.open && state.in_event == 0 && state.outstanding == 0 &&
      !state.is_due)
    delete &state;
}

bool engine::run_due() noexcept {
  // Those listed now: what they start waits for the next pass.
  detail::socket_state* next = std::exchange(due_head_, nullptr);
  due_tail_ = nullptr;
  bool resumed = false;
  while (next != nullptr) {
    detail::socket_state& state = *next;
    next = state.due_next;
    state.is_due = false;
    detail::in_event(state, [&] { resumed |= state.run(); });
  }
  return resumed;
}

bool engine::collect() noexcept {
  std::array<RIORESULT, 64> results;
  bool any = false;
  // At most one queue's worth: what the resumed coroutines start waits for the next pass.
  for (std::uint32_t taken = 0; outstanding_ != 0 && taken < limits_.requests * 2;) {
    const ULONG count = functions().RIODequeueCompletion(static_cast<RIO_CQ>(queue_),
                                                         results.data(), results.size());
    if (count == RIO_CORRUPT_CQ)
      panic("rio: Windows reports a corrupt completion queue");
    if (count == 0)
      break;
    any = packet_sure_ = true;
    taken += count;
    stats_.completions += count;
    for (const RIORESULT& result : std::span(results).first(count)) {
      auto& state = *reinterpret_cast<detail::socket_state*>(result.SocketContext);
      --outstanding_;
      --state.outstanding;
      if (!state.open)
        --draining_;
      detail::in_event(state, [&] {
        state.completed(result.RequestContext, result.Status, result.BytesTransferred);
      });
    }
  }
  if (outstanding_ != 0 || closing_ != 0)
    port_.serve(*notice_);
  return any;
}

void engine::notify() noexcept {
  if (std::exchange(notified_, true))
    return;
  // Asked with something in the queue already, Windows sends the packet at once: nothing
  // is slept through.
  packet_sure_ = false;
  ++stats_.notifies;
  const INT code = functions().RIONotify(static_cast<RIO_CQ>(queue_));
  VTR_ASSERT(code == ERROR_SUCCESS); // the queue is ours, and no packet is due
  port_.packet_due();
}

bool engine::pass(bool blocking) noexcept {
  bool any = run_due();
  any |= collect();
  if (oldest_ != nullptr) {
    const time::instant now = iocp::monotonic_clock{}.now();
    while (oldest_ != nullptr && oldest_->closing_until <= now) {
      cut_off(*oldest_, stats_.closed_expired);
      any = true;
    }
  }
  if (any || !blocking)
    return any;
  if (outstanding_ != 0)
    notify();
  if (oldest_ != nullptr)
    port_.wake_by(oldest_->closing_until);
  return false;
}

} // namespace vtr::rio
