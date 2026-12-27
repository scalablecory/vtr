// Follows the address and the name server with plain Windows calls: no coroutine, no port.
#include <windows.h>

#include <array>
#include <cstdio>
#include <exception>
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
  std::printf("address %s, name server %s\n", io::text(now.address).c_str(),
              io::text(now.server[0]).c_str());
}

// guide: event
// An event of Windows', which the watches ring.
struct event {
  HANDLE handle = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  event() = default;
  event(const event&) = delete;
  event& operator=(const event&) = delete;
  ~event() { ::CloseHandle(handle); }
  void ring() noexcept { ::SetEvent(handle); }
};

// Shows the network at the start and after each change, until none came for `patience`
// milliseconds. With INFINITE it goes on for good.
void follow(DWORD patience) {
  event changed; // before the watches, so that it lives longer
  const iphelper::change_watch connections(changed);
  const iphelper::name_settings_watch names(changed);
  std::optional<network> last;
  while (::WaitForSingleObject(changed.handle, patience) == WAIT_OBJECT_0) {
    try {
      const network now = look();
      if (now != last)
        show(now);
      last = now;
    } catch (const std::exception& e) { // the next change is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
}
// guide: end

} // namespace

int main() {
  try {
    follow(500);
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
  }
}
