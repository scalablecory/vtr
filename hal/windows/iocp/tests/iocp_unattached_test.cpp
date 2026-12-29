// The listener that belongs to no port (vtr/iocp/unattached.hpp): what it takes is served by any
// port, on another thread; its event; and what an accepted socket has of it, or not.
#include "fixtures.hpp"

#include <optional>
#include <string_view>
#include <thread>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/iocp/unattached.hpp>
#include <vtr/testing/panics.hpp>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using iocp::native_socket;
using iocp::port;
using iocp::unattached_listener;

namespace {
constexpr io::ipv6_endpoint here{io::ipv6_address::loopback(), 0};

// An event of the test's.
struct event {
  event() : handle(::CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
  event(const event&) = delete;
  event& operator=(const event&) = delete;
  ~event() { ::CloseHandle(handle); }
  // Whether it is set within `ms`; it is no more then.
  [[nodiscard]] bool rung(DWORD ms) const {
    return ::WaitForSingleObject(handle, ms) == WAIT_OBJECT_0;
  }
  HANDLE handle;
};

// Clients that block, on this thread. They need Winsock, which the listener under test has.
struct client {
  explicit client(const unattached_listener& to) {
    ::sockaddr_in6 at{};
    at.sin6_family = AF_INET6;
    at.sin6_addr = in6addr_loopback;
    at.sin6_port = ::htons(to.local_endpoint().port());
    REQUIRE(::connect(socket, reinterpret_cast<const ::sockaddr*>(&at), sizeof at) == 0);
  }
  client(const client&) = delete;
  client& operator=(const client&) = delete;
  ~client() { ::closesocket(socket); }
  void say(std::string_view text) const {
    REQUIRE(::send(socket, text.data(), static_cast<int>(text.size()), 0) ==
            static_cast<int>(text.size()));
  }
  // What comes next; empty at the end.
  [[nodiscard]] std::string hear() const {
    char room[64];
    const int got = ::recv(socket, room, sizeof room, 0);
    return {room, static_cast<std::size_t>(got > 0 ? got : 0)};
  }
  SOCKET socket = ::socket(AF_INET6, SOCK_STREAM, 0);
};

native_socket taken(unattached_listener& from) {
  const auto got = from.accept();
  REQUIRE(got.has_value());
  return *got;
}

task<void> answer(iocp::tcp6_stream stream, lease room, bool* answered) {
  auto heard = co_await stream.read(std::move(room));
  VTR_ASSERT(heard.status.has_value());
  const auto sent = co_await stream.write(std::move(heard.buffer));
  *answered = sent.status.has_value();
}
} // namespace

TEST_CASE("iocp unattached: one thread takes a client and the port of another serves it") {
  unattached_listener listener(here);
  client guest(listener);
  const native_socket one = taken(listener);
  bool answered = false;
  std::thread server([&] {
    port p;
    fixed_buffer_pool<256, 1> pool;
    REQUIRE(p.attach(one));
    CHECK(drive(p, answer(iocp::tcp6_stream(p, one), pool.try_acquire(), &answered)));
  });
  guest.say("over there");
  CHECK_EQ(guest.hear(), "over there");
  server.join();
  CHECK(answered);
}

TEST_CASE("iocp unattached: an accept with nobody there ends at once") {
  unattached_listener listener(here);
  for (int i = 0; i < 2; ++i) {
    const auto got = listener.accept();
    REQUIRE(!got.has_value());
    CHECK(got.error() == unattached_listener::nobody);
  }
  client guest(listener);
  iocp::discard(taken(listener));
  CHECK(guest.hear().empty());
  REQUIRE(!listener.accept().has_value());
}

TEST_CASE("iocp unattached: its event is set for each who is there, also from before") {
  unattached_listener listener(here);
  client early(listener);
  event bell;
  listener.announce_by(bell.handle);
  CHECK(bell.rung(1000));
  client second(listener);
  client third(listener);
  // Whoever takes one hears that there are more, and at the end nothing.
  iocp::discard(taken(listener));
  CHECK(bell.rung(1000));
  iocp::discard(taken(listener));
  CHECK(bell.rung(1000));
  iocp::discard(taken(listener));
  CHECK(!listener.accept().has_value());
  (void)bell.rung(0); // Windows may have set it for one that was taken meanwhile
  CHECK(!bell.rung(50));
  client late(listener);
  CHECK(bell.rung(1000));
}

TEST_CASE("iocp unattached: what it takes waits, writes at once and stays in this program") {
  for (const bool at_once : {false, true}) {
    unattached_listener listener(here, 128, {.nodelay = at_once});
    event bell;
    listener.announce_by(bell.handle);
    client guest(listener);
    const native_socket one = taken(listener);
    // One that did not wait would fail with WSAEWOULDBLOCK.
    const DWORD ms = 20;
    REQUIRE(::setsockopt(one, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms),
                         sizeof ms) == 0);
    char room = 0;
    CHECK_EQ(::recv(one, &room, 1, 0), SOCKET_ERROR);
    CHECK_EQ(::WSAGetLastError(), WSAETIMEDOUT);
    CHECK_EQ(option_of(one, IPPROTO_TCP, TCP_NODELAY) != 0, at_once);
    DWORD flags = HANDLE_FLAG_INHERIT;
    REQUIRE(::GetHandleInformation(reinterpret_cast<HANDLE>(one), &flags) != 0);
    CHECK_EQ(flags & HANDLE_FLAG_INHERIT, 0u);
    iocp::discard(one);
  }
}

