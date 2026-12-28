// dns::system_resolver on settings and a hosts file that the test makes, and scripted servers on
// this machine's loopback; and once on the system's own settings, of which no value is printed
// and which are asked nothing that a server would hear of.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/dns/testing/dropped_readers.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iphelper/testing/made_up_registry.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using namespace vtr;
using namespace vtr::time;
using dns::family;
using dns::files_error;
using dns::status;
using dns::testing::server_script;
using iphelper::testing::made_up_registry;
using reply = server_script::reply;

namespace {

static_assert(sizeof(dns::system_resolver) <= 5512); // the README names the size

// The smallest operator new of this program that there is no memory for (0: none).
std::size_t refused_from = 0;

} // namespace

void* operator new(std::size_t size) {
  if (refused_from == 0 || size < refused_from)
    if (void* const made = std::malloc(size))
      return made;
  throw std::bad_alloc();
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }

namespace {

// Two addresses of the loopback network that are this process's alone, where port 53 is free
// also when another program has it at 127.0.0.1.
io::ipv4_address server_address(std::uint8_t which) {
  const ::DWORD process = ::GetCurrentProcessId() / 4;
  return io::ipv4_address::from_octets(127, static_cast<std::uint8_t>(100 + (process >> 8) % 100),
                                       static_cast<std::uint8_t>(process), which);
}
constexpr io::ipv4_address found_at(std::uint8_t last) {
  return io::ipv4_address::from_octets(192, 0, 2, last);
}

// What Windows is made to say.
struct {
  iphelper::name_settings names;
  bool refuses = false;
  int asked = 0;
} system_now;
iphelper::name_settings names_now() {
  ++system_now.asked;
  if (system_now.refuses)
    raise<io_failure>(errc::io_failure);
  return system_now.names;
}

// A hosts file of its own, gone with the object.
class hosts_file {
public:
  hosts_file() {
    char folder[MAX_PATH + 1] = {};
    REQUIRE(::GetTempPathA(sizeof folder, folder) != 0);
    REQUIRE(::GetTempFileNameA(folder, "dns", 0, path_) != 0);
  }
  hosts_file(const hosts_file&) = delete;
  hosts_file& operator=(const hosts_file&) = delete;
  ~hosts_file() { remove(); }
  void remove() const { ::DeleteFileA(path_); }
  void write(std::string_view text) const {
    std::FILE* const to = std::fopen(path_, "wb");
    REQUIRE(to != nullptr);
    std::fwrite(text.data(), 1, text.size(), to);
    std::fclose(to);
  }
  const char* path() const { return path_; }

private:
  char path_[MAX_PATH + 1] = {};
};

// The PC's time, and what the test adds to it.
struct moved_clock {
  iocp::monotonic_clock real;
  duration by{};
  instant now() const noexcept { return real.now() + by; }
};

struct chance_source {
  bool works = true;
  bool fill(std::span<std::byte> out) noexcept {
    std::ranges::fill(out, std::byte{7});
    return works;
  }
};

// Two servers that both know www.test, each with an address of its own.
struct lab {
  explicit lab(std::vector<std::string> suffixes = {},
               std::string_view hosts = "192.0.2.77 printer.office printer\r\n") {
    system_now = {};
    system_now.names = {
        .servers = {io::ipv6_address::mapped(address(0)), io::ipv6_address::mapped(address(1))},
        .suffixes = std::move(suffixes)};
    file.write(hosts);
    for (std::size_t i = 0; i < 2; ++i) {
      scripts[i].hosts[0] = {"www.test", found_at(static_cast<std::uint8_t>(10 + i)), 300};
      loop.spawn(serve(port, address(i), scripts[i], stop.token()));
    }
  }
  ~lab() {
    stop.request_cancel();
    exec::event_loop(loop, [&] { return loop.stats().live_tasks == 0; }, port);
  }
  static io::ipv4_address address(std::size_t which) {
    return server_address(static_cast<std::uint8_t>(which + 1));
  }
  static task<void> serve(iocp::port& port, io::ipv4_address at, server_script& script,
                          io::cancel_token stop) {
    auto socket = iocp::udp_socket::bind(port, {at, dns::server_port});
    fixed_buffer_pool<2048, 4> buffers;
    co_await dns::testing::serve(socket, buffers, script, stop);
  }
  dns::system_files files() const { return {.hosts = file.path(), .names = &names_now}; }

