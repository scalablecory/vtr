// The first look at a server, before any load: it finds the server, sees that it is on this
// computer, and asks twice for the page, so that there is a right answer to compare all others
// with. Two answers that differ are of a page that is another one each time. Of a scenario it asks
// for each call once, and all of them have to be right.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "http1.hpp"
#include "http2.hpp"
#include "http3.hpp"
#include "options.hpp"
#include "patience.hpp"
#include "quic_way.hpp"
#include "secure.hpp"

namespace load {

// What the first look found.
struct found {
  vtr::io::ipv6_endpoint at;
  right_answer right;
};

// How long an answer may take, by this program's own time (patience.hpp).
inline constexpr vtr::time::duration probe_within = vtr::time::seconds(5);

namespace detail {

// Whether the address is one of this computer's: a socket can be bound to no other.
template <vtr::net::network Net>
bool is_here(Net& net, const vtr::io::ipv6_address& at) {
  try {
    const auto tried = net.bind(vtr::io::ipv6_endpoint(at, 0));
    return true;
  } catch (const vtr::invalid_argument&) {
    return false;
  }
}
// Whether a connection leads to this computer. To one of its own addresses a system calls from
// that same address, so a stream that knows its own end needs no socket for the answer: on
// Windows a bound UDP socket can make the firewall ask the person at the screen.
template <class Net, class Stream>
bool leads_here(Net& net, const Stream& way) {
  const vtr::io::ipv6_address there = way.peer_endpoint().address();
  if constexpr (requires { way.local_endpoint(); })
    return there.is_loopback() || (there.is_v4_mapped() && there.v4().is_loopback()) ||
           there == way.local_endpoint().address();
  else
    return is_here(net, there);
}

// The one request of a look, for the wire (http1.hpp).
template <class Wire>
struct single_request {
  typename Wire::mark mark{};
  enum class state : std::uint8_t { waits, sent, whole, failed };
  state now = state::waits;
  std::uint16_t status = 0;
  verdict told = verdict::right;
  call what{}; // of a scenario

