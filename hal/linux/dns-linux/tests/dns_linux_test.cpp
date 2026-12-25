// dns::system_resolver on files that the test writes and scripted servers on this machine's
// loopback, in a network namespace that the test makes for itself: no question leaves it.
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <net/if.h>
#include <optional>
#include <sched.h>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/ring.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::family;
using dns::files_error;
using dns::status;
using dns::testing::server_script;
using reply = server_script::reply;

namespace {

// The README names the size; an arm64 Linux may have another.
#if defined(__x86_64__)
static_assert(sizeof(dns::system_resolver) <= 3728);
#endif

// A network of this process alone, with its loopback up, where it may take port 53. Made
// once, before the first ring.
bool network_of_our_own() {
  static const bool made = [] {
    if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
      return false;
    const int any = ::socket(AF_INET, SOCK_DGRAM, 0);
    ::ifreq loopback{};
    std::strcpy(loopback.ifr_name, "lo");
    loopback.ifr_flags = IFF_UP | IFF_RUNNING;
    const bool up = ::ioctl(any, SIOCSIFFLAGS, &loopback) == 0;
    ::close(any);
    return up;
  }();
  return made;
}

// A folder of its own, gone with the object.
class folder {
public:
  folder() { REQUIRE(::mkdtemp(name_) != nullptr); }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() {
    for (const char* each : {"/servers", "/hosts"}) {
      ::unlink((name_ + std::string(each)).c_str());
      ::rmdir((name_ + std::string(each)).c_str());
    }
    ::rmdir(name_);
  }
  std::string servers() const { return name_ + std::string("/servers"); }
  std::string hosts() const { return name_ + std::string("/hosts"); }

private:
  char name_[32] = "/tmp/dns_linux_XXXXXX";
};

void write(const std::string& path, std::string_view text) {
  std::ofstream(path, std::ios::binary) << text;
}

// This system's time, and what the test adds to it.
struct moved_clock {
  uring::monotonic_clock real;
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

constexpr io::ipv4_address first_address{0x7f000001}, second_address{0x7f000002};

// Two servers, at 127.0.0.1 and 127.0.0.2, both named in the file. Both know www.test, each with
// an address of its own.
struct lab {
  explicit lab(std::string_view hosts = "192.0.2.77 printer.office printer\n",
               std::string_view servers = "nameserver 127.0.0.1\nnameserver 127.0.0.2\n") {
    if (!network_of_our_own())
      SKIP("this system gives no network namespace");
    REQUIRE(ring.init());
    write(files.servers(), servers);
    write(files.hosts(), hosts);
    scripts[0].hosts[0] = {"www.test", io::ipv4_address{0xc000020a}, 300};
    scripts[1].hosts[0] = {"www.test", io::ipv4_address{0xc000020b}, 300};
    loop.spawn(serve(ring, first_address, scripts[0], stop.token()));
    loop.spawn(serve(ring, second_address, scripts[1], stop.token()));
  }
  ~lab() {
    stop.request_cancel();
    exec::event_loop(loop, [&] { return loop.stats().live_tasks == 0; }, ring);
  }
  static task<void> serve(uring::ring& ring, io::ipv4_address at, server_script& script,
                          io::cancel_token stop) {
    auto socket = uring::legacy::bind(ring, io::ipv4_endpoint{at, dns::server_port});
    REQUIRE(socket);
    fixed_buffer_pool<2048, 4> buffers;
    co_await dns::testing::serve(*socket, buffers, script, stop);
  }
  dns::system_files paths() {
    servers_path = files.servers();
    hosts_path = files.hosts();
    return {.servers = servers_path, .hosts = hosts_path};
  }

  static task<void> look(dns::system_resolver& asked, std::string_view name, family kind,
                         duration limit, io::cancel_token stop, std::optional<dns::result>* out) {
    *out = co_await asked.resolve(name, kind, limit, stop);
  }
  dns::result resolve(dns::system_resolver& asked, std::string_view name,
                      family kind = family::ipv4, duration limit = seconds(20),
                      io::cancel_token canceled = {}) {
    std::optional<dns::result> out;
    const instant start = loop.now();
    exec::run(loop, look(asked, name, kind, limit, canceled, &out), ring);
    took = loop.now() - start;
    return *out;
  }
  // The first address, or the words for why there is none.
  std::string say(dns::system_resolver& asked, std::string_view name, family kind = family::ipv4) {
    const dns::result found = resolve(asked, name, kind);
    if (found.code != status::ok)
      return dns::describe(found.code);
    return kind == family::ipv4 ? io::text(found.v4(0)).c_str() : io::text(found.v6(0)).c_str();
  }

