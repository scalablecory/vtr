// Cables with computers on them, and on each computer several programs that share UDP port 5353
// as a system lets them: what goes to a group reaches every socket on the cable, the sender's
// own too, and what goes to port 5353 of one computer reaches one of its programs alone, the
// last that came (as Linux does it). On virtual time.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <deque>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace shared {

using namespace vtr;
using endpoint = io::ipv6_endpoint; // IPv4 as mapped addresses

struct cable;

// A computer's place on one cable.
struct computer {
  cable* on = nullptr;
  io::ipv4_address four{};
  std::vector<io::ipv6_address> six{};
  std::vector<io::ipv6_address> more{}; // that a program is not told of

  [[nodiscard]] bool has(const io::ipv6_address& a) const {
    if (a.is_v4_mapped())
      return a.v4() == four;
    return std::ranges::find(six, a) != six.end() || std::ranges::find(more, a) != more.end();
  }
};

class port_socket {
public:
  using endpoint_type = endpoint;
  explicit port_socket(computer& of);
  port_socket(const port_socket&) = delete;
  port_socket& operator=(const port_socket&) = delete;
  ~port_socket();

  class receive_awaiter {
  public:
    receive_awaiter(port_socket& of, lease room, io::cancel_token stop) noexcept
        : of_(&of), room_(std::move(room)), stop_(stop) {}
    bool await_ready() const noexcept { return !of_->inbox_.empty() || stop_.requested(); }
    void await_suspend(std::coroutine_handle<> waiter) noexcept {
      wake_.of = of_;
      of_->node_.handle = waiter;
      of_->waits_ = true;
      stop_.register_callback(
          wake_, [](io::cancel_registration* r) noexcept { static_cast<waker*>(r)->of->wake(); });
    }
    io::completion<io::datagram_info<endpoint>> await_resume();

  private:
    struct waker : io::cancel_registration {
      port_socket* of = nullptr;
    };
    port_socket* of_;
    lease room_;
    io::cancel_token stop_;
    waker wake_;
  };
  receive_awaiter receive_from(lease room, io::cancel_token stop = {}) {
    return {*this, std::move(room), stop};
  }
  // Has gone when it is called.
  struct send_awaiter {
    std::size_t size;
    lease data;
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() { return {size, std::move(data)}; }
  };
  send_awaiter send_to(lease data, const endpoint& to, io::cancel_token stop = {});
  [[nodiscard]] endpoint local_endpoint() const noexcept { return {{}, mdns::port}; }

private:
  friend struct cable;
  struct datagram {
    endpoint from, to;
    std::vector<std::byte> bytes;
  };
  void wake() noexcept;
  void arrive(datagram d) {
    inbox_.push_back(std::move(d));
    wake();
  }

  computer* of_;
  std::deque<datagram> inbox_;
  exec::schedule_node node_;
  bool waits_ = false;
};
static_assert(io::datagram_socket<port_socket>);

// A record, and a message that went over a cable.
struct record {
  dns::name name;
  std::uint16_t type = 0;
  std::uint32_t ttl = 0;
  std::vector<std::byte> data;
  int section = 0; // 1 answer, 2 authority, 3 additional
};
struct message {
  time::instant at{};
  endpoint from, to;
  bool response = false;
  std::vector<dns::reader::question> questions;
  std::vector<record> records;
  [[nodiscard]] bool names(const char* text, int section = 0) const;
};

struct cable {
  explicit cable(exec::executor& runs) : loop(&runs) {}

  // To every socket of this cable and of the one that it is bridged to, or to one computer.
  void send(const computer& of, const endpoint& to, std::span<const std::byte> bytes);

  exec::executor* loop;
  std::vector<port_socket*> sockets; // in the order they came
  std::vector<message> log;          // what was sent here
  cable* bridged = nullptr;          // hears everything of this cable too
};

inline bool is_group(const io::ipv6_address& a) {
  return a == mdns::group6 || a == io::ipv6_address::mapped(mdns::group);
}

inline port_socket::port_socket(computer& of) : of_(&of) { of.on->sockets.push_back(this); }
inline port_socket::~port_socket() { std::erase(of_->on->sockets, this); }
inline void port_socket::wake() noexcept {
  if (std::exchange(waits_, false))
    of_->on->loop->post(node_);
}
inline io::completion<io::datagram_info<endpoint>> port_socket::receive_awaiter::await_resume() {
  wake_.unregister();
  if (of_->inbox_.empty())
    return {std::unexpected(io::error::canceled), std::move(room_)};
  const datagram d = std::move(of_->inbox_.front());
  of_->inbox_.pop_front();
  io::datagram_info<endpoint> info;
  info.size = std::min(d.bytes.size(), room_.spare().size());
  info.source = d.from;
  info.destination = d.to.address();
  std::ranges::copy(std::span(d.bytes).first(info.size), room_.spare().begin());
  room_.commit(static_cast<std::uint32_t>(info.size));
  return {info, std::move(room_)};
}
inline port_socket::send_awaiter port_socket::send_to(lease data, const endpoint& to,
                                                      io::cancel_token) {
  of_->on->send(*of_, to, data.bytes());
  const std::size_t size = data.size();
  return {size, std::move(data)};
}

inline message parsed(std::span<const std::byte> bytes) {
  message m;
  dns::reader r(bytes);
  const auto h = r.read_header();
  REQUIRE(h.has_value());
  m.response = h->is_response();
  for (unsigned i = 0; i < h->qdcount; ++i) {
    dns::reader::question q;
    REQUIRE(r.read_question(q));
    m.questions.push_back(q);
  }
  const unsigned counts[3] = {h->ancount, h->nscount, h->arcount};
  for (int s = 0; s < 3; ++s)
    for (unsigned i = 0; i < counts[s]; ++i) {
      dns::reader::record rr;
      REQUIRE(r.read_record(rr));
      m.records.push_back({rr.rname, rr.type, rr.ttl, {rr.rdata.begin(), rr.rdata.end()}, s + 1});
    }
  return m;
}
inline void cable::send(const computer& of, const endpoint& to, std::span<const std::byte> bytes) {
  const io::ipv6_address own =
      to.address().is_v4_mapped() ? io::ipv6_address::mapped(of.four) : of.six.at(0);
  const endpoint from{own, mdns::port};
  message m = parsed(bytes);
  m.at = loop->now();
  m.from = from;
  m.to = to;
  log.push_back(std::move(m));
  const port_socket::datagram d{from, to, {bytes.begin(), bytes.end()}};
  if (is_group(to.address())) {
    for (cable* each : {this, bridged})
      if (each != nullptr)
        for (port_socket* s : each->sockets)
          s->arrive(d);
    return;
  }
  for (auto s = sockets.rbegin(); s != sockets.rend(); ++s)
    if ((*s)->of_->has(to.address())) {
      (*s)->arrive(d);
      return;
    }
}

inline dns::name named(const char* text) {
  dns::name n;
  REQUIRE(n.assign(text));
  return n;
}
inline bool message::names(const char* text, int section) const {
  const dns::name wanted = named(text);
  return std::ranges::any_of(records, [&](const record& r) {
    return equal(r.name, wanted) && (section == 0 || r.section == section);
  });
}
inline std::vector<std::byte> bytes_of(io::ipv4_address a) {
  std::vector<std::byte> b(4);
  store_be32(b.data(), a.value);
  return b;
}
inline std::vector<std::byte> bytes_of(const io::ipv6_address& a) {
  const auto b = std::as_bytes(std::span(a.bytes));
  return {b.begin(), b.end()};
}

} // namespace shared
