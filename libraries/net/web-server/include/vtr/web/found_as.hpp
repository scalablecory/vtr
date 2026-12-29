// A name under .local for a web server (decision 0261), so that others at home need no address:
//
//   web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"});
//
// It prints "serving on http://lamp.local:8080/" once the name is its own, and programs that list
// the web servers around show "lamp". The name is there as long as the server is. It does not
// rename the computer, which goes on having its own.
//
// When another computer is called lamp, the server is lamp-2.local, and says so. When it can have
// no name, it says why, and at which address it is found, and goes on serving and trying: a name
// never ends a server. What it cannot see is a guest network that keeps its devices apart, and a
// firewall.
//
// A server that has a name of its own refuses requests for a website's (421): a website can point
// its name here to read and use the server (DNS rebinding). It answers to addresses, `localhost`,
// names under .local, .lan, .home.arpa and .internal, names without a dot, and those in
// web::called. One that people reach by another name, as `lamp.fritz.box`, is told it there: the
// server says so in a line when somebody comes by one, whom it leads to an address that works.
//
// With web::https the certificate is for this name too, and for lamp-2.local to lamp-9.local. After
// that it has no such name, and the line says that browsers warn.
//
// It takes what vtr/neighbors/machine_name.hpp describes, and any network that has that: Linux,
// Windows, the made-up one of a test, and a net::machine with vtr/net_config/name_on_machine.hpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/own_text.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/serve.hpp>

namespace vtr::web {

namespace detail {
template <class Network>
class server_name;
template <class Network>
class server_name_of_all;
} // namespace detail

// The option. The name is 1 to 50 letters, digits and hyphens; with ".local" at its end it is the
// same one. `links`: where the server is to be found, the computer's cables and antennas if
// nothing is said. The name is copied, into a block of the default pool. Throws: out_of_space.
struct found_as {
  using serve_option = void;
  template <class Network>
  using name_on =
      std::conditional_t<detail::has_cores<Network>, detail::server_name_of_all<Network>,
                         detail::server_name<Network>>;

  explicit found_as(std::string_view name, net::link_choice where = {});

  // "lamp.local"
  [[nodiscard]] std::string_view whole() const noexcept { return text.view(); }

  detail::own_text text;
  net::link_choice links;
};

namespace detail {

// The requests for a name that a website can have. Who sent one is a person as often as not, who
// typed what a router calls this machine: the answer is a page with a link to an address that
// works, and a line for the program's user says how to allow the name.
struct foreign_names : host_check {
  using tell_line = void (*)(void* server, std::string_view line) noexcept;
  // Between two of these lines, so that who sends many does not fill a log.
  static constexpr time::duration between_lines = time::seconds(60);

  explicit foreign_names(exec::executor& loop) noexcept;
  foreign_names(const foreign_names&) = delete;
  foreign_names& operator=(const foreign_names&) = delete;

  // Where the page leads from now on: to `name` ("lamp-2"), without one to `host`, and without
  // either nowhere.
  void lead_to(const place_served& at, std::string_view name,
               const std::optional<io::ipv6_address>& host) noexcept;

  // The page as it is, and another core's in its place.
  [[nodiscard]] const line& page() const noexcept { return page_; }
  void show(const line& page) noexcept {
    page_ = page;
    no_.text = page_.view();
  }

  void* server = nullptr; // whose `tell` it is
  tell_line tell = nullptr;

private:
  static const refusal* look_at(host_check& self, std::string_view host) noexcept;

  exec::executor* loop_;
  time::instant quiet_until_{};
  line page_;
  refusal no_; // over `page_`
};

// The names that the certificate of a server with web::https is for: "lamp.local", which was
// asked for, and those that it may get when others are called lamp, "lamp-2.local" to
// "lamp-9.local". They lie in this object.
struct local_names {
  static constexpr std::size_t count = last_certified_number;

  explicit local_names(std::string_view whole) noexcept; // of a found_as, which outlives this
  local_names(const local_names&) = delete;
  local_names& operator=(const local_names&) = delete;

