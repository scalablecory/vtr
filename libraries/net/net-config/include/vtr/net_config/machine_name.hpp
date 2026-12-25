// net::machine_name: a name under .local for a machine on the native stack, and the services
// that it offers there (decision 0248):
//
//   constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};
//   net::machine_name names(machine, loop, {.seed = secret, .hostname = "coffee"}, page);
//   ... beside the program's work: names.run(stop)
//   const auto grinder = co_await names.find("grinder.local", time::seconds(3), stop);
//
// It has UDP port 5353, the group 224.0.0.251 and the messages' buffers, and gives them back
// when it goes. The machine's address may come and go meanwhile. A service_browser
// (service_browser.hpp) is made of it.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/detail/mdns_port.hpp>
#include <vtr/net_config/detail/message_buffers.hpp>
#include <vtr/net_config/detail/question_log.hpp>
#include <vtr/net_config/detail/run_waits.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// What a machine_name is made with.
struct machine_name_config {
  // From the machine's entropy source: it makes the messages' times hard to guess. No default,
  // so forgetting it does not compile.
  random::key seed;
  // Without ".local": 1 to 50 letters, digits and hyphens, no hyphen at its ends. Copied.
  const char* hostname = nullptr;
  // How often the machine's address is looked at. Zero: only when the program calls
  // address_changed().
  time::duration address_poll = time::seconds(1);

  // Refuses a host name that is not as above, and a negative time.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return mdns::valid_hostname(hostname) && address_poll >= time::duration::zero();
  }
};

// An answer of now() and wait_for_change(). Two are equal when a program sees no difference.
struct name_state {
  char name[64]{}; // what the others see, without ".local"; empty while there is none
  mdns::trouble trouble = mdns::trouble::not_running;
  constexpr bool operator==(const name_state&) const noexcept = default;
};

namespace detail {
// Throws: `invalid_argument` with the mdns::text_error of what is wrong with a name.
inline void check_names(const machine_name_config& config, std::span<const mdns::service> list) {
  using enum mdns::text_error;
  if (!mdns::valid_hostname(config.hostname))
    vtr::raise<vtr::invalid_argument>(host_name);
  if (!config.valid())
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  for (const mdns::service& s : list) {
    std::size_t size = 0;
    while (s.instance != nullptr && size < 64 && s.instance[size] != '\0' &&
           static_cast<unsigned char>(s.instance[size]) >= 0x20 && s.instance[size] != 0x7f)
      ++size;
    if (size == 0 || size > 63 || s.instance[size] != '\0')
      vtr::raise<vtr::invalid_argument>(service_name);
    if (s.type == nullptr || !mdns::valid_service_type(s.type))
      vtr::raise<vtr::invalid_argument>(service_type);
    if (!mdns::valid_txt(s.txt))
      vtr::raise<vtr::invalid_argument>(service_text);
  }
}

// Of the last message: why it did not go out, if it did not.
enum class unsent : std::uint8_t { no, no_buffer, refused };

// What stands in the way of the name. `conflicts`: whether another machine has claimed it
// since it was last ours.
[[nodiscard]] constexpr mdns::trouble judge_name(mdns::state now, bool conflicts,
                                                 unsent last) noexcept {
  if (last == unsent::no_buffer)
    return mdns::trouble::no_buffer;
  if (now == mdns::state::waiting_address)
    return mdns::trouble::no_address;
  if (last == unsent::refused)
    return mdns::trouble::not_sent;
  if (now != mdns::state::probing)
    return mdns::trouble::none;
  return conflicts ? mdns::trouble::taken : mdns::trouble::checking;
}
} // namespace detail

