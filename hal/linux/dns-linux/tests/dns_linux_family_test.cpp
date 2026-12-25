// A machine without IPv6: one whose kernel opens no IPv6 socket, which a filter of system calls
// stands for in a child process, and one where it is switched off for a network. And
// dns::either_family_*, of which a system_resolver has its sockets, over io_uring.
#include "lab.hpp"

#include <cerrno>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <vtr/dns/either_family.hpp>
#include <vtr/io/testing/socket_source_contract.hpp>
#include <vtr/io/testing/stream_source_contract.hpp>
#include <vtr/testing/panics.hpp>

using namespace dns_linux_testing;

namespace {

// From here on this process gets the error `why` for a socket of `kind`: EAFNOSUPPORT for an IPv6
// one, as from a kernel that was started with ipv6.disable=1. It cannot be taken back.
bool refuse_sockets(int kind, int why) {
  ::sock_filter steps[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(::seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_socket, 0, 3),
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(::seccomp_data, args[0])),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<unsigned>(kind), 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | static_cast<unsigned>(why)),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  const ::sock_fprog program{.len = std::size(steps), .filter = steps};
  if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
      ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0)
    return false;
  return ::socket(kind, SOCK_DGRAM, 0) < 0 && errno == why;
}

using streams_type =
    dns::either_family_streams<uring::legacy::tcp6_stream_source, uring::legacy::tcp_stream_source>;
streams_type streams_on(uring::ring& ring) {
  return {uring::legacy::tcp6_stream_source(uring::tcp6_stream_source{&ring}),
          uring::legacy::tcp_stream_source(uring::tcp_stream_source{&ring})};
}

// What a lookup and a connection of dns::connector give in a lab whose servers' file names an
// IPv6 server before four IPv4 ones: the answer, the servers asked, how the connection ended.
std::string seen_in_a_lab() {
  lab t("127.0.0.1 door\n::1 door\n", "nameserver 2001:db8::1\nnameserver 127.0.0.1\n"
                                      "nameserver 127.0.0.2\nnameserver 127.0.0.3\n");
  auto listener = uring::legacy::listen(t.ring, io::ipv4_endpoint{first_address, 0});
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  std::string seen = t.say(asked, "www.test");
  for (const auto& server : asked.servers())
    seen += std::string(" ") + io::text(server.address()).c_str();
  streams_type streams = streams_on(t.ring);
  dns::connector connector(asked, streams, t.loop);
  std::optional<dns::connect_status> ended;
  exec::run(t.loop, connect_to(connector, "door", listener->local_endpoint().port(), &ended),
            t.ring);
  return seen + (ended == dns::connect_status::connected ? ", connected" : ", not connected");
}

// Runs `call` in a child and gives what it returned, or how it failed.
template <class F>
std::string said_in_child(F call) {
  auto prints = [&] { std::fputs(call().c_str(), stderr); };
  const auto end = testing::panics_detail::in_child(prints, true);
  return end.how == testing::child_end::kind::exited && end.code == 0 ? end.text
                                                                      : "failed: " + end.text;
}

// A source of IPv6 sockets that fails as it is told to, and counts how often it was asked.
struct failing_source {
  using socket_type = uring::legacy::udp6_socket;
  io::error with;
  int* asked;
  io::result<socket_type> open() {
    ++*asked;
    return std::unexpected(with);
  }
};
struct failing_source4 {
  using socket_type = uring::legacy::udp_socket;
  io::error with;
  io::result<socket_type> open() { return std::unexpected(with); }
};
uring::legacy::udp_socket_source ipv4_sockets(uring::ring& ring) {
  return uring::legacy::udp_socket_source(uring::udp_socket_source{&ring});
}