  std::array<std::string_view, count> all;

private:
  char texts_[count - 1][mdns::max_hostname + 1 + 8]; // "-2.local" is 8
};

// "serving on http://lamp.local:8080/porch", without the port that the scheme has anyway, and with
// "(another machine is called lamp)" when `name` is not the one that was asked for. With https it
// says there, too, when the certificate is not for `name`.
line name_line(const place_served& at, std::string_view whole, std::string_view name) noexcept;
// "no name lamp.local: another program ... Open http://192.0.2.7:8080/porch", or "lamp.local waits
// for a network".
line no_name_line(const place_served& at, std::string_view whole, mdns::trouble why,
                  const std::optional<io::ipv6_address>& host) noexcept;
line no_name_line(const place_served& at, std::string_view whole, const char* why,
                  const std::optional<io::ipv6_address>& host) noexcept;

// Where this machine is reached by an address: that of its first link, IPv4 if some link has one.
template <class Network>
std::optional<io::ipv6_address> address_of(Network& net, const net::link_choice& which) {
  if constexpr (requires { net.own_address(); }) {
    return net.own_address();
  } else {
    auto around = net.neighborhood(which);
    std::array<net::link_info, net::max_links> links;
    const std::size_t count = std::min(around.links(links), links.size());
    for (std::size_t i = 0; i < count; ++i)
      if (!links[i].ipv4.is_any())
        return io::ipv6_address::mapped(links[i].ipv4);
    // A link-local address is of no use in a browser.
    for (std::size_t i = 0; i < count; ++i)
      for (std::size_t j = 0; j < links[i].ipv6_count; ++j)
        if (!links[i].ipv6[j].is_link_local())
          return links[i].ipv6[j];
    return {};
  }
}

// The name of one server, while it serves.
template <class Network>
class server_name {
  using name_type =
      decltype(net::machine_name(std::declval<Network&>(), std::declval<const net::name_options&>(),
                                 std::declval<const mdns::service&>()));

public:
  // After so long without a name it is told why, unless that has changed by then.
  static constexpr time::duration told_after = time::seconds(2);
  // Between two lines, so that who takes one name after another does not fill a log.
  static constexpr time::duration between_lines = time::seconds(5);

  // The option outlives it. Throws: as net::machine_name's constructor, but not for a port that is
  // taken.
  server_name(Network& net, const found_as& option, const place_served& at)
      : net_(&net), option_(&option), at_(at), hostname_(option.whole()), foreign_(net.loop()) {
    (void)make();
  }

  using certified = local_names;
  // For serving::hosts. `tell` takes the lines about them, with `server`.
  host_check& hosts(void* server, foreign_names::tell_line tell) noexcept {
    foreign_.server = server;
    foreign_.tell = tell;
    return foreign_;
  }
  [[nodiscard]] const line& page() const noexcept { return foreign_.page(); }
  // The name that others find it by now, as "lamp-2". Empty while there is none.
  [[nodiscard]] line name_now() const noexcept {
    line out;
    if (name_)
      out << name_->now().name;
    return out;
  }

  // Has the name until `stop`, and says goodbye. `tell` takes a line for the program's user.
  template <class Tell>
  task<void> run(io::cancel_token stop, Tell tell) {
    bool told = false;
    foreign_.lead_to(at_, {}, address()); // until the name is there
    while (!stop.requested()) {
      const char* why = nullptr;
      try {
        if (name_ || make())
          co_await name_->run(stop);
        else
          why = "this program has UDP port 5353 open itself";
      } catch (const vtr::failure& e) {
        why = e.what(); // a static text
      } catch (const std::bad_alloc&) {
        why = "there is no memory for it";
      }
      if (why != nullptr && !std::exchange(told, true)) {
        const auto host = address();
        foreign_.lead_to(at_, {}, host);
        tell(no_name_line(at_, option_->whole(), why, host).view());
      }
      (void)co_await net_->loop().sleep_for(time::seconds(10), stop);
    }
  }

  // Tells the name, each time that it is another one, and why there is none.
  template <class Tell>
  task<void> tell_changes(io::cancel_token stop, Tell tell) {
    state_type told{}; // not now(): what is wrong already is news
    while (!stop.requested()) {
      if (!name_) { // run() says why, and makes it later
        (void)co_await net_->loop().sleep_for(time::seconds(1), stop);
        continue;
      }
      const auto state = name_->now();
      if (!is_news(state, told)) {
        bool waited = false;
        try { // here, and not in a coroutine of its own, whose frame could be refused
          const auto changed = co_await name_->wait_for_change(state, stop);
          waited = changed.has_value();
        } catch (const vtr::failure&) { // no memory to wait
        } catch (const std::bad_alloc&) {
        }
        if (!waited)
          (void)co_await net_->loop().sleep_for(time::seconds(1), stop);
        continue;
      }
      if (state.name[0] == '\0') {
        (void)co_await net_->loop().sleep_for(told_after, stop);
        if (stop.requested() || !same_news(name_->now(), state))
          continue;
      }
      told = state;
      const auto host = address();
      foreign_.lead_to(at_, state.name, host);
      if (state.name[0] != '\0')
        tell(name_line(at_, option_->whole(), state.name).view());
      else
        tell(no_name_line(at_, option_->whole(), state.trouble, host).view());
      (void)co_await net_->loop().sleep_for(between_lines, stop);
    }
  }

private:
  using state_type = std::remove_cvref_t<decltype(std::declval<const name_type&>().now())>;
  // The option's name with a null character behind it.
  struct own_hostname {
    explicit own_hostname(std::string_view whole) noexcept {
      constexpr std::size_t local = 6; // ".local"
      const std::size_t size = std::min(whole.size() - local, sizeof text - 1);
      std::memcpy(text, whole.data(), size);
    }
    char text[mdns::max_hostname + 2]{}; // one too long stays that, and is refused
  };

