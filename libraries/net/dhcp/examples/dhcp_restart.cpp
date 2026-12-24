// Keeps the machine's address over a power cut: the client starts with the address that it had,
// if the server still agrees.
#include "address_watch.hpp"
#include "small_office.hpp"

#include <cstdio>
#include <optional>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// guide: store
// Where the address stays while the power is off. Here that is a variable; yours is a file or a
// sector of flash. The client keeps a copy of this object, so the memory itself is elsewhere.
struct notebook {
  std::optional<dhcp::stored_lease>* page;

  std::optional<dhcp::stored_lease> load() noexcept { return *page; }
  void save(const dhcp::stored_lease& lease) noexcept {
    if (*page && (*page)->address == lease.address && (*page)->server == lease.server)
      return; // each renewal saves again: spare the flash
    *page = lease;
  }
  void clear() noexcept { page->reset(); }
};
// guide: end

// Says how long the address took, and ends the client.
template <class Client>
vtr::task<void> report(const Client& client, address_watch& address, small_office& office,
                       io::cancel_source& stop) {
  const double begun = office.seconds();
  char text[16] = "none";
  if (co_await address.wait_for_address(vtr::time::seconds(300)))
    io::format(client.lease().address, text);
  std::printf("%-10s after %3.0f s\n", text, office.seconds() - begun);
  stop.request_cancel();
}

vtr::task<void> machine_life(small_office& office, notebook kept) {
  auto socket = vtr::net::legacy::udp_bind(office.machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  address_watch address(office.machine, office.loop);
  // guide: client
  // Without a release at the end: a machine whose power fails sends none.
  dhcp::client client(*socket, office.loop, address, office.machine.mac(), buffers,
                      {.seed = vtr::random::key{1, 2}, .release_on_stop = false}, kept);
  // guide: end
  vtr::net::report_address_loss(office.machine, client);

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), report(client, address, office, stop));
  office.machine.set_address_lost_hook(nullptr, nullptr);
}

vtr::task<void> mend(small_office& office, int seconds) {
  co_await office.loop.sleep_for(vtr::time::seconds(seconds));
  office.server.now = manner::honest;
}

} // namespace

int main() {
  small_office office;
  std::optional<dhcp::stored_lease> page;
  bool ran = true;
  const auto start = [&](const char* when) {
    std::printf("%-34s", when);
    ran &= office.run(machine_life(office, notebook{&page}));
  };

  start("the first start:");
  office.server.next.value += 7;
  start("again, after others came:");

  office.server.now = manner::silent;
  office.loop.spawn(mend(office, 120));
  start("the server is dead for 2 minutes:");

  office.server.next.value += 7;
  office.server.now = manner::forgetful;
  start("the server has lost its records:");
  page.reset();
  start("the same, and nothing was kept:");
  return ran ? 0 : 1;
}
