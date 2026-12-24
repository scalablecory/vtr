// Counts a machine's starts in one block of a card, without a file system, and leaves a card alone
// that is not prepared for it. The slot and the card are models.
#include "slot_bench.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/sd/card.hpp>

namespace {

// guide: count
using card_type = vtr::sd::card<bench::driver, vtr::exec::executor>;

// What our block holds. The mark tells it from a block that somebody else wrote.
struct starts {
  std::uint32_t mark = 0x54524154, count = 0;
};

// Adds one to the count in block `at`, and returns it. 0: the block is not ours, or the card is
// busy with another request. A card that fails throws vtr::failure.
vtr::task<std::uint32_t> count_start(card_type& card, std::uint64_t at) {
  vtr::static_storage<vtr::sd::block_bytes> block{}; // aligned as the controller wants it
  const auto got = co_await card.read_blocks(at, 1, block.borrow());
  if (!got.status)
    co_return 0;
  starts now;
  std::memcpy(&now, block.bytes, sizeof(now));
  if (now.mark != starts{}.mark)
    co_return 0;

  ++now.count;
  std::memcpy(block.bytes, &now, sizeof(now));
  vtr::lease bytes = block.borrow();
  bytes.commit(bytes.tailroom()); // the whole block is to be written
  const auto put = co_await card.write_blocks(at, std::move(bytes));
  co_return put.status ? now.count : 0;
}
// guide: end

vtr::task<void> start(bench& on) {
  card_type card(on.host, on.loop);
  const auto met = co_await card.init({});
  if (!met)
    co_return;
  try {
    const std::uint32_t number = co_await count_start(card, 100);
    if (number != 0)
      std::printf("start number %u\n", number);
    else
      std::puts("not counted: the block is not ours");
  } catch (const vtr::failure& failed) {
    std::printf("the card: %s\n", failed.what());
  }
}

} // namespace

int main() {
  slot_model slot; // its card holds something else
  std::memset(slot.card.block(100).data(), 0x77, vtr::sd::block_bytes);
  const starts none;
  for (int i = 0; i < 3; ++i) {
    if (i == 1) // now a person has prepared the card, at a PC
      std::memcpy(slot.card.block(100).data(), &none, sizeof(none));
    bench on{.slot = slot};
    if (!on.start())
      return 1;
    on.run(start(on));
  }
}
