// sdio against a card that its authors did not write: the commands and answers of a real
// SD8686 (SDIO 1.00, one Wi-Fi function) from its power-up to the end of its description, as
// a kernel's debug log shows them. The log was published on the libertas-dev mailing list
// ("Problems with SD8686 SDIO on HTC Shift", 2009-02-08,
// lists.infradead.org/pipermail/libertas-dev/2009-February/002239.html); the function's
// enabling is from the same author's second log there (2009-04-04, 2009-April/002370.html).
//
// The bus starts the card from the logged answers alone, and the simulated card, given the
// logged card's registers, answers the logged commands with the logged words.
#include "bus_fixture.hpp"

#include <algorithm>
#include <array>
#include <span>

using namespace vtr;
using namespace sdio::testing;

namespace {

struct exchange {
  std::uint8_t index;
  std::uint32_t argument, word;
};

// In the log's order, but for the description's bytes, which are below.
constexpr exchange log_start[] = {
    {5, 0x0000'0000, 0x90ff'8000},  {5, 0x0030'0000, 0x9030'0000},  {3, 0x0000'0000, 0x0001'1e00},
    {7, 0x0001'0000, 0x0000'1e00},  {52, 0x0000'0000, 0x0000'1000}, // CCCR 1.00, SDIO 1.00
    {52, 0x0000'1000, 0x0000'1003},                                 // capability
    {52, 0x0000'1200, 0x0000'1000}, {52, 0x0000'1400, 0x0000'1080}, {52, 0x0000'1600, 0x0000'1000},
};
constexpr exchange log_function[] = {
    {52, 0x0000'0e00, 0x0000'1000}, {52, 0x8000'0e02, 0x0000'1002}, // four data lines
    {52, 0x0002'0000, 0x0000'1007},                                 // function 1: WLAN
    {52, 0x0002'1200, 0x0000'1080}, {52, 0x0002'1400, 0x0000'1080}, {52, 0x0002'1600, 0x0000'1000},
};
constexpr exchange log_enable[] = {
    {52, 0x8002'2000, 0x0000'1000}, {52, 0x8002'2201, 0x0000'1001}, // blocks of 256 bytes
    {52, 0x0000'0400, 0x0000'1000}, {52, 0x8000'0402, 0x0000'1002}, // enable function 1
    {52, 0x0000'0600, 0x0000'1002},                                 // it is ready
    {52, 0x0000'0800, 0x0000'1000}, {52, 0x8000'0803, 0x0000'1003}, // and may interrupt
    {52, 0x0000'0a00, 0x0000'1000},                                 // no interrupt is pending
};

// The bytes read one by one from 08000h (the card's chain) and 08080h (function 1's).
constexpr std::uint32_t card_chain_at = 0x8000, function_chain_at = 0x8080;
constexpr std::uint8_t card_chain[] = {0x15, 0x1f, 0x01, 0x00, 'M',  'a',  'r',  'v',  'e',  'l',
                                       'l',  0x00, '8',  '0',  '2',  '.',  '1',  '1',  ' ',  'S',
                                       'D',  'I',  'O',  ' ',  'I',  'D',  ':',  ' ',  '0',  'B',
                                       0x00, 0x00, 0xff, 0x20, 0x04, 0xdf, 0x02, 0x03, 0x91, 0x21,
                                       0x02, 0x0c, 0x00, 0x22, 0x04, 0x00, 0x00, 0x01, 0x32, 0xff};
constexpr std::uint8_t function_chain[] = {
    0x21, 0x02, 0x0c, 0x00, 0x22, 0x1c, 0x01, 0x01, 0x10, 0, 0, 0, 0, 0, 0, 0, 0,   0,
    0,    0x01, 0,    0,    0,    0,    0,    0,    0,    0, 0, 0, 0, 0, 0, 0, 0xff};
static_assert(sizeof(card_chain) == 0x32 && sizeof(function_chain) == 0x23);

// The bus's own write of the bus width also turns the pull-up on DAT3 off, which the log's
// host did not: the one answer here that is not from the log.
constexpr std::uint32_t own_width = 0x8000'0e82;

// A controller whose card answers a logged command with its logged word, and nothing else.
class logged_host {
public:
  std::vector<sd::command> unknown; // what the log has no answer for

