// The first look at a server, before any load: it finds the server, sees that it is on this
// computer, and asks twice for the page, so that there is a right answer to compare all others
// with. Two answers that differ are of a page that is another one each time.
#pragma once

#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "http1.hpp"
#include "http2.hpp"
#include "options.hpp"
#include "secure.hpp"

namespace load {

// What the first look found.
struct found {
  vtr::io::ipv6_endpoint at;
  right_answer right;
};

// How long an answer may take.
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

// The one request of a look, for the wire (http1.hpp).
template <class Wire>
struct single_request {
  typename Wire::mark mark{};
  enum class state : std::uint8_t { waits, sent, whole, failed };
  state now = state::waits;
  std::uint16_t status = 0;

  [[nodiscard]] bool over() const noexcept { return now == state::whole || now == state::failed; }
  [[nodiscard]] std::size_t count() const noexcept { return now == state::sent ? 1 : 0; }
  [[nodiscard]] typename Wire::mark& mark_of(std::size_t) noexcept { return mark; }
  void ended(std::size_t, verdict, std::uint16_t its_status) noexcept {
    now = state::whole;
    status = its_status;
  }
  void cut_off(std::size_t) noexcept { now = state::failed; }
};

// What came to one request.
struct one_answer {
  bool whole = false;           // false: none came, or none of this protocol
  std::size_t most_at_once = 0; // requests that the server takes on such a connection
};

// One answer from `way`, whose status and content go to `right`.
template <class Wire, class Stream>
vtr::task<one_answer> ask(Stream& way, const target& page, right_answer& right,
                          vtr::io::cancel_token stop) {
  const right_answer any{.status = 0, .content = {}, .same_content = false};
  typename Wire::common common(page, any, 1, &right.content);
  Wire wire(common);
  wire.begin();
  using state = single_request<Wire>::state;
  single_request<Wire> one;
  std::vector<std::byte> room(answer_reader::head_room);
  try {
    vtr::lease in = vtr::lease::borrow(room);
    bool ended = false; // the connection
    bool held = false;  // what has come waits for a write
    while (!ended && !one.over() && !wire.over()) {
      while (true) {
        const outgoing next = wire.fill(one.now == state::waits ? 1 : 0,
                                        [&one](std::size_t) -> auto& { return one.mark; });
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
  co_return one_answer{one.now == state::whole, wire.most_at_once()};
}
template <class Stream>
vtr::task<one_answer> ask(Stream& way, const options& what, right_answer& right,
                          vtr::io::cancel_token stop) {
  return what.speaks == protocol::http2 ? ask<http2>(way, what.to, right, stop)
                                        : ask<http1>(way, what.to, right, stop);
}

// Behind "it does not speak HTTP/2".
inline constexpr const char* other_way = " here. Without --http2 the requests go by HTTP/1.1";

// Behind the reason why the server's certificate is refused: how a person says that it is right.
inline std::string what_to_type(const options& what, const vtr::authentication_failure& why) {
  using vtr::tls::connect_error;
  if (why.is(connect_error::expired) || why.is(connect_error::not_yet_valid))
    return ""; // that counts for whoever is trusted
  const std::string begin = "load " + what.to.address() + " --trust ";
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
// The error is a line for the person who runs the tool.
template <vtr::net::network Net>
vtr::task<std::expected<found, std::string>> look(Net& net, const options& what, belief& whom) {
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
          : ". Perhaps it does not speak " + std::string(name_of(what.speaks)) + detail::other_way;
  found out;
  right_answer second;
  for (right_answer* into = &out.right; into != nullptr;) {
    vtr::io::cancel_source late;
    const vtr::exec::executor::deadline limit(net.loop(), late, net.loop().now() + probe_within);
    std::string why;
    detail::one_answer came;
    bool another = false; // the server's certificate is not the one that `whom` has
    try {
      auto names = net.resolver();
      auto way = co_await vtr::net::connect(net, names, what.to.host, what.to.port);
      out.at = way.peer_endpoint();
      if (!what.elsewhere && !detail::is_here(net, out.at.address()))
        co_return refused(what.to.host + " is another computer. Load can keep others from using "
                                         "a server: with --elsewhere you say that you may");
      if (what.to.secure) {
        auto safe =
            co_await secured(net, std::move(way), what.to.host, whom, what.speaks, late.token());
        if (safe && !agreed(*safe, what.speaks))
          why = "it does not speak " + std::string(name_of(what.speaks)) + detail::other_way;
        else if (safe)
          came = co_await detail::ask(*safe, what, *into, late.token());
      } else {
        came = co_await detail::ask(way, what, *into, late.token());
      }
    } catch (const vtr::authentication_failure& e) {
      why = e.what() + detail::what_to_type(what, e);
      another = e.is(vtr::tls::connect_error::other_certificate);
    } catch (const vtr::failure& e) {
      why = e.what();
      // What a server says that speaks none of what it is offered, among other things.
      using vtr::tls::connect_error;
      if (e.is(connect_error::refused))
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
                        (limit.expired()
                             ? "answer in 5 seconds"
                             : std::string(name_of(what.speaks)) + " answer" + perhaps));
    if (what.at_once > came.most_at_once)
      co_return refused(what.to.authority + " takes " + std::to_string(came.most_at_once) +
                        " requests at once on a connection, not " + std::to_string(what.at_once) +
                        ": give more --connections, and --at-once " +
                        std::to_string(came.most_at_once));
    into = into == &out.right ? &second : nullptr;
  }
  if (second.status != out.right.status || second.content != out.right.content) {
    out.right.same_content = false;
    out.right.content.clear();
  }
  co_return out;
}

} // namespace load
