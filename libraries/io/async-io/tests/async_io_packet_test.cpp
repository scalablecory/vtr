// Packet devices under decision 0096 (vtr/io/packet.hpp): the frame-length rule with its
// VLAN tag, the codes a receive keeps, raise_packet_failure's kinds, the failing double,
// and the packet and segmentation suites' own checks, each failed by a device that breaks
// it.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/io/testing/segmentation_contract.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <coroutine>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

using namespace vtr::io;
using testing::thrown;

namespace {

// The kind `fn(code)` threw, through a pointer the compiler cannot see through.
thrown thrown_by(void (*fn)(error), error code, error* out_code) {
  void (*volatile call)(error) = fn;
  thrown kind = thrown::none;
  try {
    call(code);
  } catch (const vtr::failure& caught) {
    kind = testing::kind_of(caught);
    *out_code = caught.code();
  }
  return kind;
}
void raise_packet(error code) { raise_packet_failure(code); }

// A frame of `size` bytes whose EtherType field holds `type`.
std::vector<std::byte> frame_of(std::size_t size, std::uint16_t type) {
  std::vector<std::byte> frame(size);
  if (size >= 14) {
    frame[12] = std::byte(static_cast<unsigned char>(type >> 8));
    frame[13] = std::byte(static_cast<unsigned char>(type));
  }
  return frame;
}

} // namespace

TEST_CASE("async-io: a frame fits the MTU and header, and 4 bytes more with a VLAN tag") {
  CHECK(!frame_fits(1500, {}));
  CHECK(frame_fits(1500, frame_of(60, 0x0800)));
  CHECK(frame_fits(1500, frame_of(1514, 0x0800)));
  CHECK(!frame_fits(1500, frame_of(1515, 0x0800)));
  CHECK(!frame_fits(1500, frame_of(1518, 0x0800)));
  CHECK(frame_fits(1500, frame_of(1518, 0x8100)));  // 802.1Q
  CHECK(frame_fits(1500, frame_of(1518, 0x88a8)));  // 802.1ad
  CHECK(!frame_fits(1500, frame_of(1519, 0x8100))); // a tagged frame's payload is the MTU
  CHECK(frame_fits(576, frame_of(594, 0x8100)));
  CHECK(!frame_fits(576, frame_of(591, 0x0800)));
  CHECK(!vlan_tagged(frame_of(17, 0x8100))); // too short to hold the tag
  CHECK(vlan_tagged(frame_of(18, 0x8100)));
  CHECK_EQ(max_frame_bytes(1500, frame_of(64, 0x8100)), 1518u);
  CHECK_EQ(max_frame_bytes(1500, frame_of(64, 0x86dd)), 1514u);
}

TEST_CASE("async-io: a packet receive keeps a frame too long for its lease a value") {
  CHECK(is_packet_outcome(error::message_too_long));
  CHECK(is_packet_outcome(error::canceled));
  CHECK(is_packet_outcome(error::no_buffer_space));
  CHECK(!is_packet_outcome(error::io_failure));
  CHECK(!is_packet_outcome(error::closed));
  CHECK(!is_packet_outcome(error::not_connected));
  CHECK(packet_failures::outcome(error::message_too_long));
  CHECK(!packet_failures::outcome(error::io_failure));
  completion<std::size_t> kept{std::size_t{0}, {}};
  CHECK(testing::caught_from([&] {
          kept = packet_received({std::unexpected(error::message_too_long), {}});
        }).kind == thrown::none);
  CHECK(!kept.status && kept.status.error() == error::message_too_long);
}

TEST_CASE("async-io: raise_packet_failure throws a device's failure as io_failure with its code, "
          "a refused frame as invalid_argument and a stopped device as state_conflict") {
  struct row {
    error code;
    thrown kind;
    error carried;
  };
  const row rows[] = {
      {error::io_failure, thrown::io_failure, error::io_failure},
      {error::timed_out, thrown::io_failure, error::timed_out},
      {error::not_connected, thrown::io_failure, error::not_connected},
      {error::connection_reset, thrown::io_failure, error::connection_reset},
      {error::closed, thrown::state_conflict, error::closed},
      {error::canceled, thrown::state_conflict, error::canceled},
      {error::invalid_argument, thrown::invalid_argument, error::invalid_argument},
      {error::message_too_long, thrown::invalid_argument, error::invalid_argument},
      {error::unsupported, thrown::invalid_argument, error::invalid_argument},
      {error::no_buffer_space, thrown::out_of_space, error::no_buffer_space},
  };
  for (const auto& r : rows) {
    error carried{};
    CHECK(thrown_by(&raise_packet, r.code, &carried) == r.kind);
    CHECK(carried == r.carried);
  }
}

