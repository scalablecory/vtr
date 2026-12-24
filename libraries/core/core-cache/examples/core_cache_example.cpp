// One core takes in a million packets, another works on them and frees them, and both live on
// the same 256 KiB.
#include <cstdio>
#include <new>
#include <thread>
#include <vtr/core-cache/core_cache.hpp>
#include <vtr/sync/rings.hpp>

struct packet {
  unsigned number;
  char bytes[100];
};
constexpr unsigned packets = 1'000'000;

using memory = vtr::core_cache::core_heaps<2>; // for two cores
using mailbox = vtr::sync::spsc_ring<packet*, 64>;

void take_in(memory::cache& mine, mailbox& out) {
  for (unsigned number = 0; number < packets;) {
    void* place = mine.allocate(sizeof(packet));
    if (place == nullptr) { // the other core has them all
      if (mine.collect() == 0)
        std::this_thread::yield();
      continue;
    }
    packet* next = new (place) packet{number++, {}};
    while (!out.try_push(next))
      std::this_thread::yield();
  }
}

unsigned long long work_on(memory::cache& mine, mailbox& in) {
  unsigned long long sum = 0;
  for (unsigned done = 0; done < packets;) {
    const std::size_t taken = in.drain([&](packet*&& next) noexcept {
      sum += next->number;
      mine.deallocate(next); // the other core's: it goes back in batches of 32
    });
    done += static_cast<unsigned>(taken);
    if (taken == 0) { // nothing to do: a good time to send back what is left
      (void)mine.flush();
      std::this_thread::yield();
    }
  }
  return sum;
}

int main() {
  alignas(64) static std::byte region[256 * 1024];
  static memory heaps(region);
  static mailbox box;
  std::jthread network([] { take_in(heaps.on(0), box); });
  const unsigned long long sum = work_on(heaps.on(1), box);
  network.join();
  const auto& taken = heaps.on(0).stats();
  std::printf("%llu packets of %zu bytes, sum %llu\n",
              static_cast<unsigned long long>(taken.allocations), sizeof(packet), sum);
}