  [[nodiscard]] bool over() const noexcept { return now == state::whole || now == state::failed; }
  [[nodiscard]] std::size_t count() const noexcept { return now == state::sent ? 1 : 0; }
  [[nodiscard]] typename Wire::mark& mark_of(std::size_t) noexcept { return mark; }
  [[nodiscard]] const call& call_of(std::size_t) const noexcept { return what; }
  void ended(std::size_t, verdict its, std::uint16_t its_status) noexcept {
    now = state::whole;
    status = its_status;
    told = its;
  }
  void cut_off(std::size_t, std::string_view) noexcept { now = state::failed; }
  void malformed(std::size_t) noexcept { now = state::failed; }
  void refused(std::size_t) noexcept { now = state::failed; }
};

// What came to one request.
struct one_answer {
  bool whole = false;            // false: none came, or none of this protocol
  std::size_t most_at_once = 0;  // requests that the server takes on such a connection
  verdict told = verdict::right; // by a scenario
};

// One answer from `way`, whose status and content go to `right`: to `what` of the scenario
// `right.of`, when there is one.
template <class Wire, class Stream>
vtr::task<one_answer> ask(Stream& way, const target& page, right_answer& right, call what,
                          vtr::io::cancel_token stop) {
  const right_answer any{.status = 0, .content = {}, .same_content = false, .of = right.of};
  typename Wire::common common(page, any, 1, &right.content);
  Wire wire(common);
  wire.begin();
  using state = single_request<Wire>::state;
  single_request<Wire> one;
  one.what = what;
  std::vector<std::byte> room(answer_reader::head_room);
  try {
    vtr::lease in = vtr::lease::borrow(room);
    bool ended = false; // the connection
    bool held = false;  // what has come waits for a write
    while (!ended && !one.over() && !wire.over()) {
      while (true) {
        const outgoing next = wire.fill(
            one.now == state::waits ? 1 : 0, [&one](std::size_t) -> auto& { return one.mark; },
            [&one](std::size_t) { return one.what; });
        if (next.bytes.empty())
          break;
        if (next.requests != 0)
          one.now = state::sent;
        vtr::lease out = vtr::lease::borrow(next.bytes);
        out.commit(next.bytes.size());
        while (out.size() != 0) {
          auto put = co_await way.write(std::move(out), stop);
          if (!put.status)
            co_return one_answer{};
          out = std::move(put.buffer);
          out.trim_front(*put.status);
        }
      }
      if (!held) {
        if (in.tailroom() == 0) { // the start of a head or frame, behind what is used up
          std::memmove(in.storage(), in.bytes().data(), in.size());
          in.set_region(0, in.size());
        }
        auto got = co_await way.read(std::move(in), stop);
        in = std::move(got.buffer);
        if (!got.status)
          co_return one_answer{};
        ended = *got.status == 0;
      }
      if (ended)
        wire.closed(one);
      else
        in.trim_front(wire.feed(in.bytes(), in.tailroom() == 0 && in.offset() == 0, one));
      held = wire.holds();
    }
  } catch (const vtr::failure&) { // a reset
    co_return one_answer{};
  }
  right.status = one.status;
  co_return one_answer{one.now == state::whole, wire.most_at_once(), one.told};
}
template <class Stream>
vtr::task<one_answer> ask(Stream& way, const options& what, right_answer& right, call one,
                          vtr::io::cancel_token stop) {
  return what.speaks == protocol::http2 ? ask<http2>(way, what.to, right, one, stop)
                                        : ask<http1>(way, what.to, right, one, stop);
}

// As ask(), by HTTP/3.
template <class Way>
vtr::task<one_answer> ask_by_quic(Way& way, const target& page, right_answer& right, call what,
                                  vtr::io::cancel_token stop) {
  const right_answer any{.status = 0, .content = {}, .same_content = false, .of = right.of};
  http3::common common(page, any, 1, &right.content);
  http3 wire(common);
  wire.begin(way.end());
  vtr::exec::executor& loop = *way.end().loop;
  using state = single_request<http3>::state;
  single_request<http3> one;
  one.what = what;
  std::vector<std::byte> room(http3::room);
  while (!one.over() && !stop.requested()) {
    while (true) {
      const outgoing next = wire.fill(
          one.now == state::waits ? 1 : 0, [&one](std::size_t) -> auto& { return one.mark; },
          one.count(), [&one](std::size_t) { return one.what; });
      if (next.requests != 0)
        one.now = state::sent;
      if (next.bytes.empty())
        break;
      vtr::lease out = vtr::lease::borrow(next.bytes);
      out.commit(next.bytes.size());
      (void)co_await way.write(std::move(out), stop);
    }
    if (wire.over())
      break;
    vtr::io::linked_cancel_source late(stop);
    const vtr::exec::executor::deadline limit(
        loop, late.source(), std::max(wire.wakes_at(), loop.now() + vtr::time::milliseconds(1)));
    auto got = co_await way.read(vtr::lease::borrow(room), late.token());
    if (got.status)
      (void)wire.feed(got.buffer.bytes(), true, one);
    else if (!late.token().requested()) // an ICMP message, or no memory: not again at once
      (void)co_await loop.sleep_for(vtr::time::milliseconds(1), stop);
  }
  right.status = one.status;
  const std::size_t most = wire.most_at_once();
  co_await way.goodbye();
  co_return one_answer{one.now == state::whole, most, one.told};
}

// Behind the server's name, when an answer to a scenario's call is not the right one: what came,
// and its first bytes.
inline std::string not_right(const scenario& of, const call& one, const right_answer& came) {
  std::string out = " answers " + std::string(of.calls()[one.number]);
  if (const std::uint16_t right = of.right_status(one); came.status != right)
    out += " with status " + std::to_string(came.status) + ", not " + std::to_string(right);
  else
    out += " with another content than it has to have";
  if (!came.content.empty()) {
    out += ": ";
    for (const char c : std::string_view(came.content).substr(0, 200))
      out += static_cast<unsigned char>(c) < ' ' || c == '\x7f' ? ' ' : c;
    if (came.content.size() > 200)
      out += " ...";
  }
  return out + "\nA scenario needs a server of benchmarks/suite/contract.md, and for the shop a "
               "database that no other run has used up (benchmarks/suite/database.py)";
}

// The addresses of the server, those of IPv6 first. Throws: net::connect_error, when it has none.
template <vtr::net::network Net>
vtr::task<std::vector<vtr::io::ipv6_endpoint>> addresses_of(Net& net, const target& page,
                                                            vtr::io::cancel_token stop) {
  using vtr::dns::family;
  using vtr::dns::status;
  using vtr::net::connect_error;
  auto names = net.resolver();
  std::vector<vtr::io::ipv6_endpoint> out;
  std::optional<connect_error> why;
  for (const family kind : {family::ipv6, family::ipv4}) {
    const vtr::dns::result found = co_await names.resolve(page.host, kind, stop);
    for (std::size_t i = 0; found.code == status::ok && i < found.count; ++i)
      out.push_back(kind == family::ipv6
                        ? vtr::io::ipv6_endpoint(found.v6(i), page.port)
                        : vtr::io::ipv6_endpoint(vtr::io::ipv4_endpoint(found.v4(i), page.port)));
    const bool none = found.code == status::no_such_name || found.code == status::no_data ||
                      found.code == status::bad_name;
    if (found.code != status::ok && (!why || !none))
      why = none                               ? connect_error::no_such_name
            : found.code == status::local_name ? connect_error::local_name
            : found.code == status::timed_out  ? connect_error::names_silent
                                               : connect_error::names_failed;
  }
  if (out.empty())
    vtr::raise<vtr::connection_failure>(why.value_or(connect_error::no_such_name));
  co_return out;
}

// The first of the addresses at which somebody speaks QUIC. Nobody says that nobody is there, so
// each has its share of the time. One that refuses for now, as after a load that it is not done
// with (CONNECTION_REFUSED), is asked again within that. `tried` is what it took. Throws: as
// quic_network::connect, and connect_error (nobody_answers).
template <vtr::net::network Net>
vtr::task<typename quic_network<Net>::stream_type>
first_by_quic(quic_network<Net>& net, const std::vector<vtr::io::ipv6_endpoint>& all,
              datagrams& tried) {
  const struct counted { // when connect() throws, too
    ~counted() { *out = net->in_handshakes(); }
    quic_network<Net>* net;
    datagrams* out;
  } at_the_end{&net, &tried};
  for (const vtr::io::ipv6_endpoint& each : all) {
    vtr::io::cancel_source late;
    const patience limit(net.loop(), late, probe_within / static_cast<std::int64_t>(all.size()));
    constexpr auto full = static_cast<quic_refusal>(0x02); // CONNECTION_REFUSED (RFC 9000 20.1)
    bool was_full = false;
    for (vtr::time::duration pause = vtr::time::milliseconds(50); !limit.ended();
         pause = pause * 2) {
      bool is_full = false;
      try {
        auto way = co_await net.connect(each, late.token());
        if (way)
          co_return std::move(*way);
      } catch (const vtr::connection_failure& e) {
        if (!e.is(full))
          throw;
        is_full = was_full = true;
      }
      if (!is_full)
        break;
      (void)co_await net.loop().sleep_for(pause, late.token());
    }
    if (was_full)
      vtr::raise<vtr::connection_failure>(full);
  }
  vtr::raise<vtr::connection_failure>(vtr::net::connect_error::nobody_answers);
}

// Behind "nobody answers there", or in its place when somebody did.
inline std::string how_silent(const datagrams& tried) {
  const std::string went =
      std::to_string(tried.sent) + (tried.sent == 1 ? " datagram" : " datagrams");
  const std::string within = " in " + std::to_string(probe_within.ns / 1'000'000'000) + " seconds";
  if (tried.came == 0)
    return "nobody answers there: " + went + " got no answer" + within;
  return "the handshake did not end" + within + ": " + went + " went there, and " +
         std::to_string(tried.came) + " came back";
}

// Behind "it does not speak HTTP/2".
inline std::string other_way(protocol speaks) {
  return std::string(" here. Without ") + (speaks == protocol::http3 ? "--http3" : "--http2") +
         " the requests go by HTTP/1.1";
}

// Behind the reason why the server's certificate is refused: how a person says that it is right.
inline std::string what_to_type(const options& what, const vtr::authentication_failure& why) {
  using vtr::tls::connect_error;
  if (why.is(connect_error::expired) || why.is(connect_error::not_yet_valid))
    return ""; // that counts for whoever is trusted
  const std::string_view by = what.speaks == protocol::http3   ? " --http3"
                              : what.speaks == protocol::http2 ? " --http2"
                                                               : "";
  const std::string begin = "load " + what.to.address() + std::string(by) + " --trust ";
  if (!what.trust.empty())
    return ". --trust " + what.trust +
           " does not vouch for it. A server that makes a new certificate at each start, as vtr's "
           "hello-web, has a new fingerprint each time";
  return ". If this server is yours, name its certificate file, or the SHA-256 fingerprint that it "
         "prints when it starts, as vtr's hello-web does:\n  " +
         begin + "FILE.pem\n  " + begin + "3F:A0:...";
}

} // namespace detail

// `whom` is what --trust says; when nothing was said it becomes the system's list, and when it
// names a file it is settled which of its two meanings that has. It serves the workers then.
// `mix` is the scenario, if there is one; it outlives what is found. The error is a line for the
// person who runs the tool.
template <vtr::net::network Net>
vtr::task<std::expected<found, std::string>> look(Net& net, const options& what, belief& whom,
                                                  scenario* mix = nullptr) {
  const auto refused = [](std::string why) -> std::expected<found, std::string> {
    return std::unexpected(std::move(why));
  };
  // Read once: each connection of the load would read the system's list anew.
  if constexpr (vtr::tls::knows_authorities<Net>) {
    if (what.to.secure && whom.empty())
      whom.authorities = net.authorities();
  }
  const std::string perhaps =
      what.speaks == protocol::http1
          ? (what.to.secure ? "" : ". Perhaps it speaks HTTP/2 alone here: --http2 asks for that")
          : ". Perhaps it does not speak " + std::string(name_of(what.speaks)) +
                detail::other_way(what.speaks);
  const std::string stranger = what.to.host +
                               " is another computer. Load can keep others from using a server: "
                               "with --elsewhere you say that you may";
  found out;
  right_answer second;
  draws random(0);
  const std::size_t turns = mix != nullptr ? mix->calls().size() : 2;
  for (std::size_t turn = 0; turn < turns;) {
    right_answer* const into = turn == 0 || mix != nullptr ? &out.right : &second;
    into->content.clear();
    into->of = mix;
    const call one = mix != nullptr ? mix->one_of(turn, random) : call{};
    vtr::io::cancel_source late;
    const patience limit(net.loop(), late, probe_within);
    datagrams tried;
    std::string why;
    detail::one_answer came;
    bool another = false; // the server's certificate is not the one that `whom` has
    try {
      if (what.speaks == protocol::http3) {
        auto all = co_await detail::addresses_of(net, what.to, late.token());
        if (!what.elsewhere)
          std::erase_if(all,
                        [&net](const auto& each) { return !detail::is_here(net, each.address()); });
        if (all.empty())
          co_return refused(stranger);
        quic_network<Net> by_quic(net, what.to.host, whom, 1,
                                  http3::common::most_of_one(what.to, mix != nullptr));
        auto way = co_await detail::first_by_quic(by_quic, all, tried);
        out.at = way.peer_endpoint();
        came = co_await detail::ask_by_quic(way, what.to, *into, one, late.token());
      } else {
        auto names = net.resolver();
        auto way = co_await vtr::net::connect(net, names, what.to.host, what.to.port);
        out.at = way.peer_endpoint();
        if (!what.elsewhere && !detail::leads_here(net, way))
          co_return refused(stranger);
        if (what.to.secure) {
          auto safe =
              co_await secured(net, std::move(way), what.to.host, whom, what.speaks, late.token());
          if (safe && !agreed(*safe, what.speaks))
            why = "it does not speak " + std::string(name_of(what.speaks)) +
                  detail::other_way(what.speaks);
          else if (safe)
            came = co_await detail::ask(*safe, what, *into, one, late.token());
        } else {
          came = co_await detail::ask(way, what, *into, one, late.token());
        }
      }
    } catch (const vtr::authentication_failure& e) {
      why = e.what() + detail::what_to_type(what, e);
      another = e.is(vtr::tls::connect_error::other_certificate);
    } catch (const vtr::failure& e) {
      why = e.what();
      // What a server says that speaks none of what it is offered, among other things.
      using vtr::tls::connect_error;
      const bool silent =
          what.speaks == protocol::http3 && e.is(vtr::net::connect_error::nobody_answers);
      if (silent)
        why = detail::how_silent(tried);
      if (e.is(connect_error::refused) || (silent && tried.came == 0))
        why += perhaps;
      if (e.is(connect_error::refused) || e.is(connect_error::no_common_version))
        why += ". This program offers " + std::string(agreed_on) + " alone";
    }
    if (another && whom.ask_authorities())
      continue; // once: from now on `whom` has no certificate of a server
    if (!why.empty())
      co_return refused(what.to.authority + ": " + why);
    if (!came.whole)
      co_return refused(what.to.authority + " took the connection, and gave no " +
                        (limit.ended() ? "answer in 5 seconds"
                                       : std::string(name_of(what.speaks)) + " answer" + perhaps));
    if (what.at_once > came.most_at_once)
      co_return refused(what.to.authority + " takes " + std::to_string(came.most_at_once) +
                        " requests at once on a connection, not " + std::to_string(what.at_once) +
                        ": give more --connections, and --at-once " +
                        std::to_string(came.most_at_once));
    if (mix != nullptr && came.told != verdict::right)
      co_return refused(what.to.authority + detail::not_right(*mix, one, *into));
    ++turn;
  }
  if (mix != nullptr) {
    out.right.content.clear();
    co_return out;
  }
  if (second.status != out.right.status || second.content != out.right.content) {
    out.right.same_content = false;
    out.right.content.clear();
  }
  co_return out;
}

} // namespace load