namespace {
vtr::task<void> receive_from(testing::failing_packet_device& dev, vtr::lease buffer,
                             completion<std::size_t>* out, thrown* out_kind) {
  try {
    *out = co_await dev.receive(std::move(buffer));
  } catch (const vtr::failure& caught) {
    *out_kind = testing::kind_of(caught);
  }
}
} // namespace

TEST_CASE("async-io: a failing packet device throws io_failure from receive and try_transmit, "
          "the lease released, and keeps message_too_long and no_buffer_space values") {
  vtr::fixed_buffer_pool<64, 2> pool;
  testing::failing_packet_device dev;
  completion<std::size_t> got{std::size_t{0}, {}};
  thrown kind = thrown::none;
  vtr::start_detached(receive_from(dev, pool.try_acquire(), &got, &kind));
  CHECK(kind == thrown::io_failure);
  CHECK_EQ(pool.available(), 2u);
  bool threw = false;
  try {
    (void)dev.try_transmit(pool.try_acquire());
  } catch (const vtr::io_failure&) {
    threw = true;
  }
  CHECK(threw);
  CHECK_EQ(pool.available(), 2u);

  dev.err = error::message_too_long;
  kind = thrown::none;
  vtr::start_detached(receive_from(dev, pool.try_acquire(), &got, &kind));
  CHECK(kind == thrown::none);
  CHECK(!got.status && got.status.error() == error::message_too_long && !got.buffer.empty());
  got.buffer.reset();
  dev.err = error::no_buffer_space;
  const auto sent = dev.try_transmit(pool.try_acquire());
  CHECK(!sent && sent.error() == error::no_buffer_space);
  CHECK_EQ(pool.available(), 2u);
  CHECK_EQ(dev.receives, 2u);
  CHECK_EQ(dev.transmits, 2u);
}

namespace {

// A converted packet device over memory, for the suite's own checks: what it sends waits
// in `wire` for capture, what is injected in `inbox` for a receive. Each knob breaks one
// thing the suite checks.
struct loop_device {
  std::size_t tag_room = vlan_tag_bytes; // bytes past MTU + 14 a tagged frame may use
  bool takes_empty = false;              // sends an empty frame instead of refusing it
  bool keeps_refused = false;            // holds a refused frame's lease (a leak)
  bool keeps_abandoned = false;          // holds an abandoned receive's lease (a leak)
  bool transmit_throws = false;          // every try_transmit throws io_failure
  error fault = error::io_failure;       // what a failed device throws
  bool transmit_closed = false;          // a failed device's try_transmit throws closed
  std::size_t places = 3;                // frames that `wire` takes
  std::size_t says_places = 3;           // and what has_room() makes of it
  bool room_when_failed = true;
  bool failed = false;
  std::vector<std::vector<std::byte>> wire, inbox;
  vtr::lease held;
  std::vector<vtr::lease> kept;

  struct receive_op;
  receive_op* waiter = nullptr;

  struct receive_op {
    struct hook : cancel_registration {
      receive_op* self = nullptr;
    };
    loop_device* dev;
    vtr::lease buffer;
    cancel_token token;
    hook reg{};
    std::coroutine_handle<> handle{};
    bool canceled = false;

    ~receive_op() {
      reg.unregister();
      if (dev->waiter != this)
        return;
      dev->waiter = nullptr; // abandoned
      if (dev->keeps_abandoned)
        dev->kept.push_back(std::move(buffer));
    }
    bool await_ready() noexcept {
      canceled = token.requested();
      return canceled || dev->failed || !dev->inbox.empty();
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      handle = h;
      dev->waiter = this;
      reg.self = this;
      token.register_callback(reg, [](cancel_registration* r) noexcept {
        static_cast<hook*>(r)->self->canceled = true;
      });
    }
    // Throws: what raise_packet_failure throws for `fault` once the device failed.
    completion<std::size_t> await_resume() {
      reg.unregister();
      if (dev->waiter == this)
        dev->waiter = nullptr;
      if (canceled)
        return {std::unexpected(error::canceled), std::move(buffer)};
      if (dev->failed)
        return packet_received({std::unexpected(dev->fault), std::move(buffer)});
      const std::vector<std::byte> frame = std::move(dev->inbox.front());
      dev->inbox.erase(dev->inbox.begin());
      std::memcpy(buffer.append(static_cast<std::uint32_t>(frame.size())).data(), frame.data(),
                  frame.size());
      return {frame.size(), std::move(buffer)};
    }
  };

