// What the system_resolvers of dns-linux and dns-windows have in common, beyond
// machine_resolver: a hosts file, short names, and a machine without IPv6. A base for these
// two.
//
// A name is looked for in this order, and the first that knows it ends the lookup:
//
//   1. the text itself, if it is an address; `localhost`; the hosts file (hosts.hpp);
//   2. for a name without a dot, the same name with each suffix of the machine's search list
//      (search_list.hpp), in the hosts file and then at the servers;
//   3. the name as it was written, at the servers.
//
// Only "there is no such name" leads on to the next suffix. A name that is there without an
// address of the kind asked for ends the search, so that the IPv4 and the IPv6 address of
// `printer` are never those of two machines. So does a failure: with a server that is silent,
// `printer` would else be another domain's printer for as long.
//
// A name under .local is asked for on the local network and of no server (RFC 6762 22.1),
// unless it is in the machine's own domain: whoever set the search list to corp.local has
// servers that know it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/either_family.hpp>
#include <vtr/dns/files_error.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/machine_resolver.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/search_list.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::dns {

// What a system_resolver found, and of which name. It is a dns::result, and copied into one it
// loses the name and nothing else.
struct system_result : result {
  system_result() noexcept = default;
  system_result(const result& found, const host_text& name) noexcept
      : result(found), asked_(name) {}

  // The whole name that this is the answer of, as printer.office.example for `printer`, without
  // a dot at its end. When there is no such name, or it is a failure, the last one that was
  // looked for; empty when the text was no name. The object owns the text.
  [[nodiscard]] std::string_view full_name() const noexcept {
    return detail::without_root(asked_.view());
  }

private:
  host_text asked_;
};

// What a system_resolver saw of the system's settings, all of them together: its files, and on
// Windows what the system says of its network.
struct system_files_stats {
  std::uint64_t read = 0;   // times that they were read or asked for, the first times too
  std::uint64_t failed = 0; // times that it failed later: the old answers stay
};

// Who derives from it has, for this one, `look_again()`, which reads the system's settings if
// they are new, and `hosts_text()`, the hosts file's text, and calls set_servers and set_search.
template <class Six, class Four, class SixStreams, class FourStreams, io::timer_service Timers>
class searching_resolver
    : public machine_resolver<either_family_sockets<Six, Four>,
                              either_family_streams<SixStreams, FourStreams>, Timers> {
  using sockets_type = either_family_sockets<Six, Four>;
  using streams_type = either_family_streams<SixStreams, FourStreams>;
  using base = machine_resolver<sockets_type, streams_type, Timers>;

public:
  // The suffixes that a name without a dot is completed with, in their order.
  [[nodiscard]] const search_list& search() const noexcept { return search_; }
  [[nodiscard]] const system_files_stats& files_stats() const noexcept { return files_stats_; }

protected:
  // Throws: io_failure (files_error::no_chance).
  template <random::entropy_source Chance>
  static random::key key_from(Chance& chance) {
    random::key made{0, 0};
    if (!random::make_key(chance, made))
      raise<io_failure>(files_error::no_chance);
    return made;
  }

  // Throws: what stands in the way of a socket of either family, by its code.
  searching_resolver(Timers& timers, sockets_type sockets, streams_type streams,
                     const random::key& seed)
      : base(timers, std::move(sockets), std::move(streams), seed, 4096) {
    if (const auto failure = this->sockets().failure())
      io::raise_failure(*failure);
  }

  // The name servers, IPv4 ones mapped. One that this machine cannot reach, an IPv6 one without
  // IPv6, is left out, and so are those past the third.
  void set_servers(std::span<const io::ipv6_address> addresses) noexcept {
    typename base::server_list now{};
    std::size_t count = 0;
    for (const io::ipv6_address& each : addresses)
      if (const io::ipv6_endpoint server{each, server_port};
          count < now.size() && this->sockets().reaches(server))
        now[count++] = server;
    this->take_servers(std::span<const io::ipv6_endpoint>(now).first(count));
  }
  void set_search(std::span<const std::string_view> suffixes) noexcept { search_.set(suffixes); }

  // The lookup, for `self.look_up`.
  template <class Self>
  static vtr::task<system_result> search_for(Self& self, host_text host, std::uint16_t type,
                                             io::cancel_token stop) {
    const typename base::counted under_way(self);
    self.look_again();
    if (const auto here = self.known_or_own(host, type, self.hosts_text()))
      co_return system_result(*here, host);
    const bool complete = search_list::completes(host.view());
    // The list may be another one after an answer was waited for: it goes on with that one.
    for (std::size_t i = 0;; ++i) {
      const bool last = !complete || i >= self.search_.size();
      const host_text wanted = last ? host : self.search_.complete(host.view(), i);
      if (!wanted.c_str() && !last)
        continue; // too long with this suffix
      result found;
      const auto here = last ? std::nullopt : self.known_or_own(wanted, type, self.hosts_text());
      if (here)
        found = *here;
      else
        found = co_await self.ask(wanted, type, stop);
      if (last || found.code != status::no_such_name)
        co_return system_result(found, wanted);
    }
  }

  system_files_stats files_stats_; // counted by who derives from it

private:
  // `known`, but for a name of the machine's own domain under .local, which a server is asked
  // for.
  [[nodiscard]] std::optional<result> known_or_own(const host_text& host, std::uint16_t type,
                                                   std::string_view hosts) const noexcept {
    auto here = this->known(host, type, hosts);
    if (here && here->code == status::local_name && search_.covers(host.view()))
      here.reset();
    return here;
  }

  search_list search_;
};

} // namespace vtr::dns
