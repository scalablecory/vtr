// machine::testing::host_dma, the domain that drivers' tests use: it finds what a driver does wrong
// with a mapping, and has the faults that a test asks for.
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using machine::dma_direction;
using machine::dma_error;
using machine::testing::host_dma;

namespace {
using block = std::array<std::byte, 64>;
} // namespace

TEST_CASE("host dma: a mapping is given back as it was taken, or it is a mismatch") {
  alignas(64) block bytes{};
  const lease held = lease::borrow(bytes);
  host_dma dma;
  CHECK_EQ(dma.map(held, dma_direction::to_device).value().value,
           host_dma::address_of(bytes.data()).value);
  CHECK_EQ(dma.live, 1);
  dma.unmap(held, dma_direction::to_device);
  CHECK_EQ(dma.live, 0);
  CHECK_EQ(dma.mismatched, 0);
  (void)dma.map(held, dma_direction::to_device);
  (void)dma.map(held, dma_direction::to_device); // twice
  CHECK_EQ(dma.mismatched, 1);
  dma.unmap(held, dma_direction::from_device); // the other direction
  CHECK_EQ(dma.mismatched, 2);
  dma.unmap(held, dma_direction::to_device); // not mapped any more
  CHECK_EQ(dma.mismatched, 3);

  const std::span<const std::byte> ring(bytes);
  CHECK(dma.map_static(ring).has_value());
  CHECK_EQ(dma.live_static, 1);
  dma.unmap_static(ring.first(32)); // a part of it
  CHECK_EQ(dma.mismatched, 4);
  CHECK_EQ(dma.live_static, 0);
}

TEST_CASE("host dma: a device reaches the bytes of one mapping, in its direction") {
  alignas(64) block bytes{}, rings{};
  const lease held = lease::borrow(bytes);
  host_dma dma;
  CHECK(!dma.covers(bytes.data(), 1, dma_direction::to_device));
  (void)dma.map(held, dma_direction::to_device);
  CHECK(dma.covers(bytes.data(), 64, dma_direction::to_device));
  CHECK(dma.covers(bytes.data() + 63, 1, dma_direction::to_device));
  CHECK(!dma.covers(bytes.data() + 63, 2, dma_direction::to_device));
  CHECK(!dma.covers(bytes.data(), 64, dma_direction::from_device));
  CHECK(!dma.covers_static(bytes.data(), 1));
  dma.unmap(held, dma_direction::to_device);
  (void)dma.map(held, dma_direction::both);
  CHECK(dma.covers(bytes.data(), 64, dma_direction::from_device));
  dma.unmap(held, dma_direction::both);
  (void)dma.map_static(rings);
  CHECK(dma.covers(rings.data(), 64, dma_direction::from_device)); // memory for both sides
  CHECK(dma.covers_static(rings.data() + 63, 1));
  CHECK(!dma.covers_static(rings.data() + 63, 2));
  dma.unmap_static(rings);
}

TEST_CASE("host dma: the faults that a test asks for") {
  alignas(64) block bytes{}, more{};
  const lease held = lease::borrow(bytes), other = lease::borrow(more);
  host_dma dma;
  dma.capacity = 1;
  dma.lease_bias = 0x1000;
  dma.static_bias = 0x2000;
  int turns = 0;
  dma.on_map = [](void* count) { ++*static_cast<int*>(count); };
  dma.on_map_ctx = &turns;
  const auto first = dma.map(held, dma_direction::both);
  CHECK_EQ(first.value().value, host_dma::address_of(bytes.data()).value + 0x1000);
  const auto second = dma.map(other, dma_direction::both);
  REQUIRE(!second.has_value());
  CHECK(second.error() == dma_error::exhausted);
  CHECK_EQ(dma.refused, 1);
  CHECK_EQ(turns, 2);
  CHECK_EQ(dma.map_static(more).value().value, host_dma::address_of(more.data()).value + 0x2000);
  dma.refuse_static = true;
  const auto third = dma.map_static(bytes);
  REQUIRE(!third.has_value());
  CHECK(third.error() == dma_error::unaddressable);
  dma.unmap(held, dma_direction::both);
}

TEST_CASE("host dma: with `bounce` a device sees a copy, and what it leaves alone is lost") {
  alignas(64) block bytes{};
  bytes[0] = std::byte{1};
  const lease held = lease::borrow(bytes);
  host_dma dma;
  dma.bounce = true;
  const auto out = dma.map(held, dma_direction::to_device);
  const auto* seen = reinterpret_cast<std::byte*>(out.value().value);
  CHECK(seen != bytes.data());
  CHECK(*seen == std::byte{1});
  dma.unmap(held, dma_direction::to_device);
  CHECK(bytes[0] == std::byte{1});
  const auto in = dma.map(held, dma_direction::from_device);
  *reinterpret_cast<std::byte*>(in.value().value) = std::byte{7};
  CHECK(bytes[0] == std::byte{1}); // not before it is given back
  dma.unmap(held, dma_direction::from_device);
  CHECK(bytes[0] == std::byte{7});
  CHECK(bytes[1] == std::byte{0xd3}); // the device did not write it
}
