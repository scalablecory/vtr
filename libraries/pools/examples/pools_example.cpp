// pools: a fixed buffer pool handing out leases (returned when the lease dies), and an
// object pool constructing objects in place. Both fail by returning an empty handle when
// exhausted, never by allocating.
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
  vtr::object_pool<session, 2> sessions;
  auto s1 = sessions.acquire(1);
  auto s2 = sessions.acquire(2);
  auto s3 = sessions.acquire(3); // exhausted: empty
  std::printf("sessions %d %d, third %s\n", s1->id, s2->id, s3 ? "granted" : "refused");
  return buffers.available() == 4 && !s3 ? 0 : 1;
}
