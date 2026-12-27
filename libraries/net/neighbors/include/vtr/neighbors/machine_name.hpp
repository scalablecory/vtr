// net::machine_name on a network: a name under .local by which the neighbors find this computer,
// and the services that the program offers there (decision 0261):
//
//   constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};
//
//   net::machine_name name(net, {.hostname = "coffee"}, page);
//   ... beside the program's work: name.run(stop)
//   const auto grinder = co_await name.find("grinder.local");
//
// It does not rename the computer: coffee.local is one more name by which it is found, for as
// long as the program runs.
//
// It is on every link with neighbors, whichever come and go. Where the system or another program
// uses the port of mDNS too, they share it, and the computer's own name stays the system's: a
// program that wants just that name leaves its addresses to the system, and offers its services
// under it. It asks whether the system answers for that name, and takes it when nobody has after
// seven seconds; `now()` says so meanwhile. The computer's name is looked at once, as run() begins.
// For a machine without an operating system, vtr/net_config/name_on_machine.hpp gives the same
// class for a net::machine.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/detail/finder.hpp>
#include <vtr/neighbors/name_state.hpp>
#include <vtr/neighbors/run_waits.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

template <class Source>
struct service_source;

// name_state, and on how many of its links the machine can be found.
struct network_name_state : name_state {
  std::uint8_t links = 0;         // with an address now
  std::uint8_t links_without = 0; // of these, where the machine does not have its name
  constexpr bool operator==(const network_name_state&) const noexcept = default;
};

