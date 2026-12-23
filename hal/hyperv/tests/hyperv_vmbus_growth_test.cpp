// The bus's own memory: slots for offers and shared memory beyond those the caller gives,
// taken a page at a time, and what happens when there is none.
#include "vmbus_fixture.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using model::bus_fixture;
using model::said;

namespace {

const std::string ok = "ok";
using offer_table = hyperv::detail::slot_table<hyperv::offer_slot>;
using share_table = hyperv::detail::slot_table<hyperv::gpadl_slot>;

// Pages for the bus, at most `most` at a time. Counts those it has.
struct counted_pages {
  std::size_t most;
  std::size_t held = 0;
  io::op_page_source source() noexcept {
    return {this,
            [](void* self, std::size_t bytes) noexcept -> void* {
              auto& from = *static_cast<counted_pages*>(self);
              CHECK_EQ(bytes, sizeof(hyperv::page));
              if (from.held == from.most)
                return nullptr;
              ++from.held;
              return new hyperv::page;
            },
            [](void* self, void* memory, std::size_t) noexcept {
              --static_cast<counted_pages*>(self)->held;
              delete static_cast<hyperv::page*>(memory);
            }};
  }
};

// A bus with so many slots of the caller's, and `pages` for more.
template <std::size_t Offers, std::size_t Gpadls>
struct growing_fixture : bus_fixture<Offers, Gpadls> {
  explicit growing_fixture(counted_pages& pages) {
    this->bus.emplace(this->ex, this->host, this->synic, this->offers, this->gpadls,
                      pages.source());
  }
};

// `count` devices, none with the same instance; they stay where they are.
std::deque<model::host_device> devices(std::size_t count) {
  std::deque<model::host_device> made;
  for (std::size_t i = 0; i < count; ++i) {
    made.push_back(model::echo_device(static_cast<std::uint8_t>(i)));
    made.back().instance.bytes[1] = static_cast<std::uint8_t>(i >> 8);
  }
  return made;
}

// How many offers of the devices' class the bus knows.
unsigned known(const hyperv::vmbus& bus) {
  unsigned count = 0;
  while (bus.find_offer(model::echo_class, count))
    ++count;
  return count;
}

} // namespace

TEST_CASE("offers beyond the caller's slots are remembered in pages the bus takes") {
  const std::size_t count = 2 + 2 * offer_table::per_page + 1; // into a third page
  counted_pages pages{8};
  auto all = devices(count);
  {
    growing_fixture<2, 1> f(pages);
    for (auto& device : all)
      f.host.add(device);
    CHECK_EQ(f.connect(), ok);
    CHECK_EQ(known(*f.bus), count);
    CHECK_EQ(f.bus->offers_dropped(), 0u);
    CHECK_EQ(pages.held, 3u);
    // Each is as good as the first.
    for (unsigned i = 0; i < count; i += 7) {
      hyperv::vmbus_channel channel(f.ex);
      const auto offer = f.bus->find_offer(model::echo_class, i);
      REQUIRE(offer.has_value());
      CHECK_EQ(f.open(channel, *offer), ok);
      CHECK_EQ(f.close(channel), ok);
    }
  }
  CHECK_EQ(pages.held, 0u);
}

TEST_CASE("a bus given no slots at all takes them from its pages") {
  counted_pages pages{2};
  auto all = devices(1);
  {
    growing_fixture<0, 0> f(pages);
    CHECK_EQ(pages.held, 0u); // none before there is something to remember
    f.host.add(all.front());
    CHECK_EQ(f.connect(), ok);
    CHECK_EQ(pages.held, 1u);
    hyperv::vmbus_channel channel(f.ex);
    const auto offer = f.bus->find_offer(model::echo_class);
    REQUIRE(offer.has_value());
    CHECK_EQ(f.open(channel, *offer), ok);
    CHECK_EQ(pages.held, 2u);
    CHECK_EQ(f.close(channel), ok);
  }
  CHECK_EQ(pages.held, 0u);
}

TEST_CASE("offers there is no memory for are dropped and counted, and the others kept") {
  const std::size_t room = 2 + offer_table::per_page;
  counted_pages pages{1};
  auto all = devices(room + 5);
  growing_fixture<2, 1> f(pages);
  for (auto& device : all)
    f.host.add(device);
  CHECK_EQ(f.connect(), ok);
  CHECK_EQ(known(*f.bus), room);
  CHECK_EQ(f.bus->offers_dropped(), 5u);
}

TEST_CASE("the slot of a withdrawn offer is used again before more memory is taken") {
  counted_pages pages{1};
  auto all = devices(2 + offer_table::per_page); // all there is room for
  growing_fixture<2, 1> f(pages);
  for (auto& device : all)
    f.host.add(device);
  CHECK_EQ(f.connect(), ok);
  for (int round = 0; round < 3; ++round) {
    f.host.rescind(all.back());
    f.pass(time::seconds(2));
    CHECK_EQ(known(*f.bus), all.size() - 1);
    f.host.add(all.back());
    f.pass(time::milliseconds(1));
    CHECK_EQ(known(*f.bus), all.size());
  }
  CHECK_EQ(f.bus->offers_dropped(), 0u);
}

TEST_CASE("memory beyond the caller's slots is shared, and refused when none is left for a slot") {
  const std::size_t room = 1 + share_table::per_page;
  counted_pages pages{1};
  auto all = devices(1);
  growing_fixture<2, 1> f(pages);
  f.host.add(all.front());
  const auto offer = f.offered();
  std::vector<std::uint32_t> ids;
  for (std::size_t i = 0; i < room; ++i) {
    REQUIRE(f.share(offer, f.memory.take(1)) == ok);
    CHECK(std::ranges::find(ids, f.shared) == ids.end());
    ids.push_back(f.shared);
  }
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::too_many_shares));
  CHECK_EQ(f.memory.out, static_cast<int>(room)); // the refused one came back
  for (const std::uint32_t id : ids)
    CHECK_EQ(f.unshare(id), ok);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  CHECK_EQ(f.unshare(f.shared), ok);
}