// The connections' contract, over ::1 with IPv6 streams or 127.0.0.1 with IPv4 ones. The sources
// are those that throw.
struct stream_fixture {
  using source_type =
      dns::either_family_streams<uring::tcp6_stream_source, uring::tcp_stream_source>;
  uring::ring owner;
  uring::monotonic_clock clock;
  exec::executor loop{clock_ref(clock)};
  fixed_buffer_pool<2048, 16> pool;
  source_type src{{&owner}, {&owner}};
  uring::tcp6_listener listening;
  io::ipv6_address to;
  std::uint16_t closed = 0;
  explicit stream_fixture(io::ipv6_address address) : to(address) {
    REQUIRE(owner.init());
    listening = uring::tcp6_listener::listen(owner, {io::ipv6_address::any(), 0});
    closed =
        uring::tcp6_listener::listen(owner, {io::ipv6_address::any(), 0}).local_endpoint().port();
  }
  source_type& source() { return src; }
  uring::tcp6_listener& listener() { return listening; }
  io::ipv6_endpoint listener_endpoint() const { return {to, listening.local_endpoint().port()}; }
  io::ipv6_endpoint closed_endpoint() const { return {to, closed}; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> work) {
    exec::run(loop, std::move(work), owner);
    return true;
  }
};

// `one` is refused an IPv6 address, sends to `other` over IPv4, and gives up a receive.
task<void> exchange(auto& one, auto& other) {
  const io::ipv6_address here = io::ipv6_address::mapped(first_address);
  fixed_buffer_pool<64, 4> buffers;
  lease out = buffers.try_acquire();
  out.append(3);
  const auto refused = co_await one.send_to(std::move(out), {io::ipv6_address::loopback(), 9});
  REQUIRE(!refused.status);
  CHECK(refused.status.error() == io::error::network_unreachable);
  CHECK_EQ(refused.buffer.bytes().size(), 3u);
  out = buffers.try_acquire();
  out.append(5);
  const io::ipv6_endpoint to(here, other.local_endpoint().port());
  const auto sent = co_await one.send_to(std::move(out), to);
  REQUIRE(sent.status);
  CHECK_EQ(*sent.status, 5u);
  const auto got = co_await other.receive_from(buffers.try_acquire());
  REQUIRE(got.status);
  CHECK_EQ(got.status->size, 5u);
  CHECK(got.status->source == io::ipv6_endpoint(here, one.local_endpoint().port()));
  CHECK(got.status->destination == here);
  CHECK(!got.status->truncated);
  io::cancel_source stop;
  stop.request_cancel();
  const auto canceled = co_await one.receive_from(buffers.try_acquire(), stop.token());
  REQUIRE(!canceled.status);
  CHECK(canceled.status.error() == io::error::canceled);
}

// The peer of a connection whose write side ends, or that is closed, reads the end.
task<void> ends(stream_fixture& fixture, bool close) {
  auto made = co_await fixture.src.connect(fixture.listener_endpoint(), {});
  auto peer = co_await fixture.listening.accept();
  REQUIRE(made && peer);
  if (close)
    made->close();
  else
    made->shutdown_write();
  io::cancel_source late;
  exec::executor::deadline limit(fixture.loop, late, fixture.loop.now() + seconds(5));
  const auto end = co_await peer->read(fixture.buffer(), late.token());
  CHECK(end.status && *end.status == 0);
}

} // namespace

TEST_CASE(
    "dns linux: where no IPv6 socket can be opened, IPv4 ones ask the servers that they reach, "
    "and dns::connector connects") {
  if (!network_of_our_own())
    SKIP("this system gives no network namespace");
  CHECK_EQ(said_in_child([] {
             if (!refuse_sockets(AF_INET6, EAFNOSUPPORT))
               return std::string("no filter");
             return seen_in_a_lab();
           }),
           "192.0.2.10 ::ffff:127.0.0.1 ::ffff:127.0.0.2 ::ffff:127.0.0.3, connected");
}