  static task<void> look(dns::system_resolver& asked, std::string_view name, family kind,
                         std::optional<dns::system_result>* out) {
    *out = co_await asked.resolve(name, kind, seconds(20));
  }
  dns::system_result resolve(dns::system_resolver& asked, std::string_view name,
                             family kind = family::ipv4) {
    std::optional<dns::system_result> out;
    exec::run(loop, look(asked, name, kind, &out), port);
    return *out;
  }
  // The whole name and its first address, or the words for why there is none.
  std::string say(dns::system_resolver& asked, std::string_view name, family kind = family::ipv4) {
    const dns::system_result found = resolve(asked, name, kind);
    const std::string whole = std::string(found.full_name()) + ": ";
    if (found.code != status::ok)
      return whole + dns::describe(found.code);
    return whole +
           (kind == family::ipv4 ? io::text(found.v4(0)).c_str() : io::text(found.v6(0)).c_str());
  }
  // What making a resolver throws: 'h' no hosts file, 'l' too long, 'c' no chance, 'n' Windows'
  // own refusal, '-' nothing.
  char thrown() {
    try {
      dns::system_resolver made(port, loop, chance, files());
    } catch (const io_failure& e) {
      return e.is(files_error::hosts_unreadable) ? 'h' : e.is(files_error::no_chance) ? 'c' : 'n';
    } catch (const out_of_space& e) {
      return e.is(files_error::too_large) ? 'l' : '?';
    }
    return '-';
  }

  hosts_file file;
  iocp::port port;
  moved_clock clock;
  exec::executor loop{clock_ref(clock)};
  chance_source chance;
  std::array<server_script, 2> scripts{};
  io::cancel_source stop;
};

task<void> look_with(auto& asked, std::optional<dns::result>* out) {
  *out = co_await asked.resolve("www.test", dns::type_a, {});
}

} // namespace

TEST_CASE("dns windows: the hosts file, localhost and an address as text need no server, and other "
          "names are asked of the first one") {
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.77");
  CHECK_EQ(t.say(asked, "localhost"), "localhost: 127.0.0.1");
  CHECK_EQ(t.say(asked, "localhost", family::ipv6), "localhost: ::1");
  CHECK_EQ(t.say(asked, "192.0.2.5"), "192.0.2.5: 192.0.2.5");
  CHECK_EQ(t.resolve(asked, "grinder.local").code, status::local_name);
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  CHECK_EQ(t.scripts[0].queries, 1u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns windows: a name without a dot is found under the system's suffixes, in their order, "
          "and one with a dot is not completed") {
  lab t({"office.example", "lab.example", "third.example", "fourth.example", "fifth.example",
         "sixth.example", "seventh.example"});
  t.scripts[0].hosts[1] = {"grinder.lab.example", found_at(2), 300};
  t.scripts[0].hosts[2] = {"www.lab.office.example", found_at(3), 300};
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.say(asked, "grinder"), "grinder.lab.example: 192.0.2.2");
  CHECK_EQ(t.resolve(asked, "www.lab").code, status::no_such_name);
  REQUIRE(asked.search().size() == dns::search_list::most);
  CHECK_EQ(asked.search()[0], "office.example");
}

