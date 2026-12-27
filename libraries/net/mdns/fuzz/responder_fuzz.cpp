// Fuzzes the responder's handling of received messages (`responder::handle` through `run`):
// queries, known answers, probes and their tie-breaks, responses and conflicts, for the
// host's records and two DNS-SD services, over IPv4 or a dual-stack IPv6 socket. A socket
// stub hands it the input's datagrams; a timer stub moves time forward when the responder
// waits, so it probes, announces and serves between datagrams (review P9A-13).
//
// Input: byte 0 bit 0 selects the dual-stack responder, bit 1 with it one that shares its
// computer's port 5353 with other programs, and bit 2 with both one whose name is the computer's
// own. Then datagrams, each
//   [delay: 1 byte, x10 ms] [flags: 1 byte] [length: 2 bytes, big-endian] [message]
// flags: bit 0 sent by unicast (else to the group); bit 1 from a port other than 5353
// (legacy unicast); bits 2-3 the source (another host, a second host, an off-link host,
// ourselves); bit 4 our IPv4 address changes before it arrives; bit 5, where the port is
// shared, our own last message comes back and the given one is skipped.
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vtr/coro/detached.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {

struct input {
  const std::uint8_t* p;
  std::size_t n;
  bool take(std::size_t k) noexcept { return n >= k; }
};

struct fake_timers {
  time::instant t = time::instant{} + time::seconds(1000);
  [[nodiscard]] time::instant now() const noexcept { return t; }
  struct sleep_awaiter {
    fake_timers* s;
    time::instant at;
    io::cancel_token tok;
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    io::result<void> await_resume() noexcept {
      if (tok.requested())
        return std::unexpected(io::error::canceled);
      // Time jumps to the wakeup, at most an hour at a time.
      const time::instant cap = s->t + time::seconds(3600);
      if (s->t < at)
        s->t = at < cap ? at : cap;
      return {};
    }
  };
  sleep_awaiter sleep_until(time::instant at, io::cancel_token tok) noexcept {
    return {this, at, tok};
  }
  // The stub socket answers at once, so a receive's deadline never has to fire.
  struct deadline {
    deadline(fake_timers&, io::cancel_source&, time::instant) noexcept {}
  };
};
static_assert(io::timer_service<fake_timers>);

io::ipv4_address our_v4 = io::ipv4_address::from_octets(10, 0, 0, 1);
io::ipv4_address v4_of(void*) noexcept { return our_v4; }
bool v4_on_link(void*, io::ipv4_address a) noexcept {
  return (a.value >> 8) == (our_v4.value >> 8);
}
std::size_t v6_of(void*, std::span<io::ipv6_address> out) noexcept {
  const io::ipv6_address mine[] = {io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1),
                                   io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1)};
  std::size_t n = 0;
  for (const auto& a : mine)
    if (n < out.size())
      out[n++] = a;
  return n;
}
bool v6_on_link(void*, const io::ipv6_address& a) noexcept { return a.bytes[0] == 0x20; }

template <class E>
struct addressing;
template <>
struct addressing<io::ipv4_endpoint> {
  static io::ipv4_address group() { return mdns::group; }
  static io::ipv4_address host(unsigned which) {
    switch (which) {
    case 0:
      return io::ipv4_address::from_octets(10, 0, 0, 2);
    case 1:
      return io::ipv4_address::from_octets(10, 0, 0, 3);
    case 2:
      return io::ipv4_address::from_octets(192, 0, 2, 9);
    default:
      return our_v4;
    }
  }
  static io::ipv4_address self() { return our_v4; }
};
template <>
struct addressing<io::ipv6_endpoint> {
  static io::ipv6_address group() { return mdns::group6; }
  static io::ipv6_address host(unsigned which) {
    switch (which) {
    case 0:
      return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2);
    case 1:
      return io::ipv6_address::mapped(io::ipv4_address::from_octets(10, 0, 0, 3));
    case 2:
      return io::ipv6_address::from_groups(0x2001, 0xdb9, 0, 0, 0, 0, 0, 9);
    default:
      return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1);
    }
  }
  static io::ipv6_address self() {
    return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1);
  }
};

// What the responder is told of a computer whose other programs use port 5353 too.
struct sharing {
  mdns::own_messages* own;
  fake_timers* timers;
  bool computers; // Our name is the computer's own.
  void state_changed(mdns::state, const char*) noexcept {}
  bool is_computers(const char*) noexcept { return computers; }
  mdns::echo echo_of(std::span<const std::byte> message, const io::ipv6_endpoint& from) noexcept {
    return from.port() == mdns::port ? own->heard(message, 0, timers->now()) : mdns::echo::no;
  }
  void sent(std::span<const std::byte> message) noexcept { own->sent(message, 0, timers->now()); }
  bool is_own(const io::ipv6_address& a) noexcept {
    std::array<io::ipv6_address, 2> mine;
    (void)v6_of(nullptr, mine);
    return a == io::ipv6_address::mapped(our_v4) || std::ranges::find(mine, a) != mine.end();
  }
};

