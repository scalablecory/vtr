// pools: a fixed buffer pool handing out leases (returned when the lease dies), and an
// object pool constructing objects in place in slots it takes from the pages as it grows.
// The buffer pool fails by returning an empty lease when exhausted, never by allocating.
#include <cstdio>
#include <cstring>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/object_pool.hpp>

namespace {
struct session {
  int id;
  explicit session(int i) noexcept : id(i) {}
};
} // namespace

int main() {
  vtr::fixed_buffer_pool<2048, 4> buffers;
  {
    vtr::lease a = buffers.try_acquire(64); // 64 bytes of headroom for headers
    std::memcpy(a.append(5).data(), "hello", 5);
    std::printf("lease: %u bytes, headroom %u; pool has %u of %u free\n", a.size(), a.headroom(),
                buffers.available(), buffers.count());
  } // the lease goes back here
  vtr::object_pool<session> sessions; // takes a slab of pages at the first acquire
  auto s1 = sessions.acquire(1);
  auto s2 = sessions.acquire(2);
  std::printf("sessions %d %d live %zu, %u slots a slab\n", s1->id, s2->id, sessions.live(),
              sessions.slots_per_slab());
  s1.reset(); // destroyed; its slot is free again
  return buffers.available() == 4 && sessions.live() == 1 ? 0 : 1;
}