  bool card_present() const noexcept { return true; }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept { return hz; }
  io::result<void> set_bus_width(std::uint8_t) noexcept { return {}; }
  void arm_card_interrupt(sdio::interrupt_fn, void*) noexcept {}
  void disarm_card_interrupt() noexcept {}
  void submit(sd::request& r) noexcept { queue_.push_back(r); }
  bool poll() noexcept {
    if (queue_.empty())
      return false;
    sd::request& r = *queue_.pop_front();
    r.response = {};
    r.status = std::unexpected(io::error::timed_out);
    if (const auto word = answer(r.cmd)) {
      r.response[0] = *word;
      r.status = {};
    } else if (r.cmd.response == sd::response_type::none) {
      r.status = {};
    } else {
      unknown.push_back(r.cmd);
    }
    r.on_complete(r);
    return true;
  }

private:
  static std::optional<std::uint32_t> answer(const sd::command& c) noexcept {
    for (const std::span<const exchange> part :
         {std::span<const exchange>(log_start), std::span<const exchange>(log_function)})
      for (const exchange& e : part)
        if (e.index == c.index && e.argument == c.argument)
          return e.word;
    if (c.index == 52 && c.argument == own_width)
      return 0x1082;
    if (c.index != 52 || (c.argument & 0xfc00'01ff) != 0) // a read of function 0's bytes
      return std::nullopt;
    const std::uint32_t at = c.argument >> 9;
    if (at >= card_chain_at && at < card_chain_at + sizeof(card_chain))
      return 0x1000u | card_chain[at - card_chain_at];
    if (at >= function_chain_at && at < function_chain_at + sizeof(function_chain))
      return 0x1000u | function_chain[at - function_chain_at];
    return std::nullopt;
  }

  intrusive_list<sd::request> queue_;
};
static_assert(sdio::host_controller<logged_host>);

task<void> start(sdio::bus<logged_host>& bus, ending& out) {
  try {
    out.canceled = !co_await bus.start(io::cancel_token{});
  } catch (const failure& e) {
    out = {.kind = io::testing::kind_of(e), .code = e.code()};
  }
  out.finished = true;
}

} // namespace

TEST_CASE("the bus starts a real card from the answers that a log of it shows") {
  logged_host host;
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  sdio::bus<logged_host> bus(ex, host);
  ending end;
  start_detached(start(bus, end));
  for (int i = 0; i < 10'000 && !end.finished; ++i) {
    ex.run_ready(64);
    host.poll();
  }
  REQUIRE(end == good);
  const sdio::card_info& card = bus.info();
  CHECK_EQ(card.manufacturer, 0x02df); // Marvell
  CHECK_EQ(card.product, 0x9103);
  CHECK_EQ(int{card.revision}, 0);
  CHECK_EQ(int{card.capability}, 3);
  CHECK_EQ(int{card.bus_width}, 4);
  CHECK_EQ(card.clock_hz, 25'000'000u);
  CHECK(!card.memory);
  CHECK(card.functions[1].present);
  CHECK(!card.functions[2].present);
  CHECK_EQ(int{card.functions[1].interface}, 7); // SDIO WLAN
  CHECK_EQ(card.functions[1].max_block_size, 256);
  // The bus asked nothing else that the log does not answer, but for the reset before it.
  REQUIRE(host.unknown.size() == 1u);
  CHECK_EQ(host.unknown.front().argument, 0x8000'0c08u);
}

TEST_CASE("the simulated card answers a real card's log as that card did") {
  sim_io_card card({.functions = 1,
                    .power_up_polls = 0,
                    .address = 1,
                    .capability = 3,
                    .max_block_size = {0, 256}});
  std::ranges::copy(card_chain, card.common.begin() + card_chain_at);
  std::ranges::copy(function_chain, card.common.begin() + function_chain_at);
  card.cis_at[0] = card_chain_at;
  card.cis_at[1] = function_chain_at;
  card.power_cycle();
  card.common[sdio::cccr::revision] = 0;
  card.common[sdio::fbr::base(1)] = 7;
  card.functions[1].ready_polls = 0;

  const auto replay = [&](std::span<const exchange> part) {
    for (const exchange& e : part) {
      const sd::testing::reply r =
          card.command({.index = e.index, .argument = e.argument, .response = sdio::r5});
      CHECK(r.answered);
      CHECK_EQ(r.words[0], e.word);
    }
  };
  replay(log_start);
  replay(log_function);
  replay(log_enable);
  CHECK(card.violations.empty());
}
