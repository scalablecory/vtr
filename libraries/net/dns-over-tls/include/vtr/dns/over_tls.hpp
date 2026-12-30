// A network on which names are looked up in private: over DNS over TLS (RFC 7858), from name
// servers that prove who they are. Nobody on the way reads which names a program asks for, nor
// forges an answer.
//
//   task<void> private_trains(auto& plain) {
//     dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}});
//     co_await show_trains(net, "Utrecht"); // the program as it was
//   }
//
// It is a net::network over the one that the program has, and differs from it in one thing, whom
// it asks for names. All that takes a network then asks in private: web::client, tls::connect,
// ntp::ask, `net.resolver()`. The connections themselves go as before, and whoever is on the way
// sees the addresses that they go to; and for many servers the name, which a client says in the
// clear when it begins a TLS connection.
//
// A name is never asked for in the clear. When no server can be had a lookup fails, and what
// comes of it says why (privacy_error.hpp):
//
//   catch (const vtr::failure& e) {   // names could not be looked up in private: the name
//     std::println("{}", e.what());   //     server's certificate is for another name
//     if (dns::no_private_names(e))   // that case, and not a web server that is down
//
// A program that wants names at any price passes `plain`, and so says it.
//
// Not asked of the servers, nor of anybody: an address as text, `localhost`, what this machine's
// hosts file has, and names under .local, which are found by mDNS. A short name, `printer`, is
// not completed with the machine's search list. The machine's own name servers are not asked, so
// names that only they know, as those of an office, are not found.
//
// To check a certificate takes a list of authorities and the time of day. A system has both. A
// machine without an operating system has neither, and is given them; the time server is then
// named by its address, since its name could not be looked up yet:
//
//   const auto told = co_await ntp::ask(plain, "192.0.2.123");
//   net::told_time clock(told, plain.loop());
//   dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}},
//                     {.authorities = roots, .clock = clock});
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/detail/private_names.hpp>
#include <vtr/dns/privacy_error.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>

namespace vtr::dns {

// `Plain` is the network below, which outlives this object; and this outlives all that is made
// from it. It stays where it is. One is enough for a program: all lookups share its connections
// and what it remembers. A connection to a server is made for the first name, kept while names
// are asked for, and closed 10 s after the last.
template <net::network Plain>
class over_tls {
  using names_type = detail::private_names<Plain>;

public:
  using endpoint_type = typename Plain::endpoint_type;
  using stream_type = typename Plain::stream_type;
  using listener_type = typename Plain::listener_type;
  using socket_type = typename Plain::socket_type;

  // Gives the names, over the one connection to each server: `co_await names.resolve(host,
  // family)`, as every resolver of vtr::dns. A copyable handle.
  class resolver_type {
  public:
    // How it ended is the result's `code`, and a failure to find an address is no exception; why()
    // then has the reason, if it was that no server could be asked. Throws: out_of_space for a
    // frame.
    auto resolve(std::string_view host, family kind, io::cancel_token stop = {}) {
      return names_->resolve(host, kind, stop);
    }
    // At most `limit` long, as machine_resolver's. Awaited at once.
    auto resolve(std::string_view host, family kind, time::duration limit,
                 io::cancel_token stop = {}) {
      return names_->resolve(host, kind, limit, stop);
    }
    // The form that dns::connector calls, with type_a or type_aaaa.
    auto resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
      return names_->resolve(host, type, stop);
    }

  private:
    friend class over_tls;
    explicit resolver_type(names_type& names) noexcept : names_(&names) {}
    names_type* names_;
  };

  // One to three servers, the first the favorite: the next is asked when it does not answer.
  // Nothing is sent before the first lookup. The texts are copied; what `how` looks into outlives
  // this. Throws: invalid_argument (server_list_error) for what is wrong with a server;
  // state_conflict (tls::connect_error: no_authorities, no_clock) when neither `how` nor `plain`
  // has what a certificate is checked with; io_failure without random numbers.
  over_tls(Plain& plain, std::initializer_list<tls_server> servers, over_tls_options how = {})
      : over_tls(plain, std::span(servers.begin(), servers.size()), how) {}
  // The same for servers that a file or a person names.
  over_tls(Plain& plain, std::span<const tls_server> servers, over_tls_options how = {})
      : plain_(&plain), names_(plain, servers, how) {}
  // Its lookups have ended before.
  ~over_tls() = default;
  over_tls(const over_tls&) = delete;
  over_tls& operator=(const over_tls&) = delete;