  // Makes the name; false while a net::machine's port 5353 is taken, which it opens at once.
  bool make() {
    try {
      name_.emplace(*net_, net::name_options{.hostname = hostname_.text, .links = option_->links},
                    mdns::service{.instance = hostname_.text,
                                  .type = at_.scheme == "https" ? "_https._tcp" : "_http._tcp",
                                  .port = at_.port});
      return true;
    } catch (const vtr::state_conflict& e) {
      if (!e.is(vtr::errc::address_in_use))
        throw;
    }
    return false;
  }

  // Two states that a person would be told the same of.
  static bool same_news(const state_type& a, const state_type& b) noexcept {
    return std::string_view(a.name) == b.name && (a.name[0] != '\0' || a.trouble == b.trouble);
  }
  static bool is_news(const state_type& state, const state_type& told) noexcept {
    using enum mdns::trouble;
    if (same_news(state, told))
      return false;
    return state.name[0] != '\0' || (state.trouble != none && state.trouble != not_running &&
                                     state.trouble != checking && state.trouble != taken);
  }
  [[nodiscard]] std::optional<io::ipv6_address> address() noexcept {
    try {
      return address_of(*net_, option_->links);
    } catch (const vtr::failure&) { // the system shows no links
    } catch (const std::bad_alloc&) {
    }
    return {};
  }

  Network* net_;
  const found_as* option_;
  place_served at_;
  own_hostname hostname_;
  foreign_names foreign_;
  std::optional<name_type> name_; // empty until make() had the port
};

// The name of the server that all cores are together: one of them has it on the network, for
// several would take each other for other computers. The page that leads to it is the same on all.
template <class Network>
class server_name_of_all {
public:
  static constexpr time::duration between_lines_of_names = foreign_names::between_lines;
  using certified = local_names;

  // The option outlives it.
  server_name_of_all(Network& net, const found_as& option, const place_served& at) noexcept
      : net_(&net), option_(&option), at_(at), foreign_(net.loop()) {}

  // Once, before all others. Throws: as server_name's constructor.
  void joins(core_of_server& mine) {
    all_ = &mine.all();
    if (mine.leads())
      own_.emplace(*net_, *option_, at_);
  }
  // As server_name's.
  host_check& hosts(void* server, foreign_names::tell_line tell) noexcept {
    if (own_)
      return own_->hosts(server, tell);
    foreign_.server = server;
    foreign_.tell = tell;
    return foreign_;
  }
  // The name, if this core is the one that has it: nobody finds the server by it once this ends.
  [[nodiscard]] line name_here() const noexcept { return own_ ? own_->name_now() : line{}; }
  template <class Tell>
  task<void> run(io::cancel_token stop, Tell tell) {
    if (!own_)
      return [](io::cancel_token) -> task<void> { co_return; }(stop);
    return own_->run(stop, tell);
  }
  template <class Tell>
  task<void> tell_changes(io::cancel_token stop, Tell tell) {
    if (!own_)
      return share_page(stop);
    return tell_and_share(stop, tell);
  }

private:
  template <class Tell>
  task<void> tell_and_share(io::cancel_token stop, Tell tell) {
    co_await when_all(own_->tell_changes(stop, tell), share_page(stop));
  }
  // The core with the name hands its page out, the others take it.
  task<void> share_page(io::cancel_token stop) {
    while (!stop.requested()) {
      if (own_)
        all_->leads_to(own_->page());
      else if (const line page = all_->page(); !page.view().empty())
        foreign_.show(page);
      (void)co_await net_->loop().sleep_for(time::seconds(1), stop);
    }
  }

  Network* net_;
  const found_as* option_;
  place_served at_;
  server_of_all* all_ = nullptr;
  std::optional<server_name<Network>> own_; // on one core
  foreign_names foreign_;                   // on the others
};

} // namespace detail
} // namespace vtr::web
