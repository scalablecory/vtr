#include "native.hpp"

#include <atomic>
#include <memory>
#include <vtr/core/panic.hpp>
#include <vtr/iocp/doorbell.hpp>

namespace vtr::iocp {

namespace {
// NtCancelWaitCompletionPacket: the packet was taken already, or never tied. (ntstatus.h's
// STATUS_CANCELLED; that header and Windows.h cannot both be included as they are.)
constexpr auto status_canceled = static_cast<NTSTATUS>(0xc0000120);
} // namespace

// The one part another thread touches is `rung` and the event. The event is auto-reset and
// stays set until a tie or a packet takes it, so a ring at any moment is either in the count
// that is read next or has left the event set for the next tie.
struct doorbell::state : packet_source {
  explicit state(port& p) noexcept : on(p) {
    pass = [](packet_source& s, bool) noexcept { return static_cast<state&>(s).look(); };
    packet = [](packet_source& s) noexcept {
      auto& arrived = static_cast<state&>(s);
      if (arrived.orphan) {
        delete &arrived;
        return false;
      }
      arrived.tied = false;
      return arrived.look();
    };
  }
  state(const state&) = delete;
  state& operator=(const state&) = delete;
  ~state() {
    for (HANDLE handle : {wait_packet, event})
      if (handle != nullptr)
        ::CloseHandle(handle);
  }

  // Ends the pending wait if it can be, else has the event's next set queue a packet. True
  // when a coroutine ran: it may have destroyed the doorbell, and this with it.
  bool look() noexcept {
    if (waiter == nullptr)
      return false;
    if (!waiter->canceled_) {
      const std::uint64_t count = rung.exchange(0, std::memory_order_acquire);
      if (count == 0) { // a ring already counted had left the event set
        tie();
        return false;
      }
      taken = count;
      waiter->rang_ = true;
    }
    wait_awaiter& ended = *std::exchange(waiter, nullptr);
    ended.pending_ = false;
    ended.cancel_.unregister();
    ended.waiter_.resume();
    return true;
  }

  // With the event set already, Windows queues the packet at once.
  void tie() noexcept {
    if (std::exchange(tied, true))
      return;
    BOOLEAN signaled = FALSE;
    const NTSTATUS status = ::NtAssociateWaitCompletionPacket(wait_packet, on.handle(), event,
                                                              static_cast<packet_source*>(this),
                                                              nullptr, 0, 0, &signaled);
    VTR_ASSERT(status >= 0); // made at open, and in use only while tied
    on.packet_due();
  }

  port& on;
  HANDLE event = nullptr;             // auto-reset
  HANDLE wait_packet = nullptr;       // ties the event to the port, once per tie
  std::atomic<std::uint64_t> rung{0}; // since the last completed wait
  std::uint64_t taken = 0;            // by the last completed wait
  wait_awaiter* waiter = nullptr;     // the pending wait
  bool tied = false;                  // a packet of ours is, or will be, on the port
  bool orphan = false;                // the doorbell is gone; the packet's arrival frees this
};

doorbell doorbell::open(port& p) {
  auto made = std::make_unique<state>(p);
  made->event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (made->event == nullptr)
    io::raise_failure(from_win32(::GetLastError()));
  if (const NTSTATUS status =
          ::NtCreateWaitCompletionPacket(&made->wait_packet, GENERIC_ALL, nullptr);
      status < 0)
    io::raise_failure(from_win32(::RtlNtStatusToDosError(status)));
  return doorbell(made.release());
}

void doorbell::ring() noexcept {
  // The count first: the event says that it is there.
  state_->rung.fetch_add(1, std::memory_order_release);
  ::SetEvent(state_->event);
}

std::uint64_t doorbell::rings() const noexcept { return state_->taken; }

void doorbell::close() noexcept {
  state* s = std::exchange(state_, nullptr);
  if (s == nullptr)
    return;
  VTR_ASSERT(s->waiter == nullptr); // cancel the wait, or destroy its coroutine, first
  s->on.withdraw(*s);
  if (s->tied) {
    const NTSTATUS status = ::NtCancelWaitCompletionPacket(s->wait_packet, TRUE);
    if (status != 0) {
      // The port has taken the packet and is still to reach it, among the others it took.
      VTR_ASSERT(status == status_canceled);
      s->orphan = true;
      return;
    }
    s->on.packet_withdrawn();
  }
  delete s;
}

doorbell::wait_awaiter::~wait_awaiter() {
  if (pending_)
    on_->waiter = nullptr;
}

void doorbell::wait_awaiter::await_suspend(std::coroutine_handle<> waiter) noexcept {
  VTR_ASSERT(on_ != nullptr && on_->waiter == nullptr); // one wait at a time
  waiter_ = waiter;
  pending_ = true;
  on_->waiter = this;
  cancel_.self = this;
  canceled_ = token_.requested();
  if (!canceled_)
    token_.register_callback(cancel_, [](io::cancel_registration* r) noexcept {
      wait_awaiter& self = *static_cast<registration*>(r)->self;
      self.canceled_ = true;
      self.on_->on.serve(*self.on_);
    });
  // Rings that an earlier packet announced with nobody waiting are in the count alone.
  if (canceled_ || on_->rung.load(std::memory_order_relaxed) != 0)
    on_->on.serve(*on_);
  else
    on_->tie();
}

} // namespace vtr::iocp
