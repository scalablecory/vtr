// A program on every core of this system that has no memory as it opens a port, with real threads:
// `operator new` refuses from a chosen request of the thread on.
#include <array>
#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <optional>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

thread_local int left = INT_MAX;       // requests of this thread that are still granted
thread_local int refused_after_ms = 0; // meanwhile other threads go on

void* take(std::size_t size, std::size_t align) {
  if (left == 0) {
    ::usleep(static_cast<::useconds_t>(refused_after_ms * 1000));
    throw std::bad_alloc();
  }
  --left;
  void* const at = std::aligned_alloc(align, (size + align - 1) / align * align);
  if (at == nullptr)
    std::abort();
  return at;
}

} // namespace

void* operator new(std::size_t size) { return take(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__); }
void* operator new(std::size_t size, std::align_val_t align) {
  return take(size, static_cast<std::size_t>(align));
}
// uring's, whose memory goes back to the operator delete below; no port asks for it.
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
  return std::aligned_alloc(static_cast<std::size_t>(align), size);
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }
void operator delete(void* at, std::align_val_t) noexcept { std::free(at); }
void operator delete(void* at, std::size_t, std::align_val_t) noexcept { std::free(at); }

namespace {

struct notes {
  std::array<std::atomic<std::uint16_t>, 3> port{};
  std::atomic<int> refusals = 0;
  std::atomic<int> listening = 0;
  using shared_by_threads = void;
};

} // namespace

TEST_CASE("net-linux cores: without memory for all threads no program begins on any") {
  if (net::usable_cores() < 3)
    SKIP("fewer than three processors here");
  int with_none = 0;
  bool ran = false;
  for (int granted = 0; !ran && granted < 200; ++granted) {
    std::atomic<int> began = 0;
    left = granted;
    refused_after_ms = 5; // a thread that is there already would begin in this time
    try {
      net::run_on_every_core(
          net::at_most{3},
          [](auto& /*net*/, std::atomic<int>& count) -> task<void> {
            left = INT_MAX;
            ++count;
            co_return;
          },
          began);
      ran = true;
    } catch (const std::bad_alloc&) {
    } catch (const out_of_space&) {
    }
    left = INT_MAX;
    refused_after_ms = 0;
    if (ran)
      break;
    // Both others when it was the first core's own network that found none; never one of them.
    CHECK(began == 0 || began == 2);
    with_none += began == 0;
  }
  CHECK(ran);
  CHECK(with_none > 3);
}

TEST_CASE("net-linux cores: without memory for a port each core can catch it, and try again") {
  if (net::usable_cores() < 3)
    SKIP("fewer than three processors here");
  notes seen;
  net::run_on_every_core(
      net::at_most{3},
      [](auto& net, notes& all) -> task<void> {
        std::optional<net::core_network::listener_type> listener;
        for (int granted = 0; !listener; ++granted) {
          left = granted;
          try {
            listener.emplace(net.listen(
                {io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 0}));
          } catch (const out_of_space& e) {
            left = INT_MAX;
            CHECK(e.is(errc::no_buffer_space));
            ++all.refusals;
          }
          left = INT_MAX;
        }
        all.port[net.core().index()] = listener->local_endpoint().port();
        ++all.listening;
        while (all.listening < 3)
          (void)co_await net.loop().sleep_for(1_ms);
      },
      seen);
  CHECK(seen.refusals > 3);
  CHECK(seen.port[0] != 0);
  CHECK_EQ(seen.port[1].load(), seen.port[0].load());
  CHECK_EQ(seen.port[2].load(), seen.port[0].load());
}
