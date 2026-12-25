// Fuzz target: what an SD host controller reports while requests run. The input is played to
// four drivers over the register model: a memory card's (a two-block read, a two-block write,
// an R2 command, an R1b command) and an SDIO card's (CMD53 of 7 bytes, of 24 and of two
// blocks, with the card interrupt armed), each through the data port and with ADMA2. It
// supplies, per step, 32 status bits raised in the Normal and Error Interrupt Status (hostile:
// a Buffer Read Ready past the last block, a Transfer Complete before the data, any error at
// any time); four bytes that end in `p` are a fault of the controller instead (see
// `disturb`). Whatever the controller says, the driver may not append more than a lease holds,
// must complete every request (the run is bounded), must not touch the registers with anything
// but 32-bit accesses, and ends every DMA mapping but those of a lease that it keeps.
#include <vtr/sdhci/adma2.hpp>
#include <vtr/sdhci/testing/bounce_dma.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#include <vtr/sdio/protocol.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>

#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

using namespace vtr;

namespace {
using sdhci::testing::bounce_dma;
template <class Card>
using registers = typename sdhci::testing::sim_sdhci<Card>::space::bus_type;

struct waiter : sd::request {
  bool done = false;
  std::vector<std::byte> memory; // exactly what the request moves
};
void mark(sd::request& r) noexcept { static_cast<waiter&>(r).done = true; }
void require(bool holds) {
  if (!holds)
    std::abort();
}
// Time moves 1 ms per reading, so an inhibit wait ends within the bounded run.
struct step_clock {
  time::instant t{};
  time::instant now() noexcept {
    t += time::milliseconds(1);
    return t;
  }
};

void give_data(waiter& w, sd::data_direction way, std::uint32_t block_size, std::uint32_t blocks) {
  w.data = way;
  w.block_size = block_size;
  w.blocks = blocks;
  w.memory.resize(std::size_t{block_size} * blocks);
  w.buffer = lease::borrow(std::span(w.memory));
  if (way == sd::data_direction::write)
    w.buffer.append(block_size * blocks);
}

// A fault of the controller, by a letter: its resets stick, the next descriptor table is
// broken, or the next transfer ends after so many blocks. Any other is a quiet step.
template <class Model>
void disturb(Model& dev, std::uint8_t letter) {
  if (letter == 'S')
    dev.resets_stick = true;
  else if (letter == 'T')
    dev.break_next_table = true;
  else if (letter >= '0' && letter <= '2')
    dev.end_transfer_after = letter - '0';
}

// Steps in which nothing happens that end a run: more than the inhibit wait takes, at the
// step_clock's 1 ms each.
constexpr int idle_limit = 1000;
static_assert(sdhci::inhibit_limit < time::milliseconds(idle_limit));

template <class Host, class Model>
void run(Host& drv, Model& dev, std::span<waiter> all, std::span<const std::uint8_t> input) {
  for (auto& w : all) {
    w.on_complete = &mark;
    drv.submit(w);
  }
  int idle = 0; // steps in a row in which nothing happened
  for (int steps = 0; steps < 20000 && idle < idle_limit; ++steps) {
    ++idle;
    if (input.size() >= 4) {
      idle = 0;
      std::uint32_t word = 0;
      std::memcpy(&word, input.data(), 4);
      input = input.subspan(4);
      if (word >> 24 == 'p')
        disturb(dev, static_cast<std::uint8_t>(word));
      else
        dev.s.raise(sdhci::reg::interrupt_status::offset, word);
    }
    const bool moved = dev.step();
    if (drv.poll() || moved)
      idle = 0;
    bool done = true;
    for (auto& w : all)
      done &= w.done;
    if (done)
      break;
  }
}

void memory_requests(std::span<waiter, 4> out) {
  out[0].cmd = {sd::cmd::read_multiple_block, 0, sd::response_type::r1};
  give_data(out[0], sd::data_direction::read, 512, 2);
  out[1].cmd = {sd::cmd::write_multiple_block, 4, sd::response_type::r1};
  give_data(out[1], sd::data_direction::write, 512, 2);
  out[2].cmd = {sd::cmd::send_csd, 0, sd::response_type::r2};
  out[3].cmd = {sd::cmd::select_card, 0, sd::response_type::r1b};
}

void io_requests(std::span<waiter, 4> out) {
  constexpr auto counting = sdio::addressing::counting;
  const auto transfer = [](bool write, bool blocks, std::uint32_t count) {
    return sd::command{sdio::cmd::io_rw_extended,
                       sdio::extended(write, 1, blocks, counting, 0x100, count), sdio::r5};
  };
  out[0].cmd = transfer(false, false, 7);
  give_data(out[0], sd::data_direction::read, 7, 1);
  out[1].cmd = transfer(true, false, 24);
  give_data(out[1], sd::data_direction::write, 24, 1);
  out[2].cmd = transfer(false, true, 2);
  give_data(out[2], sd::data_direction::read, 64, 2);
  out[3].cmd = {sdio::cmd::io_rw_direct, sdio::direct_read(1, 0x20), sdio::r5};
}

// Selects the card and enables its function 1 with blocks of 64 bytes.
template <class Host, class Model>
void start_io(Host& drv, Model& dev, std::uint16_t address) {
  const auto send = [&](sd::command c) {
    waiter w;
    w.cmd = c;
    run(drv, dev, std::span(&w, 1), {});
    require(w.done && w.status.has_value());
  };
  for (std::uint32_t argument : {0u, 0x30'0000u, 0x30'0000u, 0x30'0000u, 0x30'0000u})
    send({sdio::cmd::io_send_op_cond, argument, sdio::r4});
  send({sd::cmd::send_relative_addr, 0, sd::response_type::r6});
  send({sd::cmd::select_card, std::uint32_t{address} << 16, sd::response_type::r1b});
  send({sdio::cmd::io_rw_direct, sdio::direct_write(0, 0x110, 64), sdio::r5}); // FBR 1
  send({sdio::cmd::io_rw_direct, sdio::direct_write(0, sdio::cccr::io_enable, 2), sdio::r5});
  for (int i = 0; i < 3; ++i)
    send({sdio::cmd::io_rw_direct, sdio::direct_read(0, sdio::cccr::io_ready), sdio::r5});
}

// One driver, of registers `Bus`, over a card. `Dma`: with ADMA2.
template <bool Dma, class Card>
void play(Card& card, std::span<const std::uint8_t> input) {
  constexpr bool io_card = std::is_same_v<Card, sdio::testing::sim_io_card>;
  using plain = registers<Card>;
  using moved = std::conditional_t<Dma, sdhci::adma2<plain, bounce_dma>, plain>;
  using slot = std::conditional_t<io_card, sdhci::sdio_slot<moved>, moved>;

  sdhci::testing::sim_options options;
  options.capabilities |= Dma ? sdhci::bits::cap_adma2 : 0;
  sdhci::testing::sim_sdhci<Card> dev(card, options);
  bounce_dma dma;
  dev.memory = &dma;
  alignas(8) std::array<std::byte, 8> table{};
  std::array<waiter, 4> all;
  step_clock clock;
  sdhci::host<slot> drv;
  moved bus;
  if constexpr (Dma)
    bus = moved(dev.bus(), dma, table);
  else
    bus = dev.bus();
  require(drv.init(slot(bus), time::clock_ref(clock)).has_value());
  if constexpr (io_card) {
    start_io(drv, dev, sdio::testing::card_options{}.address);
    io_requests(all);
    drv.arm_card_interrupt([](void*) noexcept {}, nullptr);
  } else {
    memory_requests(all);
  }
  run(drv, dev, all, input);
  drv.shutdown(); // whatever is left completes with closed
  for (auto& w : all) {
    require(w.done);
    require(w.buffer.empty() || w.buffer.size() <= w.memory.size());
  }
  require(dev.s.faults() == 0);
  require(dma.mismatched == 0);
  std::size_t kept = 0;
  if constexpr (Dma)
    kept = drv.dma_stats().kept;
  require(kept <= 1 && dma.maps.size() == 2 * kept); // its data and its table
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::span input(data, size);
  sd::testing::card_options options;
  options.power_up_polls = 0;
  {
    sd::testing::sim_card card(options);
    play<false>(card, input);
  }
  {
    sd::testing::sim_card card(options);
    play<true>(card, input);
  }
  {
    sdio::testing::sim_io_card card;
    play<false>(card, input);
  }
  {
    sdio::testing::sim_io_card card;
    play<true>(card, input);
  }
  return 0;
}
