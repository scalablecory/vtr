// The controllers' own cost per transfer over the register models, polled in virtual time
// (the models' cost included; on a board each register access is a bus round trip, about
// 2 us over RP1's PCIe link): a 32-byte I²C write at 400 kHz and a 64-word SPI exchange on a
// GPIO select.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/i2c_model.hpp>
#include <vtr/designware/testing/ssi_model.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/testing/contract.hpp>

namespace {

namespace dw = vtr::designware;
using dw::testing::i2c_model;
using dw::testing::ssi_model;
using dw::testing::vclock;

struct one_select {
  ssi_model* model;
  [[nodiscard]] std::uint32_t count() const noexcept { return 1; }
  void drive(std::uint32_t i, bool level) noexcept { model->drive_cs(i, level); }
};

template <class D, class M, class C>
vtr::task<void> send(D& d, vtr::lease buf, M msg, C& out) {
  out = co_await d.transfer(std::move(buf), msg);
}

} // namespace

BENCHMARK("designware: a 32-byte I2C write, polled", n) {
  i2c_model m;
  vtr::i2c::testing::recorder t;
  m.connect(0x50, t);
  dw::i2c_controller<i2c_model::bus, vclock> c(i2c_model::bus(m), m.clock,
                                               {.clock_hz = 200'000'000, .max_hz = 400'000});
  (void)c.start();
  auto d = c.attach({vtr::i2c::address::seven(0x50), 400'000});
  vtr::fixed_buffer_pool<64, 2> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease buf = pool.try_acquire();
    (void)buf.append(32);
    vtr::i2c::completion out;
    (void)dw::testing::drive(c, m, send(*d, std::move(buf), vtr::i2c::message::write(32), out));
  }
}

BENCHMARK("designware: a 64-word SPI exchange on a GPIO select, polled", n) {
  ssi_model m;
  vtr::spi::testing::recorder t;
  m.connect_gpio(0, t);
  dw::ssi_controller<ssi_model::bus, vclock, one_select> c(
      ssi_model::bus(m), m.clock, {.clock_hz = 200'000'000}, one_select{&m});
  (void)c.start();
  auto d = c.attach({.chip_select = 0, .max_hz = 50'000'000});
  vtr::fixed_buffer_pool<64, 2> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease buf = pool.try_acquire();
    (void)buf.append(64);
    vtr::spi::completion out;
    (void)dw::testing::drive(c, m, send(*d, std::move(buf), vtr::spi::message::exchange(64), out));
  }
}

VTR_BENCH_MAIN