namespace {
void end_with_a_reset(const client& one) {
  const ::linger reset{.l_onoff = 1, .l_linger = 0};
  REQUIRE(::setsockopt(one.socket, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&reset),
                       sizeof reset) == 0);
}
// So many clients come, end before the server does, and it ends its side too.
void come_and_go(unattached_listener& listener, int clients, bool reset) {
  for (int i = 0; i < clients; ++i) {
    std::optional<client> one(listener);
    const native_socket served = taken(listener);
    if (reset)
      end_with_a_reset(*one);
    one.reset();
    iocp::discard(served);
  }
}
} // namespace

// Of the guard in iocp_loopback_only.cpp, which asks it of every test program at its end.
TEST_CASE("iocp unattached: a program's clients that closed first are counted, by a reset none") {
  unattached_listener listener(here);
  const int before = ports_left();
  come_and_go(listener, 3, true);
  CHECK_EQ(ports_left(), before);
  come_and_go(listener, 3, false);
  for (int i = 0; i < 100 && ports_left() < before + 3; ++i)
    ::Sleep(10); // Windows ends the last one by itself
  CHECK_EQ(ports_left(), before + 3);
  end_if_ports_are_left(before + 3);
  const auto [ended, text] = vtr::testing::panics_with([] { end_if_ports_are_left(2); });
  CHECK(ended);
  CHECK(text.contains("let them end with a reset"));
}

TEST_CASE("iocp unattached: a client that gave up is no hindrance to the next") {
  unattached_listener listener(here);
  {
    const client gone(listener);
    end_with_a_reset(gone);
  }
  client guest(listener);
  guest.say("still here");
  // Windows gives the first as an error, or as a connection that is over.
  bool heard = false;
  for (int i = 0; i < 2 && !heard; ++i) {
    const auto got = listener.accept();
    if (!got) {
      CHECK(io::is_accept_outcome(got.error()));
      continue;
    }
    char room[16];
    heard = ::recv(*got, room, sizeof room, 0) == 10;
    iocp::discard(*got);
  }
  CHECK(heard);
}

TEST_CASE("iocp unattached: a port in use is refused, and one that is closed says so") {
  unattached_listener listener(here);
  const io::ipv6_endpoint at = listener.local_endpoint();
  CHECK(at.address() == io::ipv6_address::loopback());
  CHECK(at.port() != 0);
  void (*volatile listen)(const io::ipv6_endpoint&) = [](const io::ipv6_endpoint& on) {
    const unattached_listener second(on);
  };
  bool refused = false;
  try {
    listen(at);
  } catch (const state_conflict& e) {
    refused = e.code() == errc::address_in_use;
  }
  CHECK(refused);
  listener.close();
  CHECK(listener.local_endpoint() == io::ipv6_endpoint{});
  const auto got = listener.accept();
  REQUIRE(!got.has_value());
  CHECK(got.error() == io::error::closed);
  listen(at); // the port is free again
}

TEST_CASE("iocp unattached: it outlives every port, and leaves nothing") {
  unsigned open[4]{};
  for (unsigned& now : open) {
    {
      std::optional<port> p(std::in_place);
      unattached_listener listener(here);
      p.reset();
      client guest(listener); // in the last port's Winsock it would not connect
      iocp::discard(taken(listener));
    }
    now = open_handles();
  }
  CHECK_EQ(open[3], open[1]); // the first time Windows opens what it keeps
}

TEST_CASE("iocp unattached: it takes IPv4 clients too") {
  unattached_listener listener(
      {io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 0});
  ::sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  at.sin_port = ::htons(listener.local_endpoint().port());
  const SOCKET guest = ::socket(AF_INET, SOCK_STREAM, 0);
  CHECK_EQ(::connect(guest, reinterpret_cast<const ::sockaddr*>(&at), sizeof at), 0);
  iocp::discard(taken(listener));
  ::closesocket(guest);
}

TEST_CASE("iocp unattached: Registered I/O is refused") {
  void (*volatile listen)() = [] {
    const unattached_listener one(here, 128, {.registered_io = true});
  };
  bool refused = false;
  try {
    listen();
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}
