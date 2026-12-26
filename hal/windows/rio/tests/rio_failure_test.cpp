// What the backend does when a Registered I/O call fails. Such failures cannot be brought
// about on purpose, so these tests replace the call.
#include "../src/native.hpp"
#include "fixtures.hpp"

#include <span>
#include <vtr/io/testing/thrown.hpp>

using namespace vtr;
using namespace vtr::rio::testing;
using io::ipv4_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::thrown;

namespace vtr::iocp::testing {
// The next `count` sockets are refused with `error`: iocp's tests/iocp_loopback_only.cpp.
void refuse_sockets(int count, int error, int after = 0) noexcept;
} // namespace vtr::iocp::testing

namespace {
// The real functions, back in place when it goes out of scope.
struct replaced {
  RIO_EXTENSION_FUNCTION_TABLE real = rio::functions();
  replaced() = default;
  replaced(const replaced&) = delete;
  replaced& operator=(const replaced&) = delete;
  ~replaced() { rio::functions() = real; }
};
constexpr caught no_room{thrown::out_of_space, vtr::errc::no_buffer_space};

task<void> connect_one(rio::engine& on, rio::tcp_stream* left, rio::tcp_stream* right) {
  auto [a, b] = co_await connected_pair<ipv4_endpoint>(on);
  *left = std::move(a);
  *right = std::move(b);
}
struct outcome_of {
  bool done = false;
  bool ok = false;
  caught threw;
};
template <class Op>
task<void> record(Op make, outcome_of* out) {
  try {
    const auto done = co_await make();
    if constexpr (requires { done.status; })
      out->ok = done.status.has_value();
    else
      out->ok = done.has_value();
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}
} // namespace

namespace {
// What the first engine of a program throws when its first socket is refused with `error`.
caught first_engine(iocp::port& p, int error) {
  const replaced calls;
  rio::functions() = {}; // as before the first engine
  iocp::testing::refuse_sockets(1, error);
  return caught_from([&] { const rio::engine on(p, roomy()); });
}
} // namespace

TEST_CASE("rio: a Windows without Registered I/O is refused as unsupported") {
  iocp::port p;
  CHECK(first_engine(p, WSAEINVAL) == (caught{thrown::invalid_argument, vtr::errc::unsupported}));
}

TEST_CASE("rio: a first engine without a socket to be had says that, not unsupported") {
  iocp::port p;
  CHECK(first_engine(p, WSAEMFILE) == (caught{thrown::out_of_space, vtr::errc::no_descriptors}));
  CHECK(first_engine(p, WSAENOBUFS) == no_room);
}

TEST_CASE("rio: memory or a queue that Windows refuses is thrown, with nothing kept") {
  iocp::port p;
  {
    const rio::engine first(p, roomy());
  } // the functions are found
  const auto making = [&] { return caught_from([&] { const rio::engine on(p, roomy()); }); };
  {
    replaced calls;
    rio::functions().RIORegisterBuffer = [](PCHAR, DWORD) -> RIO_BUFFERID {
      ::WSASetLastError(WSAENOBUFS);
      return RIO_INVALID_BUFFERID;
    };
    CHECK(making() == no_room);
  }
  {
    replaced calls;
    rio::functions().RIOCreateCompletionQueue = [](DWORD, PRIO_NOTIFICATION_COMPLETION) -> RIO_CQ {
      ::WSASetLastError(WSAENOBUFS);
      return RIO_INVALID_CQ;
    };
    CHECK(making() == no_room);
  }
  CHECK(making() == caught{});
}

TEST_CASE("rio: a socket whose queue Windows refuses takes no share, and stays its owner's") {
  iocp::port p;
  rio::engine on(p, roomy());
  std::pair<iocp::tcp_stream, iocp::tcp_stream> made;
  auto connect = [](iocp::port& at, decltype(made)* out) -> task<void> {
    *out = co_await connected_sockets<ipv4_endpoint>(at);
  };
  REQUIRE(drive(p, connect(p, &made)));
  const replaced calls;
  rio::functions().RIOCreateRequestQueue = [](SOCKET, ULONG, ULONG, ULONG, ULONG, RIO_CQ, RIO_CQ,
                                              PVOID) -> RIO_RQ {
    ::WSASetLastError(WSAENOBUFS);
    return RIO_INVALID_RQ;
  };
  const auto refused = rio::tcp_stream::adopt(on, std::move(made.first));
  CHECK(!refused && refused.error() == io::error::no_buffer_space);
  CHECK(on.last_refusal().what == rio::resource::request_queue);
  CHECK_EQ(on.last_refusal().windows_error, std::uint32_t{WSAENOBUFS});
  CHECK(made.first.socket() != iocp::no_socket);
  CHECK(caught_from([&] {
          (void)rio::udp_socket::bind(
              on, loopback<ipv4_endpoint>(),
              {.receives = 4, .receive_size = 100, .sends = 1, .send_size = 100});
        }) == no_room);
  CHECK_EQ(on.reserved(), 0u);
}

TEST_CASE("rio: a receive that cannot be started fails the reads; close still ends the stream") {
  iocp::port p;
  rio::engine on(p, roomy());
  rio::tcp_stream client, server;
  REQUIRE(drive(p, connect_one(on, &client, &server)));
  const replaced calls;
  rio::functions().RIOReceive = [](RIO_RQ, PRIO_BUF, ULONG, DWORD, PVOID) -> BOOL {
    ::WSASetLastError(WSAECONNRESET);
    return FALSE;
  };
  outcome_of first, second;
  const auto reading = [&] { return server.read(); };
  REQUIRE(drive(p, record(reading, &first)));
  REQUIRE(drive(p, record(reading, &second)));
  constexpr caught reset{thrown::connection_failure, vtr::errc::connection_reset};
  CHECK(first.threw == reset && second.threw == reset);
  CHECK_EQ(leased(on), 0u);
  server.close();
  client.close(); // it cannot wait for its peer either
  CHECK_EQ(on.closing(), 0u);
  CHECK_EQ(on.reserved(), 0u);
}

TEST_CASE("rio: a send that cannot be started fails that write and the later ones") {
  iocp::port p;
  rio::engine on(p, roomy());
  rio::tcp_stream client, server;
  REQUIRE(drive(p, connect_one(on, &client, &server)));
  const std::byte bytes[10]{};
  const auto writing = [&] { return server.write(bytes); };
  outcome_of refused, later;
  {
    const replaced calls;
    rio::functions().RIOSend = [](RIO_RQ, PRIO_BUF, ULONG, DWORD, PVOID) -> BOOL {
      ::WSASetLastError(WSAENOBUFS);
      return FALSE;
    };
    start_detached(record(writing, &refused));
    CHECK(refused.done && !refused.ok);
  }
  REQUIRE(drive(p, record(writing, &later)));
  CHECK(!later.ok);
  CHECK_EQ(leased(on), 0u);
}

namespace {
decltype(RIO_EXTENSION_FUNCTION_TABLE::RIOReceiveEx) real_receive = nullptr;
// Refuses every receive, and lets the commit of those queued before through.
BOOL PASCAL refuse_receive(RIO_RQ queue, PRIO_BUF data, ULONG count, PRIO_BUF local,
                           PRIO_BUF remote, PRIO_BUF control, PRIO_BUF flags, DWORD how,
                           PVOID context) {
  if (how == RIO_MSG_COMMIT_ONLY)
    return real_receive(queue, data, count, local, remote, control, flags, how, context);
  ::WSASetLastError(WSAENOBUFS);
  return FALSE;
}
} // namespace

TEST_CASE("rio: when receives cannot be posted again, the datagrams there arrive, then it fails") {
  iocp::port p;
  rio::engine on(p, roomy());
  fixed_buffer_pool<2048, 8> pool;
  constexpr rio::datagram_limits limits{
      .receives = 2, .receive_size = 100, .sends = 4, .send_size = 100};
  auto from = rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits);
  auto to = rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits);
  const auto sending = [&] {
    lease out = pool.try_acquire();
    out.append(10);
    return from.send_to(std::move(out), to.local_endpoint());
  };
  const auto receiving = [&] { return to.receive_from(pool.try_acquire()); };
  outcome_of got[4], sent[2];
  for (outcome_of& each : std::span(got).first(3))
    start_detached(record(receiving, &each));
  const replaced calls;
  real_receive = calls.real.RIOReceiveEx;
  rio::functions().RIOReceiveEx = &refuse_receive;
  for (outcome_of& each : sent)
    REQUIRE(drive(p, record(sending, &each)));
  // The third waits for a datagram that no receive is left for: it ends instead.
  CHECK(turn_until(p, [&] { return got[0].done && got[1].done && got[2].done; }));
  CHECK(got[0].ok && got[1].ok && !got[2].ok);
  start_detached(record(receiving, &got[3])); // a later one ends inside the call
  CHECK(got[3].done && !got[3].ok);
}

TEST_CASE("rio: a send whose request Windows refuses ends with it, and its slot is free") {
  iocp::port p;
  rio::engine on(p, roomy());
  fixed_buffer_pool<2048, 8> pool;
  auto s =
      rio::udp_socket::bind(on, loopback<ipv4_endpoint>(),
                            {.receives = 2, .receive_size = 100, .sends = 1, .send_size = 100});
  const auto sending = [&] {
    lease out = pool.try_acquire();
    out.append(10);
    return s.send_to(std::move(out), s.local_endpoint());
  };
  {
    const replaced calls;
    rio::functions().RIOSendEx = [](RIO_RQ, PRIO_BUF, ULONG, PRIO_BUF, PRIO_BUF, PRIO_BUF, PRIO_BUF,
                                    DWORD, PVOID) -> BOOL {
      ::WSASetLastError(WSAEINVAL);
      return FALSE;
    };
    outcome_of refused;
    REQUIRE(drive(p, record(sending, &refused)));
    CHECK(refused.threw == (caught{thrown::invalid_argument, vtr::errc::invalid_argument}));
  }
  outcome_of sent;
  REQUIRE(drive(p, record(sending, &sent)));
  CHECK(sent.ok);
}
