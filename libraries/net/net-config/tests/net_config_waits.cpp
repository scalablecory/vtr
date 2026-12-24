// net_config_test: the waits that the address objects share (detail/address_waits.hpp), over an
// object whose address the test sets by hand.
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/net_config/detail/address_waits.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::address_state;
using net::address_trouble;
using net::testing::office;
using time::seconds;

namespace {

const auto first = io::ipv4_address::from_octets(10, 0, 0, 1);
const auto second = io::ipv4_address::from_octets(10, 0, 0, 2);

struct by_hand : net::detail::address_waits<by_hand, address_state> {
  using waits = net::detail::address_waits<by_hand, address_state>;
  struct config {
    [[nodiscard]] bool valid() const { return true; }
  };
  explicit by_hand(exec::executor& loop) : waits(loop, config{}) {}
  void set(io::ipv4_address address) {
    state.address = address;
    net::detail::wake_all(changed());
  }
  void set_trouble(address_trouble trouble) {
    state.trouble = trouble;
    net::detail::wake_all(changed());
  }
  [[nodiscard]] address_state now() const { return state; }
  task<void> run(io::cancel_token stop) {
    const running until_the_end(*this);
    (void)co_await loop().sleep_for(seconds(1000), stop);
    if (fails)
      raise<out_of_space>(errc::no_space);
  }
  address_state state{};
  bool fails = false;
};

struct seen_address {
  std::optional<io::outcome<io::ipv4_address>> result;
  time::instant at{};
};
task<void> wait(by_hand& address, exec::executor& loop, io::cancel_token stop, seen_address& out) {
  out.result = co_await address.wait_for_address(stop);
  out.at = loop.now();
}
task<void> wait_at_most(by_hand& address, time::duration limit, io::cancel_token stop,
                        seen_address& out) {
  out.result = co_await address.wait_for_address(limit, stop);
}
struct seen_change {
  std::optional<io::outcome<address_state>> result;
};
task<void> wait_change(by_hand& address, address_state seen, io::cancel_token stop,
                       seen_change& out) {
  out.result = co_await address.wait_for_change(seen, stop);
}
task<void> run(by_hand& address, io::cancel_token stop, bool* threw = nullptr) {
  bool failed = false;
  try {
    co_await address.run(stop);
  } catch (const out_of_space&) {
    failed = true;
  }
  if (threw != nullptr)
    *threw = failed;
}

template <class Result>
bool canceled(const std::optional<Result>& result) {
  return result && !*result && result->error() == io::error::canceled;
}

} // namespace

TEST_CASE("net-config: any number of tasks wait for one address, and all get it") {
  office office;
  by_hand address(office.loop);
  seen_address early, late;
  office.loop.spawn(wait(address, office.loop, {}, early));
  office.run_for(seconds(1));
  office.loop.spawn(wait(address, office.loop, {}, late));
  office.run_for(seconds(1));
  CHECK(!early.result);
  address.set(first);
  REQUIRE(office.run_to_the_end());
  REQUIRE(early.result && *early.result);
  REQUIRE(late.result && *late.result);
  CHECK(**early.result == first);
  CHECK(**late.result == first);
  // One that comes when there is an address waits for nothing.
  seen_address third;
  office.loop.spawn(wait(address, office.loop, {}, third));
  REQUIRE(office.run_to_the_end());
  CHECK(third.result && *third.result && **third.result == first);
}

TEST_CASE("net-config: a wait for an address says whether its limit or its token ended it") {
  office office;
  by_hand address(office.loop);
  io::cancel_source stop;
  seen_address limited, stopped, both;
  office.loop.spawn(wait_at_most(address, seconds(5), {}, limited));
  office.loop.spawn(wait(address, office.loop, stop.token(), stopped));
  office.loop.spawn(wait_at_most(address, seconds(60), stop.token(), both));
  office.run_for(seconds(4));
  CHECK(!limited.result);
  office.run_for(seconds(2));
  REQUIRE(limited.result.has_value());
  REQUIRE(!*limited.result);
  CHECK(limited.result->error() == io::error::timed_out);
  CHECK(!stopped.result);
  stop.request_cancel();
  REQUIRE(office.run_to_the_end());
  CHECK(canceled(stopped.result));
  CHECK(canceled(both.result));
}

TEST_CASE("net-config: a change between two waits is not lost, and one undone is not told") {
  office office;
  by_hand address(office.loop);
  const address_state seen = address.now();
  address.set(first); // nobody waits
  seen_change change;
  office.loop.spawn(wait_change(address, seen, {}, change));
  REQUIRE(office.run_to_the_end());
  REQUIRE(change.result && *change.result);
  CHECK((*change.result)->address == first);

  seen_change next;
  office.loop.spawn(wait_change(address, **change.result, {}, next));
  office.run_for(seconds(1));
  address.set(second);
  address.set(first); // before the waiter has run
  office.run_for(seconds(1));
  CHECK(!next.result);
  address.set_trouble(address_trouble::silence); // another part than the address
  REQUIRE(office.run_to_the_end());
  REQUIRE(next.result && *next.result);
  CHECK((*next.result)->trouble == address_trouble::silence);
}

TEST_CASE("net-config: the end of run() ends every wait, by an exception too") {
  for (const bool fails : {false, true}) {
    office office;
    by_hand address(office.loop);
    address.fails = fails;
    seen_address before, after;
    seen_change change, last;
    bool threw = false;
    io::cancel_source stop;
    office.loop.spawn(wait(address, office.loop, {}, before)); // before run() has begun
    office.loop.spawn(run(address, stop.token(), &threw));
    office.loop.spawn(wait_change(address, address.now(), {}, change));
    office.run_for(seconds(10));
    CHECK(!before.result);
    stop.request_cancel();
    REQUIRE(office.run_to_the_end());
    CHECK_EQ(threw, fails);
    CHECK(canceled(before.result));
    CHECK(canceled(change.result));
    // Who comes later does not wait either, but is told of a change first.
    office.loop.spawn(wait(address, office.loop, {}, after));
    address_state other = address.now();
    other.from_server = true;
    office.loop.spawn(wait_change(address, other, {}, last));
    REQUIRE(office.run_to_the_end());
    CHECK(canceled(after.result));
    CHECK(last.result && *last.result && **last.result == address.now());
  }
}

TEST_CASE("net-config: a wait begun in a second run() lasts as long as that one") {
  office office;
  by_hand address(office.loop);
  io::cancel_source one, two;
  office.loop.spawn(run(address, one.token()));
  office.run_for(seconds(1));
  one.request_cancel();
  REQUIRE(office.run_to_the_end());
  office.loop.spawn(run(address, two.token()));
  office.run_for(seconds(1));
  seen_address waiting;
  office.loop.spawn(wait(address, office.loop, {}, waiting));
  office.run_for(seconds(1));
  CHECK(!waiting.result);
  two.request_cancel();
  REQUIRE(office.run_to_the_end());
  CHECK(canceled(waiting.result));
}
