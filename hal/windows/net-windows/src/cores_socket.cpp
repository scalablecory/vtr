// A core's part of the UDP sockets that a program has for each processor of the computer
// (vtr/net/cores_socket.hpp).
#include <vtr/net/cores_socket.hpp>

#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/net/system_network.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace vtr::net {

namespace detail {

namespace {

// Room for a datagram. Windows may write to it until a receive has ended, also after the socket and
// the coroutine have gone: whoever has its lease last gives it back.
struct datagram_room {
  std::array<std::byte, cores_socket::largest> bytes;
  void give_back() noexcept { delete this; }
  // Empty when there is no memory.
  static vtr::lease make() noexcept {
    auto* const made = new (std::nothrow) datagram_room;
    return made != nullptr ? vtr::lease::lend(made->bytes, *made) : vtr::lease{};
  }
};

// A coroutine that begins at once and goes with this object, wherever it waits.
class owned {
public:
  struct promise_type {
    owned get_return_object() noexcept {
      return owned(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { vtr::panic("net::cores_socket: a receive threw"); }
  };
  owned() noexcept = default;
  owned(owned&& other) noexcept : frame_(std::exchange(other.frame_, {})) {}
  owned& operator=(owned&&) = delete;
  ~owned() { end(); }
  void end() noexcept {
    if (const auto frame = std::exchange(frame_, {}))
      frame.destroy();
  }

private:
  explicit owned(std::coroutine_handle<promise_type> frame) noexcept : frame_(frame) {}
  std::coroutine_handle<promise_type> frame_;
};

} // namespace

struct cores_sockets {
  struct one {
    explicit one(exec::executor& loop) noexcept : taken(loop) {}
    iocp::udp6_socket socket;
    // What its receive ended with, from then until it is handed out. `room` has the datagram.
    io::outcome<cores_socket::info> got{};
    sync::event taken; // since then
    vtr::lease room;
  };

  explicit cores_sockets(exec::executor& loop) noexcept : waiting(loop) {}

  // Each has at most one place among those that wait to be handed out.
  void push(one& has) noexcept { ready[(first + count++) % ready.size()] = &has; }
  one& pop() noexcept {
    VTR_ASSERT(count != 0); // one coroutine receives
    one& next = *ready[first];
    first = (first + 1) % ready.size();
    --count;
    return next;
  }

  std::vector<std::unique_ptr<one>> sockets;
  std::vector<one*> ready; // a ring of `count` from `first` on
  std::size_t first = 0, count = 0;
  sync::wait_list waiting; // who receives
  bool closed = false;
  unsigned holders = 1;        // held_sockets, of one thread
  std::vector<owned> receives; // one for each socket; first to go, for they use the rest
};

held_sockets::held_sockets(const held_sockets& other) noexcept : it_(other.it_) {
  if (it_ != nullptr)
    ++it_->holders;
}
held_sockets::~held_sockets() {
  if (it_ != nullptr && --it_->holders == 0)
    delete it_;
}

namespace {

// Receives at one of them for as long as its socket is there. It asks for the next datagram, or
// after a failure, only once the last answer was taken: a socket that fails each time is a matter
// of who receives, which waits then.
owned receive_at(cores_sockets& all, cores_sockets::one& here) {
  while (true) {
    if (here.room.empty())
      here.room = datagram_room::make(); // a failure may have taken the last one along
    if (here.room.empty()) {
      here.got = std::unexpected(io::error::no_buffer_space);
    } else {
      here.room.clear();
      try {
        auto got = co_await here.socket.receive_from(std::move(here.room));
        here.got = got.status;
        here.room = std::move(got.buffer);
      } catch (const failure& why) {
        here.got = std::unexpected(why.code());
      }
    }
    here.taken.reset();
    all.push(here);
    all.waiting.wake_one();
    (void)co_await here.taken.wait();
  }
}

} // namespace

} // namespace detail

cores_socket::cores_socket(iocp::port& on, exec::executor& loop, const endpoint_type& at,
                           std::size_t core, std::size_t cores) {
  if (cores == 1) {
    alone_ = plain::bind(on, at);
    return;
  }
  all_ = detail::held_sockets(new detail::cores_sockets(loop));
  const std::size_t processors = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  VTR_ASSERT(cores <= processors); // usable_cores()
  for (std::size_t i = core; i < processors; i += cores) {
    auto& made = *all_->sockets.emplace_back(std::make_unique<detail::cores_sockets::one>(loop));
    made.socket = plain::bind(on, at, {.processor = static_cast<std::uint16_t>(i)});
  }
  all_->ready.resize(all_->sockets.size());
  all_->receives.reserve(all_->sockets.size());
  for (auto& one : all_->sockets)
    all_->receives.push_back(detail::receive_at(*all_.operator->(), *one));
}

iocp::udp6_socket& cores_socket::first() noexcept {
  return all_ ? all_->sockets.front()->socket : alone_;
}

void cores_socket::close() noexcept {
  alone_.close();
  if (!all_ || std::exchange(all_->closed, true))
    return;
  for (auto& one : all_->receives)
    one.end();
  for (auto& one : all_->sockets)
    one->socket.close();
  all_->waiting.wake_all();
}

std::string_view cores_socket::hold_datagrams(std::size_t bytes, std::span<char> room) noexcept {
  if (!all_)
    return system_network::hold_datagrams(alone_, bytes, room);
  // No less than this, however many there are: the first datagrams of some 200 clients.
  constexpr std::size_t least = std::size_t{256} * 1024;
  const std::size_t each = std::max(bytes / all_->sockets.size(), least);
  std::string_view fewer;
  for (const auto& one : all_->sockets)
    if (const auto said = system_network::hold_datagrams(one->socket, each, room); !said.empty())
      fewer = said;
  return fewer;
}

cores_socket::receiving::receiving(cores_socket& of, vtr::lease room, io::cancel_token stop)
    : of_(of.all_), stop_(stop) {
  if (of_)
    room_ = std::move(room);
  else
    direct_.emplace(of.alone_, std::move(room), stop);
}
bool cores_socket::receiving::await_ready() noexcept {
  if (direct_)
    return direct_->it.await_ready();
  return of_->count != 0 || of_->closed;
}
bool cores_socket::receiving::await_suspend(std::coroutine_handle<> waiter) noexcept {
  if (direct_)
    return direct_->it.await_suspend(waiter);
  return of_->waiting.enqueue(w, waiter, stop_);
}
io::completion<cores_socket::info> cores_socket::receiving::await_resume() {
  if (direct_)
    return direct_->it.await_resume();
  if (w.canceled)
    return {std::unexpected(io::error::canceled), std::move(room_)};
  if (of_->closed)
    io::raise_failure(io::error::closed);
  auto& from = of_->pop();
  auto got = from.got;
  if (got) {
    const auto spare = room_.spare();
    const std::size_t came = from.room.size(), size = std::min(came, spare.size());
    if (size != 0) // a lease without room has no address
      std::memcpy(spare.data(), from.room.bytes().data(), size);
    room_.commit(size);
    got->truncated |= size < came;
    got->size = size;
  }
  from.taken.set();
  if (!got && !io::is_datagram_outcome(got.error()))
    io::raise_failure(got.error());
  return {got, std::move(room_)};
}

} // namespace vtr::net