  folder files;
  std::string servers_path, hosts_path;
  uring::ring ring;
  moved_clock clock;
  exec::executor loop{clock_ref(clock)};
  chance_source chance;
  std::array<server_script, 2> scripts{};
  io::cancel_source stop;
  duration took{};
};

// What making a resolver on the lab's files throws: 's' no servers' file, 'h' no hosts' file,
// 'l' too long, 'c' no chance, '-' nothing.
char thrown(lab& t) {
  try {
    dns::system_resolver made(t.ring, t.loop, t.chance, t.paths());
  } catch (const io_failure& e) {
    return e.is(files_error::servers_unreadable) ? 's'
           : e.is(files_error::hosts_unreadable) ? 'h'
           : e.is(files_error::no_chance)        ? 'c'
                                                 : '?';
  } catch (const out_of_space& e) {
    return e.is(files_error::too_large) && e.code() == errc::no_space ? 'l' : '?';
  }
  return '-';
}

const std::string absent = dns::describe(status::no_such_name);

} // namespace

TEST_CASE("dns linux: the hosts file, localhost and an address as text need no server, and other "
          "names go to the first one") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "Printer"), "192.0.2.77");
  CHECK_EQ(t.say(asked, "localhost"), "127.0.0.1");
  CHECK_EQ(t.say(asked, "localhost", family::ipv6), "::1");
  CHECK_EQ(t.say(asked, "192.0.2.1"), "192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  CHECK_EQ(t.say(asked, "nowhere.test"), absent);
  CHECK_EQ(t.scripts[0].queries, 2u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: no server hears of a name under .local, of an empty one or of one too long") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "grinder.local").code == status::local_name);
  CHECK(t.resolve(asked, "").code == status::bad_name);
  CHECK(t.resolve(asked, std::string(300, 'a')).code == status::bad_name);
  CHECK_EQ(t.scripts[0].queries + t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: a new hosts file holds from the next lookup, a second after the last look") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  t.clock.by = t.clock.by + seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77"); // looked, and nothing was new
  CHECK_EQ(asked.files_stats().read, 2u);
  write(t.files.hosts(), "192.0.2.7 printer\n");
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77"); // not looked again yet
  t.clock.by = t.clock.by + seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().read, 3u);
}

TEST_CASE("dns linux: a hosts file of the same size and time is seen to be another") {
  lab t("192.0.2.77 printer\n");
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  struct ::stat before{};
  REQUIRE(::stat(t.files.hosts().c_str(), &before) == 0);
  write(t.files.hosts(), "192.0.2.78 printer\n");
  const ::timespec times[2] = {before.st_atim, before.st_mtim};
  REQUIRE(::utimensat(AT_FDCWD, t.files.hosts().c_str(), times, 0) == 0);
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.78");
}

TEST_CASE("dns linux: new servers are asked, and what the old ones said is forgotten; the same "
          "servers in a new file change nothing") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  write(t.files.servers(), "# as before\nnameserver 127.0.0.1\nnameserver 127.0.0.2\n");
  t.clock.by = seconds(1);
  CHECK(t.resolve(asked, "www.test").from_cache);
  write(t.files.servers(), "nameserver 127.0.0.2\n");
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  REQUIRE(asked.servers().size() == 1);
  CHECK(asked.servers()[0].address() == io::ipv6_address::mapped(second_address));
  CHECK_EQ(asked.files_stats().read, 4u);
}

