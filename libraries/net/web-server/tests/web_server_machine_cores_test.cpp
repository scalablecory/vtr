// web::serve on every core of a machine without an operating system: net::run_on_every_core on the
// office's cable. To its clients and to the person at the console it is one server.
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/web/cores_error.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/routes.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

struct ferry {
  int sold = 0;
};
using shared_ferry = sync::guarded<ferry>;
struct desk {
  explicit desk(auto& net) : number(static_cast<char>('0' + net.core().index())) {}
  char number;
};
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
web::result<std::string, web::conflict_t> sell(shared_ferry& boat) {
  const int seat = boat.with([](ferry& it) { return it.sold < 20 ? ++it.sold : 0; });
  if (seat == 0)
    return web::conflict();
  return std::to_string(seat);
}
struct ferry_api : web::routes<web::get<"/which", which>, web::post<"/seats", sell>> {};

// Four cores, with a guest on another machine who comes ten seconds after the start.
struct house {
  net::testing::office office{1};
  net::testing::office_cores board{office, 4};
  net::stack& guest = office.add_machine(20);
  shared_ferry boat;
  std::vector<std::string> got; // bodies, or the status line of a refusal

  template <class Visit, class Program>
  void open(Visit visit, Program program) {
    guest.configure({addr(20), 24, {}});
    office.loop.spawn([](house& at, Visit does) -> task<void> {
      (void)co_await at.office.loop.sleep_for(10_s);
      co_await does(at);
      at.board.switch_off();
    }(*this, visit));
    net::run_on_every_core(board, {.hostname = "ferry"}, program, boat, net::one_each<desk>());
  }
  [[nodiscard]] std::vector<std::string> told(std::string_view with) const {
    std::vector<std::string> found;
    std::ranges::copy_if(board.told(), std::back_inserter(found),
                         [&](const std::string& line) { return line.contains(with); });
    return found;
  }
};

task<std::string> ask(net::stack& from, std::string_view request) {
  auto line = co_await from.tcp6_connect(io::ipv6_endpoint(io::ipv4_endpoint(addr(50), 80)));
  if (!line)
    co_return "no connection";
  std::string out(request);
  auto bytes = lease::borrow(std::as_writable_bytes(std::span(out)));
  bytes.set_region(0, static_cast<std::uint32_t>(out.size()));
  (void)co_await line->write(std::move(bytes), {}, io::write_option::flush);
  std::string all;
  while (true) {
    std::array<std::byte, 500> room;
    const auto got = co_await line->read(lease::borrow(room));
    if (!got.status || *got.status == 0)
      break;
    all.append(reinterpret_cast<const char*>(room.data()), *got.status);
  }
  const std::size_t body = all.find("\r\n\r\n");
  if (!all.starts_with("HTTP/1.1 200") || body == std::string::npos)
    co_return all.substr(0, all.find("\r\n"));
  co_return all.substr(body + 4);
}
constexpr std::string_view get_which =
    "GET /which HTTP/1.1\r\nHost: 10.0.0.50\r\nConnection: close\r\n\r\n";
constexpr std::string_view post_seat = "POST /seats HTTP/1.1\r\nHost: 10.0.0.50\r\n"
                                       "Content-Length: 0\r\nConnection: close\r\n\r\n";

constexpr auto serves = [](auto& net, auto& boat, auto& mine) {
  return web::serve<ferry_api>(net, boat, mine, web::port{80}, web::found_as{"ferry"});
};

} // namespace

TEST_CASE("web server machine cores: every core answers, and what one sells no other one does") {
  house at;
  at.open(
      [](house& on) -> task<void> {
        std::set<std::string> cores;
        for (int i = 0; i < 40; ++i)
          cores.insert(co_await ask(on.guest, get_which));
        CHECK(cores == std::set<std::string>{"0", "1", "2", "3"});
        for (int i = 0; i < 24; ++i)
          on.got.push_back(co_await ask(on.guest, post_seat));
      },
      serves);
  REQUIRE(at.got.size() == 24);
  for (std::size_t i = 0; i < 24; ++i)
    CHECK_EQ(at.got[i], i < 20 ? std::to_string(i + 1) : "HTTP/1.1 409 Conflict");
}

TEST_CASE("web server machine cores: its address and its name are told once, for all cores") {
  house at;
  at.open([](house& on) -> task<void> { (void)co_await on.office.loop.sleep_for(20_s); }, serves);
  CHECK(at.told("serving on") ==
        std::vector<std::string>{"serving on http://10.0.0.50:80/which, on 4 cores",
                                 "serving on http://ferry.local/which"});
  CHECK_EQ(at.told(", on 4 cores").size(), 1u); // and no line without a place
}

TEST_CASE("web server machine cores: web::h3 at a port whose clients would all come to one core is "
          "refused at the start, with one line") {
  house at;
  const auto refused = [&] {
    try {
      at.open([](house&) -> task<void> { co_return; },
              [](auto& net, auto& boat, auto& mine) {
                return web::serve<ferry_api>(net, boat, mine, web::port{49152}, web::https{},
                                             web::h3{});
              });
    } catch (const vtr::invalid_argument& e) {
      return e.is(web::cores_error::h3_port_too_high);
    }
    return false;
  };
  CHECK(refused());
  CHECK_EQ(at.told("HTTP/3 at port 49152 would have all its clients on one core").size(), 1u);
}

TEST_CASE("web server machine cores: over https they have one certificate, told once") {
  house at;
  at.open([](house&) -> task<void> { co_return; },
          [](auto& net, auto& boat, auto& mine) {
            return web::serve<ferry_api>(net, boat, mine, web::port{443}, web::https{});
          });
  CHECK_EQ(at.told("SHA-256").size(), 1u);
  CHECK(at.told("serving on") ==
        std::vector<std::string>{"serving on https://10.0.0.50:443/which, on 4 cores"});
}