  receive_op receive(vtr::lease buffer, cancel_token token = {}) {
    return {this, std::move(buffer), token};
  }
  // Throws: as packet_device's try_transmit, with the knobs above.
  outcome<void> try_transmit(vtr::lease frame) {
    if (transmit_throws)
      vtr::raise<vtr::io_failure>(error::io_failure);
    if (failed)
      raise_packet_failure(transmit_closed ? error::closed : fault);
    const std::size_t limit =
        capabilities().mtu + ethernet_header_bytes + (vlan_tagged(frame.bytes()) ? tag_room : 0);
    if ((frame.size() == 0 && !takes_empty) || frame.size() > limit) {
      if (keeps_refused)
        held = std::move(frame);
      raise_packet_failure(error::invalid_argument);
    }
    if (wire.size() >= places)
      return std::unexpected(error::no_buffer_space);
    wire.emplace_back(frame.bytes().begin(), frame.bytes().end());
    return {};
  }
  bool has_room(std::size_t frames) const noexcept {
    return failed ? room_when_failed : wire.size() + frames <= says_places;
  }
  mac_address mac() const noexcept { return {{0x02, 0, 0, 0, 0, 0x21}}; }
  packet_capabilities capabilities() const noexcept { return {}; }

  // Completes the waiting receive when it can: canceled, failed, or a frame waits.
  bool poll() noexcept {
    if (waiter == nullptr || !(waiter->canceled || failed || !inbox.empty()))
      return false;
    std::exchange(waiter, nullptr)->handle.resume();
    return true;
  }
};
static_assert(bounded_packet_device<loop_device>);

template <bool RefusesTag = false, bool RefusesAbandoned = false>
struct loop_fixture {
  using device_type = loop_device;
  static constexpr bool refuses_vlan_tag = RefusesTag;
  static constexpr bool refuses_abandoned_receive = RefusesAbandoned;
  vtr::fixed_buffer_pool<2048, 8> pool; // before dev, which may hold a lease from it
  loop_device dev;
  device_type& device() { return dev; }
  vtr::lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  void fail_device() { dev.failed = true; }
  vtr::task<void> inject(std::span<const std::byte> frame) {
    dev.inbox.emplace_back(frame.begin(), frame.end());
    co_return;
  }
  vtr::task<std::size_t> capture(std::span<std::byte> out) {
    if (dev.wire.empty())
      co_return 0;
    const std::vector<std::byte> frame = std::move(dev.wire.front());
    dev.wire.erase(dev.wire.begin());
    std::memcpy(out.data(), frame.data(), frame.size());
    co_return frame.size();
  }
  bool run(vtr::task<void> body) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    vtr::start_detached(std::move(body), &hook);
    for (int i = 0; i < 64 && !hook.done; ++i)
      dev.poll();
    return hook.done;
  }
};

} // namespace

TEST_CASE("async-io: the packet suite passes a device that keeps the contract, an 802.1Q frame "
          "of the MTU carried whole") {
  loop_fixture<> fixture;
  for (const char* name : testing::packet_case_names) {
    const auto result = testing::run_packet_case(fixture, name);
    CHECK_EQ(std::string_view(result.ok() ? name : result.expr), std::string_view(name));
  }
  CHECK_EQ(fixture.pool.available(), 8u);
}

TEST_CASE("async-io: the packet suite's refusal case fails a device that sends an empty frame "
          "or keeps a refused frame's lease") {
  loop_fixture<> empty;
  empty.dev.takes_empty = true;
  CHECK(!testing::run_packet_case(empty, "transmit_refuses").ok());
  loop_fixture<> leak;
  leak.dev.keeps_refused = true;
  const auto result = testing::run_packet_case(leak, "transmit_refuses");
  REQUIRE(!result.ok());
  CHECK_EQ(std::string_view(result.expr),
           std::string_view("fixture.buffers_free() == free_before"));
}

TEST_CASE("async-io: the packet suite fails a device that keeps an abandoned receive's buffer, "
          "unless its fixture says that it refuses one") {
  loop_fixture<> leak;
  leak.dev.keeps_abandoned = true;
  const auto result = testing::run_packet_case(leak, "abandoned_receive");
  REQUIRE(!result.ok());
  CHECK_EQ(std::string_view(result.expr),
           std::string_view("fixture.buffers_free() + 1 >= free_before"));
  loop_fixture<false, true> refuses;
  refuses.dev.keeps_abandoned = true;
  CHECK(testing::run_packet_case(refuses, "abandoned_receive").ok());
}

