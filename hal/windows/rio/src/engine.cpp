#include "native.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <new>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::rio {

namespace {
// Fills functions(). Throws: invalid_argument (unsupported) without Registered I/O;
// out_of_space when there is no socket to ask for it with.
void find_functions() {
  RIO_EXTENSION_FUNCTION_TABLE& found = functions();
  if (found.cbSize != 0)
    return;
  const SOCKET socket = ::WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0,
                                     WSA_FLAG_REGISTERED_IO | WSA_FLAG_NO_HANDLE_INHERIT);
  if (socket == INVALID_SOCKET) {
    const io::error code = iocp::from_win32(static_cast<std::uint32_t>(::WSAGetLastError()));
    if (code == io::error::no_descriptors || code == io::error::no_buffer_space)
      io::raise_failure(code);
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  }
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

// The options, if they can be served.
const engine_options& checked(const engine_options& options) {
  // A buffer lies in one registration, its size rounded up to the pool's alignment.
  if (options.close_wait.ns <= 0 ||
      options.buffer_size > largest_registration - buffer_pool::alignment)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  find_functions();
  return options;
}
// The completion queue's room at first; it doubles as sockets are made.
constexpr std::uint32_t first_queue_size = 64;
} // namespace

RIO_EXTENSION_FUNCTION_TABLE& functions() noexcept {
  static RIO_EXTENSION_FUNCTION_TABLE table{};
  return table;
}

void raise_refusal(const refusal& why) {
  if (why.what == resource::memory)
    throw std::bad_alloc();
  io::raise_failure(why.windows_error != 0 ? iocp::from_win32(why.windows_error)
                                           : io::error::no_buffer_space);
}

// --- the engine ---------------------------------------------------------------------------

struct engine::notice : iocp::packet_source {
  engine* self = nullptr; // null once the engine is gone
  ::OVERLAPPED unused{};  // Windows wants one for the packet, and does not write it
};

engine::engine(iocp::port& port, const engine_options& options)
    : port_(port), options_(checked(options)), account_{.limit = options.locked_bytes},
      // A pool that no stream takes from never registers anything.
      pool_(std::max(options.buffer_size, 1u), account_, refused_) {
  if (options.buffer_size != 0) {
    unread_ = lock(unread_bytes);
    if (unread_.empty())
      raise_refusal(refused_);
  }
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
  RIO_CQ queue = functions().RIOCreateCompletionQueue(first_queue_size, &how);
  if (queue == RIO_INVALID_CQ)
    io::raise_failure(last_error());
  queue_ = queue;
  queue_size_ = first_queue_size;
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
  for (const registered_pool* each : slots_)
    delete each;
  port_.withdraw(*notice_);
  functions().RIOCloseCompletionQueue(static_cast<RIO_CQ>(queue_));
  if (!notified_) {
    delete notice_;
    return;
  }
  // The packet was asked for with a request outstanding, and that request has ended, so
  // the packet is on its way. The notice frees itself when the port takes it.
  notice_->self = nullptr;
}

registered_pool& engine::slots(std::uint32_t size, bool promised) {
  for (registered_pool* each : slots_)
    if (each->buffer_size() == size && each->promises() == promised)
      return *each;
  slots_.reserve(slots_.size() + 1);
  slots_.push_back(new registered_pool(size, account_, refused_, promised));
  return *slots_.back();
}

// Resets the closing connection that has waited longest. False when there is none.
bool engine::evict() noexcept {
  if (oldest_ == nullptr)
    return false;
  cut_off(*oldest_, stats_.closed_evicted);
  return true;
}

// Has the completion queue hold `requests` more. Those of closed sockets that have not
// ended need their places too.
bool engine::make_room(std::uint32_t requests) noexcept {
  const std::uint64_t needed = std::uint64_t{reserved_} + draining_ + requests;
  if (needed <= queue_size_)
    return true;
  refused_ = {resource::completion_queue, WSAENOBUFS};
  if (needed > RIO_MAX_CQ_SIZE)
    return false;
  const std::uint64_t doubled = std::min<std::uint64_t>(queue_size_ * 2ull, RIO_MAX_CQ_SIZE);
  // Windows takes over what is in the queue, and the packet that was asked for.
  for (const std::uint64_t size : {std::max(doubled, needed), needed}) {
    if (functions().RIOResizeCompletionQueue(static_cast<RIO_CQ>(queue_),
                                             static_cast<DWORD>(size)) != FALSE) {
      queue_size_ = static_cast<std::uint32_t>(size);
      return true;
    }
    refused_.windows_error = static_cast<std::uint32_t>(::WSAGetLastError());
  }
  return false;
}

bool engine::open_queue(detail::socket_state& state, iocp::native_socket socket,
                        std::uint32_t receives, std::uint32_t sends) noexcept {
  const std::uint32_t requests = receives + sends;
  if (requests > RIO_MAX_CQ_SIZE) { // no other socket's place would do
    refused_ = {resource::completion_queue, WSAENOBUFS};
    return false;
  }
  if (state.is_connection && options_.connections != 0) {
    while (connections_ >= options_.connections)
      if (!evict()) {
        refused_ = {resource::connections, 0};
        return false;
      }
  }
  RIO_CQ queue = static_cast<RIO_CQ>(queue_);
  const refusal before = refused_;
  for (;;) {
    if (make_room(requests)) {
      RIO_RQ made =
          functions().RIOCreateRequestQueue(socket, receives, 1, sends, 1, queue, queue, &state);
      if (made != RIO_INVALID_RQ) {
        state.queue = made;
        break;
      }
      refused_ = {resource::request_queue, static_cast<std::uint32_t>(::WSAGetLastError())};
      if (refused_.windows_error != WSAENOBUFS)
        return false; // the socket's own fault: no other has to go for it
    }
    if (!evict())
      return false;
  }
  refused_ = before;
  state.open = true;
  state.share = requests;
  reserved_ += requests;
  connections_ += state.is_connection;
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
  connections_ -= state.is_connection;
  draining_ += state.outstanding;
}

void engine::begin_closing(detail::socket_state& state) noexcept {
  state.is_closing = true;
  state.closing_until = iocp::monotonic_clock{}.now() + options_.close_wait;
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
  const std::uint32_t most = queue_size_;
  for (std::uint32_t taken = 0; outstanding_ != 0 && taken < most;) {
    const ULONG count = functions().RIODequeueCompletion(static_cast<RIO_CQ>(queue_),
                                                         results.data(), results.size());
    if (count == RIO_CORRUPT_CQ)
      panic("rio: Windows reports a corrupt completion queue");
    if (count == 0)
      break;
    any = true;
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