TEST_CASE("dns linux: a file that is gone or cannot be read leaves the old answers, and is "
          "counted") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  ::unlink(t.files.hosts().c_str());
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77");
  CHECK_EQ(asked.files_stats().failed, 1u);
  REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0); // a folder in its place
  t.clock.by = seconds(2);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.77");
  CHECK_EQ(asked.files_stats().failed, 2u);
  ::rmdir(t.files.hosts().c_str());
  write(t.files.hosts(), "192.0.2.7 printer\n");
  t.clock.by = seconds(3);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  CHECK_EQ(asked.files_stats().failed, 2u);
}

TEST_CASE("dns linux: reload reads at once, takes a file that is gone for an empty one, and "
          "throws for one that cannot be read, with the old answers left") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  write(t.files.hosts(), "192.0.2.7 printer\n");
  asked.reload();
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  write(t.files.servers(), "nameserver 127.0.0.2\n");
  ::unlink(t.files.hosts().c_str());
  REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0);
  bool refused = false;
  try {
    asked.reload();
  } catch (const io_failure& e) {
    refused = e.is(files_error::hosts_unreadable);
  }
  CHECK(refused);
  CHECK_EQ(asked.servers().size(), 2u); // neither file is taken
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.7");
  ::rmdir(t.files.hosts().c_str());
  asked.reload();
  CHECK_EQ(asked.servers().size(), 1u);
  CHECK_EQ(t.say(asked, "printer"), absent);
}

TEST_CASE("dns linux: without a nameserver line the server is this machine, and with none that "
          "can be asked there is none") {
  for (const char* text : {"", "search office\n# nameserver 127.0.0.2\n"}) {
    lab t("", text);
    dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
    CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
  }
  lab t("", "nameserver fe80::1%eth0\n");
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "www.test").code == status::no_servers);
}

TEST_CASE("dns linux: files that do not exist are empty ones, and one that is there and cannot be "
          "read is an exception") {
  {
    lab t;
    ::unlink(t.files.servers().c_str());
    ::unlink(t.files.hosts().c_str());
    CHECK_EQ(thrown(t), '-');
    REQUIRE(::mkdir(t.files.hosts().c_str(), 0700) == 0);
    CHECK_EQ(thrown(t), 'h');
    REQUIRE(::mkdir(t.files.servers().c_str(), 0700) == 0);
    CHECK_EQ(thrown(t), 's');
  }
  lab t;
  t.chance.works = false;
  CHECK_EQ(thrown(t), 'c');
}

TEST_CASE("dns linux: a hosts file of 8 MiB is read, and one of a byte more is refused") {
  const std::string last = "\n192.0.2.9 last\n";
  std::string text(dns::system_resolver::max_file - last.size(), '#');
  lab t(text + last);
  {
    dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
    CHECK_EQ(t.say(asked, "last"), "192.0.2.9");
  }
  write(t.files.hosts(), text + "#" + last);
  CHECK_EQ(thrown(t), 'l');
}