TEST_CASE("async-io: the packet suite's tagged_frame case fails a device that refuses the tag "
          "or carries a tagged frame past the MTU") {
  loop_fixture<> refuses;
  refuses.dev.tag_room = 0;
  CHECK(!testing::run_packet_case(refuses, "tagged_frame").ok());
  loop_fixture<> too_long;
  too_long.dev.tag_room = vlan_tag_bytes + 1;
  CHECK(!testing::run_packet_case(too_long, "tagged_frame").ok());
  // A fixture whose device's limit is the MTU and header expects the refusal instead.
  loop_fixture<true> limited;
  limited.dev.tag_room = 0;
  CHECK(testing::run_packet_case(limited, "tagged_frame").ok());
  loop_fixture<true> not_limited;
  CHECK(!testing::run_packet_case(not_limited, "tagged_frame").ok());
}

TEST_CASE("async-io: the packet suite fails a device that says more room than it has, or less") {
  for (const std::size_t says : {0u, 2u, 4u}) {
    loop_fixture<> liar;
    liar.dev.says_places = says;
    CHECK(!testing::run_packet_case(liar, "room_is_kept").ok());
  }
  loop_fixture<> gone; // nobody would hear from it what is wrong
  gone.dev.room_when_failed = false;
  CHECK(!testing::run_packet_case(gone, "failed_device_throws").ok());
}

TEST_CASE("async-io: the packet suite's failed device must throw io_failure, the leases back") {
  loop_fixture<> closed;
  closed.dev.fault = error::closed;
  CHECK(!testing::run_packet_case(closed, "failed_device_throws").ok());
  loop_fixture<> refused; // invalid_argument: what a refused frame throws, not a failed device
  refused.dev.fault = error::invalid_argument;
  CHECK(!testing::run_packet_case(refused, "failed_device_throws").ok());
  loop_fixture<> removed; // io_failure with the device's own code (a USB function gone)
  removed.dev.fault = error::not_connected;
  CHECK(testing::run_packet_case(removed, "failed_device_throws").ok());
  loop_fixture<> half; // receives fail as they should; try_transmit says closed
  half.dev.transmit_closed = true;
  CHECK(!testing::run_packet_case(half, "failed_device_throws").ok());
}

TEST_CASE("async-io: the packet suite fails a case whose device throws where it expected a "
          "value, and does not panic") {
  loop_fixture<> fixture;
  fixture.dev.transmit_throws = true;
  const auto result = testing::run_packet_case(fixture, "transmit");
  REQUIRE(!result.ok());
  CHECK_EQ(std::string_view(result.expr),
           std::string_view("an operation threw a vtr::failure the case did not expect"));
  CHECK_EQ(std::string_view(result.what), std::string_view("I/O failure"));
  CHECK_EQ(fixture.pool.available(), 8u);
}

namespace {
// A segmenting device's refusal as the segmentation suite sees it: `err` thrown as
// raise_packet_failure throws it, or none.
struct refusing_fixture {
  struct device_type {
    bool fails = true;
    error err = error::invalid_argument;
    // Throws: what raise_packet_failure throws for `err` when `fails`.
    outcome<void> try_transmit_segmented(vtr::lease, std::uint32_t) {
      if (fails)
        raise_packet_failure(err);
      return {};
    }
  } dev;
  device_type& device() { return dev; }
};
} // namespace

TEST_CASE("async-io: the segmentation suite takes a converted device's thrown invalid_argument "
          "as its refusal, and lets any other failure through") {
  refusing_fixture fixture;
  outcome<void> sent{};
  CHECK(testing::segmentation_cases::refuses(fixture, {}, 1000, sent));
  fixture.dev.err = error::message_too_long; // a refused frame's other code: invalid_argument too
  CHECK(testing::segmentation_cases::refuses(fixture, {}, 1000, sent));
  fixture.dev.fails = false;
  CHECK(!testing::segmentation_cases::refuses(fixture, {}, 1000, sent));
  CHECK(sent.has_value());
  fixture.dev.fails = true;
  fixture.dev.err = error::io_failure;
  bool passed_through = false;
  try {
    (void)testing::segmentation_cases::refuses(fixture, {}, 1000, sent);
  } catch (const vtr::io_failure&) {
    passed_through = true;
  }
  CHECK(passed_through);
}