  // --- names --------------------------------------------------------------------------------

  [[nodiscard]] resolver_type resolver() noexcept { return resolver_type(names_); }
  // Why no private name server can be asked just now, as a sentence for a person; empty when one
  // can, or none was needed yet.
  [[nodiscard]] std::string_view why() const noexcept { return names_.why(); }
  // Throws that as a privacy_error; returns when there is nothing. net::connect calls it.
  void raise_why_no_names() const { names_.raise_why(); }
  // Forgets what the servers said, and closes the connections to them: for a machine that has gone
  // to another network. What is being asked is asked anew.
  void flush() noexcept { names_.start_anew(); }

  // --- what `plain` does --------------------------------------------------------------------

  [[nodiscard]] exec::executor& loop() noexcept { return plain_->loop(); }
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    return plain_->connect(to, stop);
  }
  listener_type listen(const io::ipv6_endpoint& at) { return plain_->listen(at); }
  socket_type bind(const io::ipv6_endpoint& at) { return plain_->bind(at); }
  [[nodiscard]] decltype(auto) entropy() noexcept { return plain_->entropy(); }
  bool poll() noexcept(noexcept(plain_->poll())) { return plain_->poll(); }
  void wait(time::instant deadline) noexcept(noexcept(plain_->wait(deadline))) {
    plain_->wait(deadline);
  }

  // The rest is there when `plain` has it.
  std::string_view hold_datagrams(socket_type& on, std::size_t bytes,
                                  std::span<char> room = {}) noexcept
    requires requires(Plain& below) { below.hold_datagrams(on, bytes, room); }
  {
    return plain_->hold_datagrams(on, bytes, room);
  }
  [[nodiscard]] decltype(auto) authorities()
    requires tls::knows_authorities<Plain>
  {
    return plain_->authorities();
  }
  [[nodiscard]] decltype(auto) wall_clock() noexcept
    requires tls::knows_time<Plain>
  {
    return plain_->wall_clock();
  }
  [[nodiscard]] auto crypto_features() const noexcept
    requires requires(const Plain& below) { below.crypto_features(); }
  {
    return plain_->crypto_features();
  }
  // Without no_name_server: whom the machine was told to ask does not matter here.
  [[nodiscard]] std::optional<net::connect_error> trouble() const noexcept
    requires requires(const Plain& below) { below.trouble(); }
  {
    return net::trouble_of(*plain_);
  }
  void tell(std::string_view line) noexcept
    requires requires(Plain& below) { below.tell(line); }
  {
    plain_->tell(line);
  }
  task<bool> ctrl_c(io::cancel_token stop = {})
    requires requires(Plain& below) { below.ctrl_c(stop); }
  {
    return plain_->ctrl_c(stop);
  }
  [[nodiscard]] decltype(auto) neighborhood(const net::link_choice& which = {})
    requires requires(Plain& below) { below.neighborhood(which); }
  {
    return plain_->neighborhood(which);
  }
  // A file with a secret (vtr/net/secret_file.hpp).
  [[nodiscard]] decltype(auto) read_secret(std::string_view path, std::span<std::byte> out)
    requires requires(Plain& below) { below.read_secret(path, out); }
  {
    return plain_->read_secret(path, out);
  }
  void write_secret(std::string_view path, std::span<const std::byte> bytes)
    requires requires(Plain& below) { below.write_secret(path, bytes); }
  {
    plain_->write_secret(path, bytes);
  }
  [[nodiscard]] decltype(auto) lock_secret(std::string_view path)
    requires requires(Plain& below) { below.lock_secret(path); }
  {
    return plain_->lock_secret(path);
  }
  // For net::run, where the program is given this one and not `plain`.
  void start()
    requires requires(Plain& below) { below.start(); }
  {
    plain_->start();
  }
  void leave() noexcept
    requires requires(Plain& below) { below.leave(); }
  {
    plain_->leave();
  }
  [[nodiscard]] bool has_left() const noexcept
    requires requires(const Plain& below) { below.has_left(); }
  {
    return plain_->has_left();
  }
  // For sync::mailbox and sync::workers.
  friend auto doorbell_for(over_tls& net)
    requires requires(Plain& below) { doorbell_for(below); }
  {
    return doorbell_for(*net.plain_);
  }

private:
  Plain* plain_;
  names_type names_;
};

} // namespace vtr::dns
