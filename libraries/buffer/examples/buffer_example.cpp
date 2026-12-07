// Builds a packet in a lease with headroom, then shares it and keeps a slice of the payload.
#include <cstdio>
#include <cstring>
#include <vtr/buffer/shared.hpp>

int main() {
  alignas(64) static std::byte storage[512];
  auto l = vtr::lease::borrow(storage);
  l.clear(64);                                 // leave room for headers
  std::memcpy(l.append(5).data(), "hello", 5); // payload
  std::memcpy(l.prepend(4).data(), "HDR:", 4); // header in front, no copy of the payload
  std::printf("packet: %.*s\n", static_cast<int>(l.size()),
              reinterpret_cast<char*>(l.bytes().data()));
  auto whole = vtr::share<vtr::local_count>(std::move(l));
  auto payload = whole.sub(4, 5);
  whole.reset();
  std::printf("payload slice: %.*s (refs %u)\n", static_cast<int>(payload.size()),
              reinterpret_cast<const char*>(payload.bytes().data()), payload.use_count());
}