// `Services`: how many it can offer, 8 at most; a program that lists them need not count.
// `Pages`: where the messages' buffers come from.
template <std::size_t Services = 0, alloc::allocator Pages = alloc::pages>
class machine_name
    : public detail::state_waits<machine_name<Services, Pages>, name_state>,
      detail::message_buffers<detail::telling_pages<Pages, machine_name<Services, Pages>>>,
      public detail::mdns_port {
  using waits = detail::state_waits<machine_name, name_state>;
  using buffers_part = detail::message_buffers<detail::telling_pages<Pages, machine_name>>;

public:
  // `machine`, `loop` and the services' texts must outlive this; the services themselves and
  // the host name are copied. Nothing goes out before run().
  // Throws: `invalid_argument` with an mdns::text_error for a name, type or text that is not
  // allowed, and for a negative time; `state_conflict` (`address_in_use`) when port 5353 is
  // taken, by another machine_name for one; `out_of_space` when the stack has no place for a
  // socket or a group.
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(stack& machine, exec::executor& loop, const machine_name_config& config,
               const S&... services)
      : machine_name(machine, loop, config, Pages{}, services...) {}
  template <std::same_as<mdns::service>... S>
    requires(sizeof...(S) <= Services)
  machine_name(stack& machine, exec::executor& loop, const machine_name_config& config, Pages pages,
               const S&... services)
      : waits(checked(loop, config, {{services...}}, sizeof...(S))),
        buffers_part(detail::telling_pages<Pages, machine_name>(pages, *this)),
        detail::mdns_port(machine, loop, buffers_part::pool(), config.seed),
        services_{{services...}}, socket_(this->socket(), *this),
        responder_(socket_, loop, buffers_part::pool(), &address_of, &machine,
                   {.seed = this->new_key(),
                    .hostname = keep(config.hostname),
                    .on_link = &on_link,
                    .address_poll = config.address_poll},
                   observer{this}) {
    if constexpr (Services > 0)
      if (!responder_.set_services(std::span<const mdns::service>(services_).first(sizeof...(S))))
        vtr::raise<vtr::invalid_argument>(mdns::text_error::too_long);
  }

  // Asks the others whether one has the name, says that this machine has it, and answers for
  // it until `stop`; then says goodbye, if the machine still has its address. When another has
  // the name it becomes "coffee-2". May run again after it has ended, one at a time.
  // Throws: `out_of_space` when there is no memory for a frame. No goodbye is said then, and
  // every wait ends.
  task<void> run(io::cancel_token stop) {
    const typename waits::running until_the_end(*this);
    conflicts_seen_ = responder_.stats().conflicts;
    failures_seen_ = responder_.stats().send_failures;
    while (!stop.requested()) {
      last_ = detail::unsent::no;
      co_await responder_.run(stop);
      // It ends early only without a buffer to receive into.
      (void)co_await this->loop().sleep_for(time::seconds(1), stop);
    }
  }

  // The name that the others see, "coffee" or "coffee-2", without ".local"; null while there
  // is none. Good until the next co_await.
  [[nodiscard]] const char* name() const noexcept {
    return this->is_running() && has_name() ? responder_.hostname() : nullptr;
  }
  // The name, and what stands in its way.
  [[nodiscard]] name_state now() const noexcept {
    name_state state;
    if (!this->is_running())
      return state;
    if (const char* const mine = name())
      std::memcpy(state.name, mine, std::strlen(mine));
    state.trouble = detail::judge_name(responder_.current(),
                                       responder_.stats().conflicts != conflicts_seen_, last_);
    return state;
  }

  // Until the machine has its name, and gives it as name() does. `canceled` when `stop` is, or
  // when run() has ended. Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<const char*>> wait_for_name(io::cancel_token stop = {}) {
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
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  auto wait_for_name(time::duration limit, io::cancel_token stop = {}) {
    return io::within(this->loop(), limit, stop,
                      [this](io::cancel_token either) { return wait_for_name(either); });
  }

  // The name of the service at `index`, in the order given: "Coffee machine (2)" when another
  // machine has "Coffee machine". Null for an index without one.
  [[nodiscard]] const char* service_name(std::size_t index) const noexcept
    requires(Services > 0)
  {
    return responder_.instance_name(index);
  }

  // The machine's address may have changed: looks at once.
  void address_changed() noexcept { responder_.address_changed(); }
  // The machine may have been carried to another network: asks there whether one has the name.
  void cable_in() noexcept { responder_.link_changed(true); }

  [[nodiscard]] const mdns::responder_stats& stats() const noexcept { return responder_.stats(); }

  // For telling_pages.
  void out_of_pages() noexcept {
    last_ = detail::unsent::no_buffer;
    detail::wake_all(this->changed());
  }

private:
  using port_socket = detail::mdns_port::socket_type;

  // The port's socket, for the responder: tells of each message that goes out.
  class telling_socket {
  public:
    using endpoint_type = io::ipv4_endpoint;
    telling_socket(port_socket& socket, machine_name& names) noexcept
        : socket_(&socket), names_(&names) {}
    auto receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
      return socket_->receive_from(std::move(buffer), stop);
    }
    // The return type is written out: a deduced one would need machine_name whole.
    auto send_to(vtr::lease buffer, endpoint_type to, io::cancel_token stop = {})
        -> decltype(std::declval<port_socket&>().send_to(std::move(buffer), to, stop)) {
      names_->sending();
      return socket_->send_to(std::move(buffer), to, stop);
    }
    [[nodiscard]] endpoint_type local_endpoint() const noexcept {
      return socket_->local_endpoint();
    }

  private:
    port_socket* socket_;
    machine_name* names_;
  };
  struct observer {
    machine_name* names;
    void state_changed(mdns::state now, const char*) noexcept { names->state_changed(now); }
    void addresses_changed(const mdns::address_change&, const char*) noexcept {
      names->tell_address();
    }
    void heard(std::span<const std::byte> message, io::ipv4_endpoint from) noexcept {
      // A question from another port gets its answers sent there, and not to the group (RFC
      // 6762 6.7): a browser must not take it for its own.
      if (from.port() == mdns::port)
        names->tell_heard(message, from.address());
    }
  };
  using responder_type =
      mdns::responder<telling_socket, exec::executor, observer, alloc::default_pool, Services>;

  static exec::executor& checked(exec::executor& loop, const machine_name_config& config,
                                 const std::array<mdns::service, Services>& services,
                                 std::size_t given) {
    detail::check_names(config, std::span<const mdns::service>(services).first(given));
    return loop;
  }
  static io::ipv4_address address_of(void* machine) noexcept {
    return static_cast<const stack*>(machine)->interface().address;
  }
  static bool on_link(void* machine, io::ipv4_address a) noexcept {
    return static_cast<const stack*>(machine)->interface().on_link(a);
  }
  const char* keep(const char* hostname) noexcept {
    std::memcpy(hostname_, hostname, std::strlen(hostname));
    return hostname_;
  }

  [[nodiscard]] bool has_name() const noexcept {
    const mdns::state now = responder_.current();
    return now == mdns::state::announcing || now == mdns::state::serving;
  }
  void state_changed(mdns::state now) noexcept {
    if (now != mdns::state::probing)
      conflicts_seen_ = responder_.stats().conflicts;
    detail::wake_all(this->changed());
  }
  // A message goes out. The one before it has been counted, if it failed.
  void sending() noexcept {
    const std::uint64_t failures = responder_.stats().send_failures;
    last_ = failures != failures_seen_ && last_ != detail::unsent::no_buffer
                ? detail::unsent::refused
                : detail::unsent::no;
    failures_seen_ = failures;
    if (!has_name())
      detail::wake_all(this->changed());
  }

  char hostname_[mdns::max_hostname + 1]{};
  [[no_unique_address]] std::array<mdns::service, Services> services_;
  std::uint64_t failures_seen_ = 0;  // the responder's count at its last message
  std::uint64_t conflicts_seen_ = 0; // and when the name was last its own
  detail::unsent last_ = detail::unsent::no;
  telling_socket socket_;
  responder_type responder_;
};
template <class... S>
machine_name(stack&, exec::executor&, const machine_name_config&, const S&...)
    -> machine_name<sizeof...(S)>;

} // namespace vtr::net
