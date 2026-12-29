// What the system_resolvers of dns-linux and dns-windows have in common, beyond
// machine_resolver: a hosts file, short names, and a machine without IPv6. A base for these
// two.
//
// A name is looked for in this order, and the first that knows it ends the lookup:
//
//   1. the text itself, if it is an address; `localhost`; the hosts file (hosts.hpp);
//   2. for a short name, which is one without a dot, the same name with each suffix of the
//      machine's search list (search_list.hpp), in the hosts file and then at the servers;
//   3. the name as it was written, at the servers.
//
// The system's settings may call more names short, and may put 3 before 2 (search_order).
//
// Only "there is no such name" leads on to the next suffix. A name that is there without an
// address of the kind asked for ends the search, so that the IPv4 and the IPv6 address of
// `printer` are never those of two machines. So does a failure: with a server that is silent,
// `printer` would else be another domain's printer for as long.
//
// A name under .local is asked for on the local network and of no server (RFC 6762 22.1), with
// one exception: a name under a suffix of the machine's own list, as db.shop.svc.cluster.local
// under `cluster.local`, whether written whole or completed (search_list::has_domain_of).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/either_family.hpp>
#include <vtr/dns/files_error.hpp>
#include <vtr/dns/followed_hosts.hpp>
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

// Who derives from it has, for this one, `look_again()`, which sees whether the system's
// settings are new, and calls begin_hosts for a new hosts file, set_servers and set_search.
// `File` is an open hosts file (followed_hosts.hpp). `Timers` has a `yield()`, as
// exec::executor does: it is awaited between two steps of a long hosts file.
template <class Six, class Four, class SixStreams, class FourStreams, io::timer_service Timers,
          class File>
class searching_resolver
    : public machine_resolver<either_family_sockets<Six, Four>,
                              either_family_streams<SixStreams, FourStreams>, Timers> {
  using sockets_type = either_family_sockets<Six, Four>;
  using streams_type = either_family_streams<SixStreams, FourStreams>;
  using base = machine_resolver<sockets_type, streams_type, Timers>;

public:
  // The suffixes that a short name is completed with, in their order.
  [[nodiscard]] const search_list& search() const noexcept { return search_; }
  [[nodiscard]] const system_files_stats& files_stats() const noexcept { return files_stats_; }

  // What this machine knows of `host` by itself (`localhost`, its hosts file), for who asks other
  // servers than the machine's; null when a server would be asked. A short name is not completed.
  // It does not wait: a hosts file that is new is read here to its end, 2 ms for one of 4 MB.
  // Throws: std::bad_alloc, as `resolve`.
  template <class Self>
  [[nodiscard]] std::optional<result> known_here(this Self& self, const host_text& host,
                                                 std::uint16_t type) {
    self.look_again();
    while (self.hosts_.loading() && self.load_on()) {
    }
    return self.searching_resolver::known_without_servers(host, type);
  }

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

  // The hosts file, read now to its end. Throws as followed_hosts::take does.
  void take_hosts(File from) { hosts_.take(std::move(from), this->secret_for(hosts_purpose)); }
  // The hosts file, read by the lookups that wait for it. Without memory to begin it is counted
  // as a file that cannot be read, and the old names stay.
  void begin_hosts(File from) noexcept {
    try {
      hosts_.begin(std::move(from), this->secret_for(hosts_purpose));
    } catch (const std::bad_alloc&) {
      ++files_stats_.failed;
    }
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
  void set_search(const auto& suffixes, std::uint8_t ndots = 1) noexcept {
    search_.set(suffixes, ndots);
  }

  // The lookup, for `self.look_up`.
  template <class Self>
  static vtr::task<system_result> search_for(Self& self, host_text host, std::uint16_t type,
                                             io::cancel_token stop) {
    const typename base::counted under_way(self);
    self.look_again();
    // A new hosts file is waited for. A short one is there after one step.
    for (loading_turn turn(self); self.hosts_.loading();) {
      if (turn.is_mine()) {
        if (!self.load_on() || !self.hosts_.loading())
          break;
      }
      if (stop.requested()) {
        result given_up;
        given_up.type = type;
        given_up.code = status::canceled;
        co_return system_result(given_up, host);
      }
      co_await self.timers().yield();
    }
    if (const auto here = self.known_without_servers(host, type))
      co_return system_result(*here, host);
    const search_order order = self.search_.order(host.view());
    system_result said; // the last "no such name": the first round or the last one sets it
    // The list may be another one after an answer was waited for: it goes on with that one.
    for (std::size_t i = 0;; ++i) {
      const bool last = order == search_order::as_written || i >= self.search_.size();
      const bool written = order == search_order::written_first ? i == 0 : last;
      const std::size_t suffix = order == search_order::written_first ? i - 1 : i;
      const host_text wanted = written ? host : self.search_.complete(host.view(), suffix);
      if (written || wanted.c_str()) { // not too long with this suffix
        result found;
        // The name as written too: with another list it may be one that no server is to hear of.
        const auto here =
            i == 0 && written ? std::nullopt : self.known_without_servers(wanted, type);
        if (here)
          found = *here;
        else
          found = co_await self.ask(wanted, type, stop);
        if (found.code == status::no_such_name)
          said = system_result(found, wanted);
        else if (written || found.code != status::local_name)
          co_return system_result(found, wanted);
      }
      if (last)
        co_return said;
    }
  }

  system_files_stats files_stats_; // counted by who derives from it, and by load_on
  followed_hosts<File> hosts_;

private:
  static constexpr std::uint64_t hosts_purpose = 0x686f737473; // "hosts": this key's own

  // The answer that no server is asked for, if there is one, with the list as it is now.
  [[nodiscard]] std::optional<result> known_without_servers(const host_text& host,
                                                            std::uint16_t type) const noexcept {
    auto here = this->known(host, type, hosts_);
    if (here && here->code == status::local_name && search_.has_domain_of(host.view()))
      here.reset();
    return here;
  }

  // Which of the lookups that wait for a new hosts file does the steps: one alone, so that many
  // do not make a turn of the executor long. When it ends early, another goes on.
  class loading_turn {
  public:
    explicit loading_turn(searching_resolver& of) noexcept : taken_(of.loading_taken_) {}
    loading_turn(const loading_turn&) = delete;
    loading_turn& operator=(const loading_turn&) = delete;
    ~loading_turn() {
      if (mine_)
        taken_ = false;
    }
    bool is_mine() noexcept {
      if (!mine_ && !taken_)
        taken_ = mine_ = true;
      return mine_;
    }

  private:
    bool& taken_;
    bool mine_ = false;
  };

  // One step of the new hosts file. One that cannot be read, or that there is no memory for, is
  // counted, and the old names stay: a lookup does not fail for it. False when there is no
  // memory for the table: the text is there, and this lookup is to search it whole.
  bool load_on() noexcept {
    try {
      const hosts_step how = hosts_.step();
      if (how == hosts_step::read)
        ++files_stats_.read;
      return how != hosts_step::no_memory;
    } catch (const failure&) { // counted below
    } catch (const std::bad_alloc&) {
    }
    hosts_.give_up();
    ++files_stats_.failed;
    return true;
  }

  bool loading_taken_ = false; // by a loading_turn
  search_list search_;
};

} // namespace vtr::dns