// Hands out the input's datagrams; when they run out, stops the responder.
template <class E>
struct stub_socket {
  using endpoint_type = E;
  input* in;
  fake_timers* timers;
  io::cancel_source* stop;
  bool hears_itself = false;
  std::array<std::byte, 1500> last{}; // the message sent last
  std::size_t last_size = 0;

  struct receive_awaiter {
    stub_socket* s;
    vtr::lease l;
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    io::completion<io::datagram_info<E>> await_resume() noexcept {
      input& src = *s->in;
      if (!src.take(4)) {
        s->stop->request_cancel();
        return {std::unexpected(io::error::canceled), std::move(l)};
      }
      const unsigned delay = src.p[0], flags = src.p[1];
      std::size_t len = std::size_t{src.p[2]} << 8 | src.p[3];
      src.p += 4;
      src.n -= 4;
      if (len > src.n)
        len = src.n;
      s->timers->t = s->timers->t + time::milliseconds(10 * static_cast<std::int64_t>(delay));
      if (flags & 0x10)
        our_v4 = io::ipv4_address{our_v4.value ^ 0x8};
      io::datagram_info<E> info;
      const auto spare = l.spare();
      const bool echo = s->hears_itself && (flags & 0x20) != 0;
      const void* const from = echo ? static_cast<const void*>(s->last.data()) : src.p;
      const std::size_t size = echo ? s->last_size : len;
      const std::size_t k = size < spare.size() ? size : spare.size();
      std::memcpy(spare.data(), from, k);
      l.commit(static_cast<std::uint32_t>(k));
      src.p += len;
      src.n -= len;
      info.size = size;
      info.truncated = k < size;
      info.source = E{addressing<E>::host(echo ? 3 : (flags >> 2) & 3),
                      static_cast<std::uint16_t>(flags & 2 && !echo ? 40000 : mdns::port)};
      info.destination = flags & 1 ? addressing<E>::self() : addressing<E>::group();
      return {info, std::move(l)};
    }
  };
  struct send_awaiter {
    vtr::lease l;
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    io::completion<std::size_t> await_resume() noexcept {
      const std::size_t n = l.size();
      return {n, std::move(l)};
    }
  };
  receive_awaiter receive_from(vtr::lease l, io::cancel_token = {}) noexcept {
    return {this, std::move(l)};
  }
  send_awaiter send_to(vtr::lease l, E, io::cancel_token = {}) noexcept {
    last_size = std::min(l.bytes().size(), last.size());
    std::ranges::copy(l.bytes().first(last_size), last.begin());
    return {std::move(l)};
  }
  [[nodiscard]] E local_endpoint() const noexcept { return E{addressing<E>::self(), mdns::port}; }
};

const std::byte web_txt[] = {std::byte{7},   std::byte{'p'}, std::byte{'a'}, std::byte{'t'},
                             std::byte{'h'}, std::byte{'='}, std::byte{'/'}, std::byte{'a'}};
const mdns::service services[] = {{"Web", "_http._tcp", 80, web_txt},
                                  {"Printer", "_ipp._tcp", 631, {}}};

template <class E, class Observer = mdns::no_observer>
void run_one(input in, [[maybe_unused]] bool computers = false) {
  using socket_type = stub_socket<E>;
  using responder_type =
      mdns::responder<socket_type, fake_timers, Observer, alloc::default_pool, 2>;
  our_v4 = io::ipv4_address::from_octets(10, 0, 0, 1);
  fake_timers timers;
  io::cancel_source stop;
  socket_type sock{&in, &timers, &stop, responder_type::shares_computer};
  fixed_buffer_pool<1500, 8> pool;
  mdns::config c{.seed = random::key{0x6d64, 0x6e73}};
  c.hostname = "box";
  c.on_link = &v4_on_link;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  if constexpr (std::is_same_v<E, io::ipv4_endpoint>) {
    responder_type r(sock, timers, pool, &v4_of, nullptr, c);
    if (!r.set_services(services))
      __builtin_trap();
    start_detached(r.run(stop.token()), &hook);
  } else {
    mdns::own_messages own(random::key{0x6f77, 0x6e});
    Observer observer{};
    if constexpr (responder_type::shares_computer)
      observer = {&own, &timers, computers};
    responder_type r(sock, timers, pool, &v4_of, mdns::ipv6_options{&v6_of, &v6_on_link}, nullptr,
                     c, observer);
    if (!r.set_services(services))
      __builtin_trap();
    start_detached(r.run(stop.token()), &hook);
  }
  // Every awaiter completes at once: run() has ended, and no buffer is held.
  if (!hook.done || pool.available() != 8)
    __builtin_trap();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const input in{data + 1, size - 1};
  if ((data[0] & 3) == 3)
    run_one<io::ipv6_endpoint, sharing>(in, (data[0] & 4) != 0);
  else if (data[0] & 1)
    run_one<io::ipv6_endpoint>(in);
  else
    run_one<io::ipv4_endpoint>(in);
  return 0;
}
