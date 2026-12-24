// Follows the address and the name server with plain Windows calls: no coroutine, no port.
#include <windows.h>

#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <vtr/iphelper/network.hpp>

namespace io = vtr::io;
namespace iphelper = vtr::iphelper;

namespace {

struct network {
  io::ipv4_address address{};
  std::array<io::ipv4_address, 1> server{};
  bool operator==(const network&) const = default;
};

network look() {
  network now;
  now.address = iphelper::read_interface(iphelper::default_interface(), {}).address;
  iphelper::name_servers(now.server);
  return now;
}

void show(const network& now) {
  char address[32] = {}, server[32] = {};
  io::format(now.address, address);
  io::format(now.server[0], server);
  std::printf("address %s, name server %s\n", address, server);
}

// guide: event
// Shows the network at the start and after each change, for `looks` looks.
void follow(int looks) {
  // Made before the watch, so that it is closed after the watch has ended.
  const std::unique_ptr<void, decltype(&::CloseHandle)> changed(
      ::CreateEventW(nullptr, FALSE, FALSE, nullptr), &::CloseHandle);
  const iphelper::change_watch watch([](void* event) noexcept { ::SetEvent(event); },
                                     changed.get());
  std::optional<network> last;
  for (int i = 0; i < looks; ++i) {
    // A new name server sets no event, so look after half a second anyway.
    ::WaitForSingleObject(changed.get(), 500);
    try {
      const network now = look();
      if (now != last)
        show(now);
      last = now;
    } catch (const std::exception& e) { // the next look is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
}
// guide: end

} // namespace

int main() {
  try {
    follow(3);
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
  }
}