TEST_CASE("dns linux: a dead first server costs two lookups its two seconds, and the next none") {
  lab t;
  t.scripts[0].mode = reply::silent;
  t.scripts[1].hosts[1] = {"a.test", io::ipv4_address{0xc000020b}, 300};
  t.scripts[1].hosts[2] = {"b.test", io::ipv4_address{0xc000020b}, 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  CHECK(t.took >= seconds(2));
  CHECK_EQ(t.say(asked, "a.test"), "192.0.2.11");
  CHECK(t.took >= seconds(2));
  CHECK_EQ(t.say(asked, "b.test"), "192.0.2.11");
  CHECK(t.took < seconds(2));
  CHECK_EQ(t.scripts[0].queries, 2u);
}

TEST_CASE("dns linux: a limit ends a lookup as timed_out, and the program's token as canceled") {
  lab t;
  t.scripts[0].mode = reply::silent;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK(t.resolve(asked, "www.test", family::ipv4, milliseconds(50)).code == status::timed_out);
  CHECK(t.took >= milliseconds(50));
  CHECK(t.took < seconds(2));
  io::cancel_source given_up;
  given_up.request_cancel();
  CHECK(t.resolve(asked, "www.test", family::ipv4, seconds(9), given_up.token()).code ==
        status::canceled);
}

namespace {

// Answers one question over TCP, as `script` says, and closes.
task<void> answer_over_tcp(uring::ring& ring, const server_script& script, unsigned* answered,
                           io::cancel_token stop) {
  auto listener = uring::legacy::listen(ring, io::ipv4_endpoint{first_address, dns::server_port});
  REQUIRE(listener);
  auto stream = co_await listener->accept(stop);
  REQUIRE(stream);
  fixed_buffer_pool<2048, 2> buffers;
  lease question = buffers.try_acquire();
  while (question.bytes().size() < 2 ||
         question.bytes().size() < 2u + load_be16(question.bytes().data())) {
    auto got = co_await stream->read(std::move(question), stop);
    REQUIRE(got.status && *got.status != 0);
    question = std::move(got.buffer);
  }
  dns::reader from(question.bytes().subspan(2));
  const auto head = from.read_header();
  dns::reader::question asked;
  REQUIRE(head && from.read_question(asked));
  fixed_buffer_pool<4096, 1> large;
  lease out = large.try_acquire();
  // With 3,000 bytes behind the answer: over TCP a message is as long as the server likes.
  const std::size_t size =
      dns::testing::build_reply(script, head->id, asked, out.spare().subspan(2)) + 3000;
  std::ranges::fill(out.spare().subspan(size + 2 - 3000, 3000), std::byte{0});
  store_be16(out.spare().data(), static_cast<std::uint16_t>(size));
  out.commit(static_cast<std::uint32_t>(size + 2));
  (void)co_await stream->write(std::move(out), stop);
  ++*answered;
}

task<void> connect_to(auto& connector, const char* name, std::uint16_t port,
                      std::optional<dns::connect_status>* out) {
  const auto made = co_await connector.connect(name, port, {});
  *out = made.status;
}

} // namespace

TEST_CASE("dns linux: an answer that is cut short over UDP is asked for again over TCP, where one "
          "of three kilobytes has room") {
  lab t;
  t.scripts[0].mode = reply::truncated;
  server_script whole = t.scripts[1];
  unsigned answered = 0;
  t.loop.spawn(answer_over_tcp(t.ring, whole, &answered, t.stop.token()));
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.11");
  CHECK_EQ(answered, 1u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns linux: dns::connector connects to a name of the hosts file") {
  lab t("127.0.0.1 door\n");
  auto listener = uring::legacy::listen(t.ring, io::ipv4_endpoint{first_address, 0});
  REQUIRE(listener);
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  uring::legacy::tcp6_stream_source streams{uring::tcp6_stream_source{&t.ring}};
  dns::connector connector(asked, streams, t.loop);
  std::optional<dns::connect_status> ended;
  const std::uint16_t port = listener->local_endpoint().port();
  exec::run(t.loop, connect_to(connector, "door", port, &ended), t.ring);
  CHECK(ended == dns::connect_status::connected);
  exec::run(t.loop, connect_to(connector, "grinder.local", 80, &ended), t.ring);
  CHECK(ended == dns::connect_status::name_not_found);
  CHECK_EQ(t.scripts[0].queries, 0u);
}

TEST_CASE("dns linux: a record type that is no address is bad_name") {
  lab t;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  std::optional<dns::result> found;
  exec::run(
      t.loop,
      [](dns::system_resolver& asking, std::optional<dns::result>* out) -> task<void> {
        *out = co_await asking.resolve("printer", dns::type_ptr, {});
      }(asked, &found),
      t.ring);
  CHECK(found->code == status::bad_name);
}

TEST_CASE("dns linux: a resolver that goes before its lookup panics") {
  lab t;
  t.scripts[0].mode = reply::silent;
  const auto too_soon = [](void* context) {
    lab& here = *static_cast<lab*>(context);
    std::optional<dns::system_resolver> asked;
    asked.emplace(here.ring, here.loop, here.chance, here.paths());
    std::optional<dns::result> found;
    here.loop.spawn(lab::look(*asked, "www.test", family::ipv4, seconds(9), {}, &found));
    (void)here.loop.run_ready(8);
    asked.reset();
  };
  const auto end = testing::run_in_child(too_soon, &t, true);
  CHECK(end.how == testing::child_end::kind::aborted);
  CHECK(end.text.contains("lookups_ == 0"));
}
