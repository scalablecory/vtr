// core: byte order and intrusive lists. Builds a big-endian header in place, reads it
// back, and queues objects that carry their own list links (no allocation).
#include <cstdio>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>

struct job : vtr::list_hook {
  int id;
  explicit job(int i) : id(i) {}
};

int main() {
  std::byte header[6]{};
  vtr::store_be16(header, 0x0800);         // an EtherType
  vtr::store_be32(header + 2, 0xc0a80001); // 192.168.0.1
  std::printf("type %04x address %08x\n", vtr::load_be16(header), vtr::load_be32(header + 2));

  job a(1), b(2), c(3);
  vtr::intrusive_list<job> q;
  q.push_back(a);
  q.push_back(b);
  q.push_front(c);
  int sum = 0;
  q.for_each([&](job& j) { sum = sum * 10 + j.id; });
  std::printf("order %d, size %zu\n", sum, q.size());
  while (job* j = q.pop_front())
    (void)j; // the list must be empty when it is destroyed
  return sum == 312 ? 0 : 1;
}