TEST_CASE("dns windows: a name under a system's suffix that ends in .local is asked of the "
          "servers, short or whole, and the hosts file comes first") {
  lab t({"corp.local", "lab.example"}, "192.0.2.78 scanner.corp.local\r\n");
  t.scripts[0].hosts[1] = {"printer.corp.local", found_at(1), 300};
  t.scripts[0].hosts[2] = {"scanner.corp.local", found_at(3), 300};
  t.scripts[0].hosts[3] = {"cutter.lab.example", found_at(2), 300};
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.say(asked, "scanner"), "scanner.corp.local: 192.0.2.78");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say(asked, "printer"), "printer.corp.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  asked.flush();
  CHECK_EQ(t.say(asked, "Printer.CORP.local."), "Printer.CORP.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 2u);
  CHECK_EQ(t.resolve(asked, "cutter.corp.local").code, status::no_such_name);
  CHECK_EQ(t.say(asked, "cutter"), "cutter.lab.example: 192.0.2.2");
}

TEST_CASE("dns windows: no server hears of a name under .local that is under none of the system's "
          "suffixes, nor of any for the suffix `local`, and of its neighbor under one it does") {
  lab t({"local", "cluster.local"});
  t.scripts[0].hosts[1] = {"db.cluster.local", found_at(1), 300};
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  for (const char* name : {"grinder.local", "db.evilcluster.local", "evilcluster.local",
                           "cluster.local", "db.cluster.local.grinder.local"}) {
    CHECK_EQ(t.resolve(asked, name).code, status::local_name);
    CHECK_EQ(t.scripts[0].queries, 0u);
  }
  CHECK_EQ(t.say(asked, "db.cluster.local"), "db.cluster.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE("dns windows: whether a name under .local is asked for goes by the suffixes as they are "
          "now, as after a change of the network") {
  lab t({"cluster.local"});
  t.scripts[0].hosts[1] = {"db.cluster.local", found_at(1), 300};
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.say(asked, "db.cluster.local"), "db.cluster.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  system_now.names.suffixes = {"office.example"};
  asked.reload();
  CHECK_EQ(t.resolve(asked, "db.cluster.local").code, status::local_name);
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE("dns windows: Windows is asked for other servers and suffixes after ten seconds, and not "
          "before") {
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(system_now.asked, 1);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  system_now.names = {.servers = {io::ipv6_address::mapped(t.address(1))},
                      .suffixes = {"office.example"}};
  t.scripts[1].hosts[1] = {"grinder.office.example", found_at(4), 300};
  t.clock.by = seconds(9);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  t.clock.by = seconds(11);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.11");
  CHECK_EQ(t.say(asked, "grinder"), "grinder.office.example: 192.0.2.4");
  CHECK(system_now.asked <= 3); // a change of this PC's own network may have come between
}

TEST_CASE("dns windows: a server that somebody sets is asked before the ten seconds are over") {
  const made_up_registry windows;
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK(asked.watching());
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  system_now.names.servers = {io::ipv6_address::mapped(t.address(1))};
  REQUIRE(made_up_registry::change(0));
  // The word of it comes on another thread, so look some times, each a second later.
  std::string said;
  for (int second = 2; second <= 9 && said != "www.test: 192.0.2.11"; ++second) {
    ::Sleep(20);
    t.clock.by = seconds(second);
    said = t.say(asked, "www.test");
  }
  CHECK_EQ(said, "www.test: 192.0.2.11");
}

TEST_CASE("dns windows: when Windows refuses to tell of new servers, names are found all the same, "
          "and a new server is asked after ten seconds") {
  const made_up_registry windows;
  made_up_registry::refused = 1;
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK(!asked.watching());
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  system_now.names.servers = {io::ipv6_address::mapped(t.address(1))};
  t.clock.by = seconds(9);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  t.clock.by = seconds(11);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.11");
}

TEST_CASE("dns windows: when Windows stops telling of new servers, a new one is asked after ten "
          "seconds") {
  const made_up_registry windows;
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  made_up_registry::fail_asking_from = 3; // those of the start
  REQUIRE(made_up_registry::change(2));
  for (int i = 0; i < 400 && asked.watching(); ++i)
    ::Sleep(5);
  CHECK(!asked.watching());
  ::Sleep(20); // the last word of it comes right after
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10"); // and has been heard
  system_now.names.servers = {io::ipv6_address::mapped(t.address(1))};
  t.clock.by = seconds(11);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  t.clock.by = seconds(13);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.11");
}

TEST_CASE("dns windows: when Windows refuses the question again, the old servers are asked, and it "
          "is counted") {
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  const auto before = asked.files_stats();
  system_now.refuses = true;
  t.clock.by = seconds(11);
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  CHECK_EQ(asked.files_stats().failed, before.failed + 1);
  CHECK_EQ(asked.files_stats().read, before.read);
}

TEST_CASE("dns windows: without any server a name that needs one ends with no_servers") {
  lab t;
  system_now.names = {};
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.resolve(asked, "www.test").code, status::no_servers);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.77");
}

TEST_CASE(
    "dns windows: a new hosts file holds from the next lookup a second later, and one that is "
    "gone or locked leaves the old answers") {
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  t.file.write("192.0.2.78 printer grinder\r\n");
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.77");
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.78");
  t.file.write("192.0.2.79 printer\r\n");
  const ::HANDLE lock = ::CreateFileA(t.file.path(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                                      nullptr); // nobody else may open it
  REQUIRE(lock != INVALID_HANDLE_VALUE);
  t.clock.by = seconds(4);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.78");
  CHECK_EQ(asked.files_stats().failed, 1u);
  ::CloseHandle(lock);
  t.clock.by = seconds(6);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.79");
  t.file.remove();
  t.clock.by = seconds(8);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.79");
  CHECK_EQ(asked.files_stats().failed, 2u);
}

TEST_CASE("dns windows: a long hosts file is gone through in steps with other work between them, "
          "from the start as after a change, and one that is too long leaves the old answers") {
  std::string text;
  for (int i = 0; i < 20'000; ++i)
    text += "0.0.0.0 tracker" + std::to_string(i) + ".example\r\n";
  lab t({}, text + "192.0.2.77 printer\r\n");
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  struct beside {
    static task<void> look(dns::system_resolver& asked, std::optional<dns::system_result>* out) {
      *out = co_await asked.resolve("printer", family::ipv4, seconds(20));
    }
    static task<void> run(exec::executor& loop, dns::system_resolver& asked,
                          std::optional<dns::system_result>* out, int* turns) {
      loop.spawn(look(asked, out));
      while (!*out) {
        ++*turns;
        co_await loop.yield();
      }
    }
  };
  // The address that is found, once at least 78 steps have taken the 20,000 names.
  const auto found = [&] {
    std::optional<dns::system_result> out;
    int turns = 0;
    exec::run(t.loop, beside::run(t.loop, asked, &out, &turns), t.port);
    CHECK(turns > 78);
    return out->code == status::ok ? out->v4(0).value : 0;
  };
  CHECK_EQ(found(), 0xc000024du);
  t.file.write(text + "192.0.2.78 printer\r\n");
  t.clock.by = seconds(2);
  CHECK_EQ(found(), 0xc000024eu);
  t.file.write(std::string(dns::system_resolver::max_file + 1, '#'));
  t.clock.by = seconds(4);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.78");
  CHECK_EQ(asked.files_stats().failed, 1u);
}

TEST_CASE("dns windows: a long hosts file without memory for its table is searched whole, and one "
          "without memory for its text leaves the old answers, and is counted") {
  std::string text;
  for (int i = 0; i < 20'000; ++i)
    text += "0.0.0.0 tracker" + std::to_string(i) + ".example\r\n";
  lab t({}, text + "192.0.2.77 printer\r\n");
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  // The last number of the address that is found while no memory of `from` bytes is there.
  const auto found_without = [&](std::size_t from) {
    refused_from = from;
    const dns::system_result found = t.resolve(asked, "printer");
    refused_from = 0;
    return found.code == status::ok ? found.v4(0).value & 0xff : 0;
  };
  const std::size_t piece = 4096; // of the table
  CHECK_EQ(found_without(piece), 77u);
  CHECK_EQ(found_without(piece), 77u);
  CHECK_EQ(asked.files_stats().failed, 0u);

  // A newer file is seen also while the table waits for memory.
  t.file.write(text + "192.0.2.78 printer\r\n");
  t.clock.by = seconds(2);
  CHECK_EQ(found_without(piece), 77u);
  CHECK_EQ(asked.files_stats().failed, 1u);
  t.clock.by = seconds(4);
  CHECK_EQ(found_without(0), 78u);

  t.file.write("192.0.2.79 printer\r\n");
  t.clock.by = seconds(6);
  CHECK_EQ(found_without(1), 78u); // not even for a short text
  CHECK_EQ(asked.files_stats().failed, 2u);
  t.clock.by = seconds(8);
  CHECK_EQ(found_without(0), 79u);
  // Now that a short file is in use, there is none for what a file is read with.
  t.file.write("192.0.2.80 printer\r\n");
  t.clock.by = seconds(9);
  CHECK_EQ(found_without(1), 79u);
  CHECK_EQ(asked.files_stats().failed, 3u);
}

TEST_CASE(
    "dns windows: reload takes everything anew at once, and one that throws changes nothing") {
  lab t;
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  t.file.write("192.0.2.78 printer\r\n");
  system_now.names.servers = {io::ipv6_address::mapped(t.address(1))};
  const ::HANDLE lock =
      ::CreateFileA(t.file.path(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  REQUIRE(lock != INVALID_HANDLE_VALUE);
  bool threw = false;
  try {
    asked.reload();
  } catch (const io_failure& e) {
    threw = e.is(files_error::hosts_unreadable);
  }
  CHECK(threw);
  ::CloseHandle(lock);
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.77");
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.10");
  asked.reload();
  CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.78");
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.11");
  t.file.remove();
  asked.reload(); // a file that is gone is an empty one
  CHECK_EQ(t.resolve(asked, "printer.office").code, status::no_such_name);
}

TEST_CASE("dns windows: what keeps a resolver from being made is thrown") {
  lab t;
  CHECK_EQ(t.thrown(), '-');
  t.chance.works = false;
  CHECK_EQ(t.thrown(), 'c');
  t.chance.works = true;
  system_now.refuses = true;
  CHECK_EQ(t.thrown(), 'n');
  system_now.refuses = false;
  // A last line that is found only when all of it was read.
  std::string text(dns::system_resolver::max_file, '#');
  constexpr std::string_view last = "\n192.0.2.80 printer\n";
  std::ranges::copy(last, text.end() - last.size());
  t.file.write(text);
  {
    dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
    CHECK_EQ(t.say(asked, "printer"), "printer: 192.0.2.80");
  }
  t.file.write(text + '#');
  CHECK_EQ(t.thrown(), 'l');
  t.file.write("");
  const ::HANDLE lock =
      ::CreateFileA(t.file.path(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  CHECK_EQ(t.thrown(), 'h');
  ::CloseHandle(lock);
}

TEST_CASE("dns windows: an answer that is cut short over UDP is asked for again over TCP") {
  lab t;
  t.scripts[0].mode = reply::truncated;
  bool accepted = false;
  struct tcp_server {
    static task<void> run(iocp::tcp_listener& at, bool* accepted) {
      auto peer = co_await at.accept();
      *accepted = peer.has_value(); // and closes it: the next server is asked
    }
  };
  auto listener = iocp::tcp_listener::listen(t.port, {t.address(0), dns::server_port});
  t.loop.spawn(tcp_server::run(listener, &accepted));
  dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
  CHECK_EQ(t.say(asked, "www.test"), "www.test: 192.0.2.11");
  CHECK(accepted);
}

TEST_CASE("dns windows: dns::connector connects to a name of the hosts file") {
  lab t({}, "127.0.0.1 home\r\n");
  auto listener = iocp::tcp_listener::listen(t.port, {io::ipv4_address{0x7f000001}, 0});
  dns::system_resolver names(t.port, t.loop, t.chance, t.files());
  struct caller {
    static task<void> call(lab& on, dns::system_resolver& names, std::uint16_t to,
                           std::optional<dns::connect_status>* out) {
      io::legacy_stream_source<iocp::tcp6_stream_source> streams{
          iocp::tcp6_stream_source{&on.port}};
      dns::connector connector(names, streams, on.loop);
      const auto made = co_await connector.connect("home", to, {});
      *out = made.status;
    }
  };
  std::optional<dns::connect_status> ended;
  exec::run(t.loop, caller::call(t, names, listener.local_endpoint().port(), &ended), t.port);
  CHECK(ended == dns::connect_status::connected);
}

TEST_CASE("dns windows: IPv4 sockets ask the servers where no IPv6 one can be opened") {
  lab t;
  // A PC without IPv6, which this one cannot be made to be.
  struct no_ipv6 {
    using socket_type = io::legacy_datagram_socket<iocp::udp6_socket>;
    io::result<socket_type> open() { return std::unexpected(io::error::unsupported); }
  };
  dns::either_family_sockets sockets(no_ipv6{},
                                     io::legacy_socket_source(iocp::udp_socket_source{&t.port}));
  REQUIRE(!sockets.failure() && !sockets.has_ipv6());
  paged_buffer_pool<> buffers(4096);
  dns::resolver asked(sockets, t.loop, buffers, {.seed = {1, 2}});
  const std::array servers{io::ipv6_endpoint{io::ipv6_address::mapped(t.address(0)), 53}};
  asked.set_servers(servers);
  std::optional<dns::result> found;
  exec::run(t.loop, look_with(asked, &found), t.port);
  CHECK_EQ(found->code, status::ok);
  CHECK(found->v4(0) == found_at(10));
}

TEST_CASE(
    "dns windows: when the task of a lookup that reads for others is destroyed as their answers "
    "come, all are found, and one of each port asks again at most") {
  lab t;
  system_now.names.servers = {io::ipv6_address::mapped(t.address(2))};
  auto server = iocp::udp_socket::bind(t.port, {t.address(2), dns::server_port});
  for (int turns = 0; turns < 8; ++turns) {
    dns::system_resolver asked(t.port, t.loop, t.chance, t.files());
    dns::testing::dropped_readers seen;
    exec::run(t.loop, dns::testing::drop_the_readers(t.loop, asked, server, turns, seen), t.port);
    std::printf("after %d turns: %zu found at once, %zu asked again\n", turns, seen.at_once,
                seen.asked_again);
    CHECK_EQ(seen.found, 12u);
    CHECK_EQ(seen.asked_again, 12 - seen.at_once);
    CHECK(seen.asked_again <= 6u);
  }
}

TEST_CASE("dns windows: on this system's own settings it has its servers and suffixes, and knows "
          "what no server needs to be asked for") {
  lab t; // for its loop: its settings are not used
  dns::system_resolver asked(t.port, t.loop, t.chance);
  const auto system = iphelper::read_name_settings();
  // Without the values: they are this machine's.
  CHECK(system.servers.empty() == asked.servers().empty());
  CHECK(system.suffixes.empty() == (asked.search().size() == 0));
  CHECK_EQ(asked.files_stats().read, 2u);
  CHECK_EQ(t.resolve(asked, "localhost").code, status::ok);
  CHECK_EQ(t.resolve(asked, "nowhere.invalid").code, status::no_such_name);
  CHECK_EQ(asked.stats().queries, 0u);
}