TEST_CASE("dns linux: with IPv6 switched off for the network, a lookup and a connection are as "
          "before, and an IPv6 server in the file costs no time") {
  if (!network_of_our_own())
    SKIP("this system gives no network namespace");
  CHECK_EQ(said_in_child([] {
             if (!new_network(0))
               return std::string("no network");
             write("/proc/sys/net/ipv6/conf/all/disable_ipv6", "1");
             std::string off;
             std::ifstream("/proc/sys/net/ipv6/conf/all/disable_ipv6") >> off;
             if (off != "1")
               return std::string("it is still on");
             lab t("127.0.0.1 door\n", "nameserver 2001:db8::53\nnameserver 127.0.0.1\n");
             dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
             const std::string found = t.say(asked, "www.test");
             const bool quick = t.took < seconds(1);
             return found + (quick ? " at once, " : " late, ") + t.say(asked, "door");
           }),
           "192.0.2.10 at once, 127.0.0.1");
}

TEST_CASE("dns linux: where no socket of either family can be opened, making a resolver throws") {
  if (!network_of_our_own())
    SKIP("this system gives no network namespace");
  CHECK_EQ(said_in_child([] {
             lab t;
             if (!refuse_sockets(AF_INET6, EAFNOSUPPORT) || !refuse_sockets(AF_INET, EMFILE))
               return std::string("no filter");
             try {
               dns::system_resolver made(t.ring, t.loop, t.chance, t.paths());
             } catch (const out_of_space& e) {
               return std::string(e.is(errc::no_descriptors) ? "no descriptors" : "another");
             }
             return std::string("made");
           }),
           "no descriptors");
}

TEST_CASE("dns either family: IPv4 sockets are taken where IPv6 fails, once and for all, and not "
          "where the machine is short of them") {
  uring::ring ring;
  REQUIRE(ring.init());
  int asked = 0;
  dns::either_family_sockets sockets(failing_source{io::error::unsupported, &asked},
                                     ipv4_sockets(ring));
  CHECK(!sockets.failure());
  CHECK(!sockets.has_ipv6());
  CHECK(sockets.open());
  CHECK_EQ(asked, 1);
  CHECK(sockets.reaches({io::ipv6_address::mapped(first_address), 53}));
  CHECK(!sockets.reaches({io::ipv6_address::loopback(), 53}));
  for (const io::error shortage : {io::error::no_descriptors, io::error::no_buffer_space})
    CHECK(dns::either_family_sockets(failing_source{shortage, &asked}, ipv4_sockets(ring))
              .failure() == shortage);
  CHECK(dns::either_family_sockets(failing_source{io::error::unsupported, &asked},
                                   failing_source4{io::error::io_failure})
            .failure() == io::error::io_failure);
}

TEST_CASE("dns either family: an IPv4 socket speaks of mapped addresses, and does not send to an "
          "IPv6 one") {
  uring::ring ring;
  REQUIRE(ring.init());
  uring::monotonic_clock clock;
  exec::executor loop{clock_ref(clock)};
  int asked = 0;
  dns::either_family_sockets sockets(failing_source{io::error::unsupported, &asked},
                                     ipv4_sockets(ring));
  auto one = sockets.open();
  auto other = sockets.open();
  REQUIRE(one && other);
  CHECK(one->local_endpoint().is_v4());
  exec::run(loop, exchange(*one, *other), ring);
}

TEST_CASE("dns either family: shutdown_write or close is the stream's own, and the peer reads the "
          "end") {
  for (const io::ipv6_address& to :
       {io::ipv6_address::loopback(), io::ipv6_address::mapped(first_address)})
    for (const bool close : {false, true}) {
      stream_fixture fixture(to);
      fixture.run(ends(fixture, close));
    }
}

TEST_CASE("dns either family: the connections pass the stream sources' contract, to an IPv6 and to "
          "an IPv4 address") {
  for (const char* name : io::testing::stream_source_case_names)
    for (const io::ipv6_address& to :
         {io::ipv6_address::loopback(), io::ipv6_address::mapped(first_address)}) {
      stream_fixture fixture(to);
      CHECK(io::testing::run_stream_source_case(fixture, name).ok());
      CHECK_EQ(fixture.owner.table().in_use(), 0u);
    }
}
