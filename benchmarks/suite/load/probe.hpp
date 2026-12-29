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

// One answer from `way`, whose content goes to `right`. False: none came, or no HTTP/1.1.
template <class Stream>
vtr::task<bool> ask(Stream& way, std::string request, right_answer& right,
                    vtr::io::cancel_token stop) {
  const right_answer any{.status = 0, .content = {}, .same_content = false};
  answer_reader reader(any, &right.content);
  bool whole = false;
  std::vector<std::byte> room(answer_reader::head_room);
  try {
    vtr::lease out = vtr::lease::borrow(std::as_writable_bytes(std::span(request)));
    out.commit(request.size());
    while (out.size() != 0) {
      auto put = co_await way.write(std::move(out), stop);
      if (!put.status)
        co_return false;
      out = std::move(put.buffer);
      out.trim_front(*put.status);
    }
    vtr::lease in = vtr::lease::borrow(room);
    while (!whole && !reader.broken()) {
      if (in.tailroom() == 0) { // the start of a head, behind a content that is used up
        std::memmove(in.storage(), in.bytes().data(), in.size());
        in.set_region(0, in.size());
      }
      auto got = co_await way.read(std::move(in), stop);
      in = std::move(got.buffer);
      if (!got.status)
        co_return false;
      if (*got.status == 0) {
        verdict last{};
        whole = reader.ended_by_close(last);
        break;
      }
      const auto bytes = in.bytes();
      in.trim_front(reader.feed({reinterpret_cast<char*>(bytes.data()), bytes.size()},
                                [&whole](verdict) { whole = true; }));
    }
  } catch (const vtr::failure&) { // a reset
    co_return false;
  }
  right.status = reader.status();
  co_return whole;
}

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
  found out;
  right_answer second;
  for (right_answer* into = &out.right; into != nullptr;) {
    vtr::io::cancel_source late;
    const vtr::exec::executor::deadline limit(net.loop(), late, net.loop().now() + probe_within);
    std::string why;
    bool whole = false;
    bool another = false; // the server's certificate is not the one that `whom` has
    try {
      auto names = net.resolver();
      auto way = co_await vtr::net::connect(net, names, what.to.host, what.to.port);
      out.at = way.peer_endpoint();
      if (!what.elsewhere && !detail::is_here(net, out.at.address()))
        co_return refused(what.to.host + " is another computer. Load can keep others from using "
                                         "a server: with --elsewhere you say that you may");
      if (what.to.secure) {
        auto safe = co_await secured(net, std::move(way), what.to.host, whom, late.token());
        if (safe)
          whole = co_await detail::ask(*safe, what.to.request(), *into, late.token());
      } else {
        whole = co_await detail::ask(way, what.to.request(), *into, late.token());
      }
    } catch (const vtr::authentication_failure& e) {
      why = e.what() + detail::what_to_type(what, e);
      another = e.is(vtr::tls::connect_error::other_certificate);
    } catch (const vtr::failure& e) {
      why = e.what();
    }
    if (another && whom.ask_authorities())
      continue; // once: from now on `whom` has no certificate of a server
    if (!why.empty())
      co_return refused(what.to.authority + ": " + why);
    if (!whole)
      co_return refused(what.to.authority +
                        (limit.expired() ? " took the connection, and gave no answer in 5 seconds"
                                         : " took the connection, and gave no HTTP/1.1 answer"));
    into = into == &out.right ? &second : nullptr;
  }
  if (second.status != out.right.status || second.content != out.right.content) {
    out.right.same_content = false;
    out.right.content.clear();
  }
  co_return out;
}

} // namespace load