// The members of the bare stack's machine_name are here too, and do the same but for this: a port
// that cannot be had is a trouble that now() tells, tried again every ten seconds, and nothing
// that is thrown; and no wait is for ever.
template <std::size_t Services, alloc::allocator Pages, class Network>
class machine_name
    : public state_waits<machine_name<Services, Pages, Network>, network_name_state> {
  static_assert(has_neighborhood<Network>,
                "this network has no neighborhood(): names under .local need its links "
                "(vtr/net/neighborhood.hpp); for a net::machine include "
                "vtr/net_config/name_on_machine.hpp");
  using waits = state_waits<machine_name, network_name_state>;
  using neighborhood_type = neighborhood_of<Network>;
  using socket_type = typename neighborhood_type::socket_type;

public:
  // After so long a link is tried again whose port or memory could not be had.
  static constexpr time::duration retry_after = time::seconds(10);
  // For so long names are tried before it is said that all are taken (RFC 6762 9, step 5). The
  // tries go on, one a second at the most (8.1).
  static constexpr time::duration all_taken_after = time::minutes(1);

  // `net` and the services' texts must outlive this; the services themselves and the host name
  // are copied. Nothing goes out before run().
  // Throws: `invalid_argument` with an mdns::text_error for a name, type or text that is not
  // allowed; `io_failure` when the network has no random numbers.
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(Network& net, const name_options& options, const S&... services)
      : machine_name(net, options, Pages{}, services...) {}
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(Network& net, const name_options& options, Pages pages, const S&... services)
      : waits(net.loop()), net_(&net), choice_(options.links), pages_(pages),
        services_{{services...}}, offered_(sizeof...(S)), own_(random::make_key(net.entropy())) {
    check_host_and_services(options.hostname, offered());
    std::memcpy(hostname_, options.hostname, std::strlen(options.hostname));
    if constexpr (Services > 0) {
      // A probe that no packet holds could not be sent (RFC 6762 17).
      dns::name whole;
      char text[sizeof hostname_ + 6];
      std::memcpy(text, hostname_, sizeof hostname_);
      std::memcpy(text + std::strlen(hostname_), ".local", 7);
      const bool named = whole.assign(text);
      constexpr std::size_t headers = 40 + 8; // IPv6's and UDP's
      if (!named || responder_type::message_size(whole, offered()) > mtu - headers)
        vtr::raise<vtr::invalid_argument>(mdns::text_error::too_long);
    }
  }

  // On each link: asks the others whether one has the name, says that this computer has it, and
  // answers for it until `stop`; then says goodbye. When another has the name on one of them it
  // becomes "coffee-2" on all. May run again after it has ended, one at a time.
  // Throws nothing of what goes wrong with the network: now() tells it, and it is tried again.
  task<void> run(io::cancel_token stop) {
    const typename waits::running until_the_end(*this);
    while (!stop.requested()) {
      try {
        auto around = net_->neighborhood(choice_);
        computers_ = around.called();
        no_links_ = mdns::trouble::no_address;
        co_await exec::with_scope(
            stop, [&](exec::open_scope& scope) { return keep_links(around, scope); });
      } catch (const vtr::out_of_space&) {
        no_links_ = mdns::trouble::no_buffer;
      } catch (const std::bad_alloc&) {
        no_links_ = mdns::trouble::no_buffer;
      } catch (const vtr::failure&) {
        no_links_ = mdns::trouble::not_allowed;
      }
      if (stop.requested())
        break;
      wake_all(this->changed());
      (void)co_await this->loop().sleep_for(retry_after, stop);
    }
  }

  // The name that the others see, "coffee" or "coffee-2", without ".local"; null while there
  // is none. The text lies in this object: a later name(), now() or wait_for_name() can change it.
  [[nodiscard]] const char* name() const noexcept {
    for (const place& at : places_)
      if (at.work != nullptr && at.work->has_name())
        return shown(0, at.work->responder.hostname());
    return nullptr;
  }
  // The name, and what stands in its way. With several links the trouble is that of the link
  // that is nearest to a name.
  [[nodiscard]] network_name_state now() const noexcept {
    network_name_state state;
    if (!this->is_running())
      return state;
    if (const char* const mine = name())
      std::memcpy(state.name, mine, std::strlen(mine));
    state.trouble = no_links_;
    for (const place& at : places_) {
      if (at.number == 0)
        continue;
      const mdns::trouble here = at.work != nullptr ? at.work->trouble() : at.why;
      if (state.links++ == 0 || rank(here) < rank(state.trouble))
        state.trouble = here;
      if (at.work == nullptr || !at.work->has_name())
        ++state.links_without;
    }
    if (state.trouble == mdns::trouble::taken && taken_since_ &&
        this->loop().now() - *taken_since_ >= all_taken_after)
      state.trouble = mdns::trouble::all_taken;
    return state;
  }

  // Until the computer has its name on one link, and gives it as name() does. `timed_out` after
  // `limit`, `canceled` when `stop` is, or when run() has ended. Awaited at once. Throws:
  // `out_of_space` when there is no memory for the wait.
  auto wait_for_name(time::duration limit, io::cancel_token stop = {}) {
    return io::within(this->loop(), limit, stop,
                      [this](io::cancel_token either) { return until_named(either); });
  }
  auto wait_for_name(io::cancel_token stop = {}) { return wait_for_name(name_limit, stop); }

  // The address of a neighbor, "grinder.local", or of this computer by its own name, from who
  // answers first on any link; `timed_out` after `limit`. An IPv4 one if it has one; a link-local
  // one, with its link, for a machine without another. It needs no run(). Awaited at once.
  // Throws: `invalid_argument` for what is no name under .local, `out_of_space` when there is no
  // memory for the wait, `io_failure` (neighborhood_error::not_allowed) when the system shows the
  // program no links.
  [[nodiscard]] auto find(const char* name, time::duration limit, io::cancel_token stop = {}) {
    return io::within(this->loop(), limit, stop,
                      [this, wanted = name_under_local(name)](io::cancel_token either) {
                        return detail::find_neighbor(*net_, choice_, pages_, wanted, either);
                      });
  }
  [[nodiscard]] auto find(const char* name, io::cancel_token stop = {}) {
    return find(name, find_limit, stop);
  }

  // The name of the service at `index`, in the order given: "Coffee machine (2)" when another
  // machine has "Coffee machine". Null for an index without one, and while it is on no link. In
  // this object, as name() is.
  [[nodiscard]] const char* service_name(std::size_t index) const noexcept
    requires(Services > 0)
  {
    for (const place& at : places_)
      if (at.work != nullptr) {
        const char* const now = at.work->responder.instance_name(index);
        return now != nullptr ? shown(1 + index, now) : nullptr;
      }
    return nullptr;
  }

private:
  template <class>
  friend struct service_source; // service_browser.hpp: one that is made of this name

  struct link_work;
  // A link that there is, or whose work has not ended yet.
  struct place {
    unsigned number = 0;                         // the link's; 0: the place is free
    link_work* work = nullptr;                   // in the frame of on_link(), while that runs
    mdns::trouble why = mdns::trouble::checking; // there is none
    time::instant again{};                       // when it is tried next
  };

  // What the responder of a link tells and asks.
  struct observer {
    link_work* work;
    void state_changed(mdns::state now, const char*) noexcept {
      if (now != mdns::state::probing)
        work->conflicts_seen = work->responder.stats().conflicts;
      if (work->has_name())
        work->names->taken_since_.reset();
      wake_all(work->names->changed());
    }
    mdns::echo echo_of(std::span<const std::byte> message, const io::ipv6_endpoint& from) noexcept {
      machine_name& all = *work->names;
      return from.port() == mdns::port && all.is_own(from.address())
                 ? all.own_.heard(message, work->index(), all.loop().now())
                 : mdns::echo::no;
    }
    void sent(std::span<const std::byte> message) noexcept {
      work->sending();
      machine_name& all = *work->names;
      all.own_.sent(message, work->index(), all.loop().now());
    }
    bool is_own(const io::ipv6_address& address) noexcept { return work->names->is_own(address); }
    bool is_computers(const char* hostname) noexcept {
      return work->names->computers_.is(hostname);
    }
    void look_for_sleep() noexcept { work->names->look_for_sleep(*work->around); }
    unsigned agree(std::size_t which, unsigned renames) noexcept {
      return work->names->agree(which, renames);
    }
  };
  using responder_type =
      mdns::responder<socket_type, exec::executor, observer, alloc::default_pool, Services>;

  // A link while the name is on it.
  struct link_work {
    link_work(machine_name& of, place& at, const link_info& here, neighborhood_type& all,
              io::cancel_token stop)
        : names(&of), where(&at), around(&all), link(here), stopped(stop),
          socket(all.join(here.number)), pool(2048, of.pages_),
          responder(socket, of.loop(), pool, &four, mdns::ipv6_options{&six, &reaches}, this,
                    {.seed = random::make_key(of.net_->entropy()),
                     .hostname = of.hostname_,
                     .mtu = mtu,
                     .on_link = &reaches_four,
                     .address_poll = time::duration::zero()},
                    observer{this}) {
      if constexpr (Services > 0)
        (void)responder.set_services(of.offered()); // the constructor has tried them
      at.work = this;
    }
    link_work(const link_work&) = delete;
    link_work& operator=(const link_work&) = delete;
    ~link_work() { where->work = nullptr; }

    [[nodiscard]] unsigned index() const noexcept {
      return static_cast<unsigned>(where - names->places_.data());
    }
    [[nodiscard]] bool has_name() const noexcept {
      const mdns::state now = responder.current();
      return (now == mdns::state::announcing || now == mdns::state::serving) &&
             !responder.awaits_holder();
    }
    [[nodiscard]] mdns::trouble trouble() const noexcept {
      using enum mdns::trouble;
      const mdns::trouble why =
          judge_name(responder.current(), responder.stats().conflicts != conflicts_seen, last);
      return responder.awaits_holder() && (why == none || why == checking) ? own_name : why;
    }
    // A message goes out. The one before it has been counted, if it failed.
    void sending() noexcept {
      const std::uint64_t failures = responder.stats().send_failures;
      last = failures != failures_seen ? unsent::refused : unsent::no;
      failures_seen = failures;
      if (!has_name())
        wake_all(names->changed());
    }
    // The link has other addresses, or was away: then the name is asked for again before it is
    // told (RFC 6762 10.2).
    void now_is(const link_info& here) noexcept {
      const bool away = here.returns != link.returns;
      const bool changed = here != link;
      link = here;
      if (away)
        responder.link_changed(true);
      else if (changed)
        responder.address_changed();
    }
    // The link has gone. Without an address no goodbye is sent, for nobody would hear it.
    void leave() noexcept {
      leaving = true;
      link = {};
      stopped.source().request_cancel();
    }

    static io::ipv4_address four(void* work) noexcept {
      return static_cast<const link_work*>(work)->link.ipv4;
    }
    static std::size_t six(void* work, std::span<io::ipv6_address> out) noexcept {
      const link_info& here = static_cast<const link_work*>(work)->link;
      const std::size_t count = std::min<std::size_t>(out.size(), here.ipv6_count);
      std::copy_n(here.ipv6.begin(), count, out.begin());
      return count;
    }
    static bool reaches(void* work, const io::ipv6_address& address) noexcept {
      return static_cast<const link_work*>(work)->link.reaches(address);
    }
    static bool reaches_four(void* work, io::ipv4_address address) noexcept {
      return reaches(work, io::ipv6_address::mapped(address));
    }

    machine_name* names;
    place* where;
    neighborhood_type* around;
    link_info link;
    io::linked_cancel_source stopped;
    bool leaving = false;
    std::uint64_t failures_seen = 0;  // the responder's count at its last message
    std::uint64_t conflicts_seen = 0; // and when the name was last its own
    unsent last = unsent::no;
    socket_type socket;
    paged_buffer_pool<Pages> pool;
    responder_type responder;
  };

  // The name on one link, until `stop` or until the link goes.
  task<void> on_link(place& at, link_info link, neighborhood_type& around, io::cancel_token stop) {
    using enum mdns::trouble;
    at.why = not_sent;
    try {
      link_work work(*this, at, link, around, stop);
      co_await work.responder.run(work.stopped.token());
      if (work.responder.stats().no_buffer != 0)
        at.why = no_buffer;
      if (work.leaving)
        at.number = 0;
    } catch (const vtr::state_conflict& e) {
      if (e.is(vtr::errc::not_found))
        at.number = 0; // it went meanwhile
      at.why = port_taken;
    } catch (const vtr::out_of_space&) {
      at.why = no_buffer;
    } catch (const std::bad_alloc&) {
      at.why = no_buffer;
    } catch (const vtr::io_failure& e) {
      at.why = e.is(neighborhood_error::not_allowed) ? not_allowed : not_sent;
    } catch (const vtr::failure&) {
      at.why = not_sent;
    }
    if (stop.requested()) // the end of run(): the next one begins at once
      at.number = 0;
    at.again = this->loop().now() + retry_after;
    if (wake_ != nullptr)
      wake_->request_cancel();
    wake_all(this->changed());
  }

  // Follows the links: starts the name on each that comes, and ends it on each that goes.
  task<void> keep_links(neighborhood_type& around, exec::open_scope& scope) {
    const places_end at_end{this};
    sleeps_ = around.sleeps();
    while (!scope.token().requested()) {
      io::linked_cancel_source woken(scope.token());
      wake_ = &woken.source(); // before: what fails at once is tried again too
      const time::instant again = match_links(around, scope);
      look_for_sleep(around); // before the wait, which tells of a later one alone
      wake_all(this->changed());
      std::optional<exec::executor::deadline> timer;
      if (again != time::instant::max())
        timer.emplace(this->loop(), woken.source(), again);
      (void)co_await around.changed(woken.token());
      wake_ = nullptr;
    }
  }
  // While the computer slept another may have taken the name: it is asked for again on each link
  // before anything is said there (RFC 6762 8).
  void look_for_sleep(neighborhood_type& around) noexcept {
    const std::uint32_t sleeps = around.sleeps();
    if (std::exchange(sleeps_, sleeps) == sleeps)
      return;
    for (const place& at : places_)
      if (at.work != nullptr)
        at.work->responder.link_changed(true);
  }
  // However keep_links ends: nothing waits. The places empty as their work ends.
  struct places_end {
    machine_name* names;
    ~places_end() { names->wake_ = nullptr; }
  };

  // Brings the places in line with the links that there are now. When to look again, without a
  // change: for a link that could not be used.
  time::instant match_links(neighborhood_type& around, exec::open_scope& scope) {
    std::array<link_info, max_links> links{};
    const std::size_t count = std::min(around.links(links), links.size());
    const std::span<const link_info> there(links.data(), count);
    for (place& at : places_) {
      if (at.number == 0 || std::ranges::contains(there, at.number, &link_info::number))
        continue;
      if (at.work != nullptr)
        at.work->leave();
      else
        at = {};
    }
    time::instant next = time::instant::max();
    const time::instant now = this->loop().now();
    for (const link_info& link : there) {
      auto at = std::ranges::find(places_, link.number, &place::number);
      if (at == places_.end()) {
        at = std::ranges::find_if(
            places_, [](const place& each) { return each.number == 0 && each.work == nullptr; });
        if (at == places_.end())
          break; // the end of the work on one that went wakes us
        *at = {.number = link.number};
      }
      if (at->work != nullptr) {
        if (!at->work->leaving) // else its end wakes us, and it starts anew
          at->work->now_is(link);
        continue;
      }
      if (at->again <= now)
        start(*at, link, around, scope);
      if (at->work == nullptr && at->number != 0)
        next = std::min(next, at->again);
    }
    return next;
  }
  void start(place& at, const link_info& link, neighborhood_type& around, exec::open_scope& scope) {
    try {
      scope.start(on_link(at, link, around, scope.token()));
    } catch (const vtr::out_of_space&) {
      no_memory_for(at);
    } catch (const std::bad_alloc&) {
      no_memory_for(at);
    }
  }
  void no_memory_for(place& at) noexcept {
    at.why = mdns::trouble::no_buffer;
    at.again = this->loop().now() + retry_after;
  }

  task<io::outcome<const char*>> until_named(io::cancel_token stop) {
    const typename waits::run_mark before = this->mark();
    while (true) {
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      if (const char* const mine = name())
        co_return mine;
      if (this->ended_since(before))
        co_return std::unexpected(io::error::canceled);
      (void)co_await this->changed().wait(stop);
    }
  }

  // Whether this computer has the address, on any link: two links may be one cable (14).
  [[nodiscard]] bool is_own(const io::ipv6_address& address) const noexcept {
    return std::ranges::any_of(
        places_, [&](const place& at) { return at.work != nullptr && at.work->link.has(address); });
  }
  // The host's name (0) and the services' are the same on all links: the last that any of them
  // had to take.
  unsigned agree(std::size_t which, unsigned renames) noexcept {
    if (renames > renames_[which]) {
      renames_[which] = renames;
      if (which == 0 && !taken_since_)
        taken_since_ = this->loop().now();
      for (const place& at : places_)
        if (at.work != nullptr)
          at.work->responder.address_changed();
      wake_all(this->changed());
    }
    return renames_[which];
  }

  static constexpr std::uint16_t mtu = 1500; // Ethernet's, and wireless takes as much
  [[nodiscard]] std::span<const mdns::service> offered() const noexcept {
    return std::span<const mdns::service>(services_).first(offered_);
  }
  // How far a link with this trouble is from a name.
  [[nodiscard]] static constexpr unsigned rank(mdns::trouble why) noexcept {
    using enum mdns::trouble;
    constexpr std::array nearest_first = {none,      not_sent,   taken,       checking,  own_name,
                                          no_buffer, port_taken, not_allowed, no_address};
    return static_cast<unsigned>(std::ranges::find(nearest_first, why) - nearest_first.begin());
  }

  // A text of a link's work, which goes with the link, in a place that does not.
  const char* shown(std::size_t which, const char* text) const noexcept {
    std::array<char, 64>& here = shown_[which];
    std::memcpy(here.data(), text, std::strlen(text) + 1); // one label: 63 bytes at most
    return here.data();
  }

  Network* net_;
  link_choice choice_;
  [[no_unique_address]] Pages pages_;
  char hostname_[mdns::max_hostname + 1]{};
  own_name computers_; // the computer's own, as run() saw it
  [[no_unique_address]] std::array<mdns::service, Services> services_;
  std::size_t offered_;
  std::array<unsigned, 1 + Services> renames_{};       // the host's, then each service's
  std::optional<time::instant> taken_since_;           // no name since another had the first one
  mdns::trouble no_links_ = mdns::trouble::no_address; // what is said while there is none
  io::cancel_source* wake_ = nullptr;                  // the wait of keep_links
  std::uint32_t sleeps_ = 0;                           // the neighborhood's at the last look
  std::array<place, max_links> places_{};
  mdns::own_messages own_;
  // What name() (0) and service_name() gave last.
  mutable std::array<std::array<char, 64>, 1 + Services> shown_{};
};
template <class Network, class... S>
machine_name(Network&, const name_options&, const S&...)
    -> machine_name<sizeof...(S), alloc::pages, Network>;

} // namespace vtr::net
