// What a lookup costs in memory, over real sockets: its coroutine frames, its buffers, and
// whatever else is allocated while it runs, from the default pool or with new.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <span>
#include <type_traits>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
using vtr::testing::counting_frames;

namespace {
std::size_t news = 0; // calls of operator new
}
void* operator new(std::size_t size) {
  ++news;
  if (void* memory = std::malloc(size))
    return memory;
  throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

// Counts the bytes of the frames too: all together, and the most there were at once.
struct my_frames : counting_frames {
  std::size_t bytes = 0, now = 0, peak = 0;
  void* allocate(std::size_t size, std::size_t align = vtr::alloc::natural) noexcept {
    bytes += size;
    now += size;
    peak = std::max(peak, now);
    return counting_frames::allocate(size, align);
  }
  void deallocate(void* memory, std::size_t size,
                  std::size_t align = vtr::alloc::natural) noexcept {
    now -= size;
    counting_frames::deallocate(memory, size, align);
  }
};

using udp_sockets = vtr::uring::legacy::udp_socket_source;
// guide: type
template <std::size_t Slots> // the answers it can keep
using counted_resolver = dns::resolver<udp_sockets, vtr::exec::executor, Slots, my_frames>;

// Your coroutine, which waits for a lookup.
vtr::task<bool> yours(std::allocator_arg_t, my_frames&, auto& resolver) {
  const dns::result found = co_await resolver.resolve("www.example.com", dns::type_a);
  co_return found.code == dns::status::ok;
}
// guide: end

vtr::task<void> measure(const char* what, auto& resolver, my_frames& frames) {
  frames.bytes = 0;
  const auto frames_before = frames.allocations;
  const auto pool_before = vtr::alloc::default_pool::stats().allocations;
  const auto news_before = news;
  // Through a volatile pointer, or an optimizing Clang puts all of it into this frame.
  auto* volatile call = &yours<std::remove_reference_t<decltype(resolver)>>;
  const bool found = co_await call(std::allocator_arg, frames, resolver);
  const auto count = frames.allocations - frames_before;
  // counting_frames passes on to the default pool: what that gave beyond it is not a frame.
  const auto others =
      vtr::alloc::default_pool::stats().allocations - pool_before - count + news - news_before;
  std::printf("%s %s, frames: %zu of %zu bytes together, other allocations: %zu\n", what,
              found ? "found" : "not found", count, frames.bytes, static_cast<std::size_t>(others));
}

// A connect by name over sockets that reach IPv4 and IPv6: two lookups at once, then an attempt.
vtr::task<void> connect(vtr::uring::ring& ring, vtr::exec::executor& loop,
                        vtr::random::key secret) {
  vtr::uring::legacy::udp6_socket_source sockets{vtr::uring::udp6_socket_source{&ring}};
  vtr::uring::legacy::tcp6_stream_source streams{vtr::uring::tcp6_stream_source{&ring}};
  vtr::paged_buffer_pool<> buffers{2048};
  my_frames frames;
  dns::resolver resolver(sockets, streams, loop, buffers, {.seed = secret}, frames);
  const io::ipv6_endpoint server{
      io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), dns::server_port};
  resolver.set_servers(std::span(&server, 1));
  dns::connector connector(resolver, streams, loop, {}, {}, frames);

  const auto pool_before = vtr::alloc::default_pool::stats().allocations;
  const auto made = co_await connector.connect("www.example.com", 80, {});
  const auto others =
      vtr::alloc::default_pool::stats().allocations - pool_before - frames.allocations;
  std::printf("a connect:      %s, frames: %zu, at most %zu bytes at once, from elsewhere: %zu\n",
              made.status == dns::connect_status::connected ? "made" : "failed",
              static_cast<std::size_t>(frames.allocations), frames.peak,
              static_cast<std::size_t>(others));
  std::printf("buffers at once: %zu of 2048 bytes\n", buffers.stats().high_water_live / 2048);
}

vtr::task<void> look_up(auto& resolver, my_frames& frames) {
  co_await measure("the first one: ", resolver, frames);
  resolver.flush(); // forget the answer
  co_await measure("asked again:   ", resolver, frames);
  co_await measure("from the cache:", resolver, frames);
}

} // namespace

int main() {
  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret))
    return 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  udp_sockets sockets{vtr::uring::udp_socket_source{&ring}};
  vtr::paged_buffer_pool<> buffers{2048};

  // guide: make
  my_frames frames;
  counted_resolver<8> resolver(sockets, loop, buffers, {.seed = secret}, frames);
  // guide: end
  const io::ipv4_endpoint server{io::ipv4_address::from_octets(127, 0, 0, 1), dns::server_port};
  resolver.set_servers(std::span(&server, 1));
  vtr::exec::run(loop, look_up(resolver, frames), ring);

  std::printf("buffers at once: %zu of 2048 bytes\n", buffers.stats().high_water_live / 2048);
  std::printf("the resolver: %zu bytes, without a cache %zu\n", sizeof(counted_resolver<8>),
              sizeof(counted_resolver<0>));
  vtr::exec::run(loop, connect(ring, loop, secret), ring);
}
