// A host that judges the device: each packet's toggle, its length, what may follow what (USB 2.0,
// chapters 8 and 9). It does what a computer does with a device that it does not know, one
// transaction at a time, asks again when a packet is lost, and gives up where a computer would.
// Hosted tests only.
//
// What it does is written as a coroutine, which waits for the wire (wire.hpp):
//
//   vtr::task<void> life(running_host& host) {
//     (void)co_await host.meet();                   // reset, address, descriptors, configuration
//     (void)co_await host.in(2);                    // one IN transaction
//     co_await host.idle(5 * ticks_per_ms);
//   }
//   running_host host(cable);
//   host.begin(life(host));
//   ... whatever lets the wire's time pass, as the program's register accesses do ...
//   CHECK(host.ended());
//
// So the host goes on whenever its time has come, also in the middle of a call of the device's
// program. Where the program is to run between the host's steps, hand_host.hpp has the same as
// plain functions.
//
// What breaks the protocol goes to `faults`, as text. An answer that is allowed and unwelcome (a
// STALL, a device that is not ready in time) is what the call returns.
#pragma once

#include <algorithm>
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::usb_device::testing {

// How a control transfer ended.
enum class ending : std::uint8_t {
  done,
  refused, // a STALL
  late,    // nothing but NAK until the host gave up
  silent,  // no answer, three times
};
// A control transfer's end, and what came in it.
struct control_result {
  ending end = ending::silent;
  std::vector<std::byte> data{}; // that the device gave
};

// The host (above). The wire outlives it. What a function takes by reference or as a span lives
// until its task has ended.
class running_host : private wire::rider {
  // The one awaitable: until a time, or until no transaction runs.
  struct pause {
    running_host* host;
    std::uint64_t until;
    bool cable;
    [[nodiscard]] bool await_ready() const noexcept {
      return cable ? !host->cable_->busy() : host->cable_->now() >= until;
    }
    void await_suspend(std::coroutine_handle<> who) noexcept {
      host->wake_at_ = until;
      host->for_cable_ = cable;
      host->waits_ = who;
    }
    void await_resume() const noexcept {}
  };
  pause free_cable() noexcept { return {this, 0, true}; }

public:
  explicit running_host(wire& cable) noexcept : cable_(&cable) {}
  running_host(const running_host&) = delete;
  running_host& operator=(const running_host&) = delete;
  virtual ~running_host() {
    if (script_.valid())
      cable_->carry(nullptr);
  }

  // Runs `script` with the wire's time from now on. One script for each host.
  void begin(task<void> script) {
    script_ = std::move(script);
    cable_->carry(this);
    wake_at_ = cable_->now();
    waits_ = script_.handle();
  }
  [[nodiscard]] bool ended() const noexcept { return script_.done(); }

  std::vector<std::string> faults{};
  // Packets that came twice because the device did not hear the ACK. The host dropped them.
  unsigned repeated = 0;
  // Transactions so far. The one with number `spoil_at` has the mishap `spoil_with`.
  std::uint64_t transactions = 0, spoil_at = ~std::uint64_t{};
  mishap spoil_with = mishap::none;
  // How long it waits for a part of a control transfer.
  std::uint64_t patience = 50 * ticks_per_ms;
  std::uint8_t address = 0;
  // The descriptors that the device gave in meet().
  std::vector<std::byte> about{}, parts{};

  // `co_await host.idle(ticks)`: time passes.
  [[nodiscard]] pause idle(std::uint64_t ticks) noexcept {
    return {this, cable_->now() + ticks, false};
  }
  // A bus reset of 10 ms and as long to recover (7.1.7.5). The address is 0 after it.
  task<void> reset() {
    cable_->reset(true);
    co_await idle(10 * ticks_per_ms);
    cable_->reset(false);
    cable_->frames(true);
    co_await idle(10 * ticks_per_ms);
    address = 0;
    in1_ = out1_ = lost_ack_ = 0;
  }

  task<outcome> run(token what, std::uint8_t endpoint, payload data = {}) {
    transaction next{.what = what, .address = address, .endpoint = endpoint, .data = data};
    if (transactions++ == spoil_at)
      next.spoiled = spoil_with;
    co_await free_cable(); // of a cable that was moved meanwhile
    cable_->begin(next);
    co_await free_cable();
    if (next.spoiled != mishap::none && what == token::in && cable_->last().what == answer::data)
      lost_ack_ |= bit(endpoint);
    co_return cable_->last();
  }

  // One IN transaction. A repeated packet is dropped and is `none`.
  task<outcome> in(std::uint8_t endpoint, std::size_t longest = packet_room) {
    const bool may_repeat = (lost_ack_ & bit(endpoint)) != 0, spoiled = transactions == spoil_at;
    outcome got = co_await run(token::in, endpoint);
    if (got.what == answer::ack)
      blame("an ACK to an IN token");
    if (got.what != answer::data)
      co_return got;
    if (got.data.size > longest)
      blame("a packet that is too long");
    if (!spoiled) // the device hears this ACK
      lost_ack_ &= static_cast<std::uint16_t>(~bit(endpoint));
    if (got.data.data1 != ((in1_ & bit(endpoint)) != 0)) {
      if (may_repeat)
        ++repeated;
      else
        blame("the wrong data toggle on endpoint " + std::to_string(endpoint));
      co_return outcome{};
    }
    in1_ ^= bit(endpoint);
    co_return got;
  }
  // One OUT transaction with the next toggle; it moves on when the device has said ACK.
  task<answer> out(std::uint8_t endpoint, std::span<const std::byte> bytes) {
    payload data{.data1 = (out1_ & bit(endpoint)) != 0};
    data.set(bytes);
    const outcome said = co_await run(token::out, endpoint, data);
    if (said.what == answer::ack)
      out1_ ^= bit(endpoint);
    co_return said.what;
  }
  // After CLEAR_FEATURE(ENDPOINT_HALT) both sides begin with DATA0.
  void forget_toggle(std::uint8_t endpoint_address) {
    ((endpoint_address & 0x80) != 0 ? in1_ : out1_) &=
        static_cast<std::uint16_t>(~bit(endpoint_address & 0x0f));
  }

  // The setup packet alone.
  task<bool> setup(usb::setup_packet request) {
    payload data{};
    data.size = 8;
    request.encode(std::span(data.bytes).first<8>());
    for (unsigned tries = 0; tries < 3; ++tries) {
      const outcome said = co_await run(token::setup, 0, data);
      if (said.what == answer::ack) {
        in1_ |= 1;
        out1_ |= 1;
        lost_ack_ &= 0xfffe;
        co_return true;
      }
      if (said.what != answer::none)
        blame("a setup packet that was not taken"); // 8.4.6.4: ACK or nothing
    }
    co_return false;
  }
  // A whole control transfer (8.5.3). After SET_INTERFACE the interface's endpoints begin with
  // DATA0 (9.1.1.5).
  task<control_result> control(usb::setup_packet request, std::span<const std::byte> give = {}) {
    control_result result;
    if (!co_await setup(request))
      co_return result;
    if (request.in() && request.length != 0)
      co_await take(request.length, result);
    else
      co_await hand_in(give, result);
    if (result.end == ending::done && request.request == usb::request::set_interface &&
        request.request_type == usb::request_type::to_interface)
      forget_toggles_of(request.index);
    co_return result;
  }
  void forget_toggles_of(unsigned interface_number) {
    usb::descriptor_walker walk(parts);
    bool inside = false;
    while (const auto view = walk.next())
      if (view->type == usb::descriptor::interface)
        inside = std::to_integer<unsigned>(view->bytes[2]) == interface_number;
      else if (inside && view->type == usb::descriptor::endpoint)
        forget_toggle(std::to_integer<std::uint8_t>(view->bytes[2]));
  }

  // What a computer does with a new device: true when it is configured, and each request of it
  // ended as it should. The descriptors are in `about` and `parts`.
  task<bool> meet() {
    if (!cable_->sees_device())
      co_return false;
    co_await reset();
    control_result got = co_await control(usb::get_descriptor(usb::descriptor::device, 0, 64));
    if (got.end != ending::done || got.data.size() < 8)
      co_return false;
    co_await reset();
    got = co_await control(usb::set_address(5));
    if (got.end != ending::done)
      co_return false;
    address = 5;
    co_await idle(2 * ticks_per_ms); // 9.2.6.3
    got = co_await control(usb::get_descriptor(usb::descriptor::device, 0, 18));
    about = got.data;
    if (got.end != ending::done || about.size() != 18)
      co_return false;
    got = co_await control(usb::get_descriptor(usb::descriptor::configuration, 0, 9));
    if (got.end != ending::done || got.data.size() != 9)
      co_return false;
    const auto header = usb::parse_configuration_header(got.data);
    if (!header)
      co_return false;
    const std::uint16_t size = header->total_length;
    const std::uint8_t value = header->value;
    got = co_await control(usb::get_descriptor(usb::descriptor::configuration, 0, size));
    parts = got.data;
    if (got.end != ending::done || parts.size() != size)
      co_return false;
    const bool chosen = co_await choose(value);
    co_return chosen;
  }
  task<bool> choose(std::uint8_t configuration) {
    const control_result got = co_await control(usb::set_configuration(configuration));
    if (got.end != ending::done)
      co_return false;
    in1_ &= 1;
    out1_ &= 1;
    lost_ack_ &= 1;
    co_return true;
  }

  void blame(std::string what) { faults.push_back(std::move(what)); }

protected:
  // For hand_host: what the running coroutine waits for, and its going on.
  [[nodiscard]] bool waits_for_cable() const noexcept { return for_cable_; }
  [[nodiscard]] std::uint64_t wakes_at() const noexcept override {
    return !waits_ || for_cable_ ? ~std::uint64_t{0} : wake_at_;
  }
  void go_on_if_due() noexcept override {
    if (waits_ && (for_cable_ ? !cable_->busy() : cable_->now() >= wake_at_)) {
      for_cable_ = false;
      std::exchange(waits_, nullptr).resume();
    }
  }
  wire* cable_;

private:
  static constexpr std::uint16_t bit(unsigned endpoint) noexcept {
    return static_cast<std::uint16_t>(1u << endpoint);
  }
  // The two kinds of a request after its setup packet: with data for the host, and without.
  task<void> take(std::uint16_t length, control_result& result) {
    bool more = true;
    while (more) {
      const payload packet = co_await insist(token::in, {}, result.end);
      if (result.end != ending::done)
        co_return;
      const auto bytes = packet.view();
      result.data.insert(result.data.end(), bytes.begin(), bytes.end());
      if (result.data.size() > length)
        blame("more data than were asked for");
      more = bytes.size() == packet_room && result.data.size() < length;
    }
    (void)co_await insist(token::out, {}, result.end);
  }
  task<void> hand_in(std::span<const std::byte> give, control_result& result) {
    while (!give.empty()) {
      const auto part = give.first(std::min(give.size(), packet_room));
      (void)co_await insist(token::out, part, result.end);
      if (result.end != ending::done)
        co_return;
      give = give.subspan(part.size());
    }
    out1_ |= 1;
    const payload status = co_await insist(token::in, {}, result.end);
    if (result.end == ending::done && status.size != 0)
      blame("data where the empty packet belongs");
  }
  // One packet on the control endpoint, until it is taken, or a STALL, or the host's patience ends.
  task<payload> insist(token what, std::span<const std::byte> give, ending& end) {
    const std::uint64_t until = cable_->now() + patience;
    unsigned silent = 0;
    end = ending::late;
    while (cable_->now() < until) {
      const unsigned before = repeated;
      outcome got;
      if (what == token::in)
        got = co_await in(0);
      else
        got.what = co_await out(0, give);
      if (got.what == answer::ack || got.what == answer::data) {
        end = ending::done;
        co_return got.data;
      }
      if (got.what == answer::nak)
        silent = 0;
      else if (got.what == answer::stall)
        end = ending::refused;
      else if (repeated == before && ++silent == 3)
        end = ending::silent;
      if (end != ending::late)
        break;
      co_await idle(10 * ticks_per_us);
    }
    co_return payload{};
  }

  std::uint64_t wake_at_ = 0;
  bool for_cable_ = false;
  std::coroutine_handle<> waits_{}; // the innermost coroutine, while it waits
  // A bit for each endpoint: the next toggle, and whether an ACK of the host's was lost.
  std::uint16_t in1_ = 0, out1_ = 0, lost_ack_ = 0;
  task<void> script_{}; // the last: its frames use all of the others
};

} // namespace vtr::usb_device::testing
