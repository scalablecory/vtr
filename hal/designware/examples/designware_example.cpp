// A DW_apb_i2c controller over its register model: start (the block checked, its FIFOs
// read), attach a device at 0x50, and a write-then-read of its register 0x10, run polled in
// virtual time. On a board the bus is the block's MMIO (or RP1's BAR window, rp1::i2c_block)
// and poll() runs on the block's interrupt.
#include <cstdio>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/i2c_model.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

using vtr::designware::testing::i2c_model;

// A register file: a write sets the pointer, then stores; a read returns from the pointer.
class registers final : public vtr::i2c::sim::target {
public:
  bool start(bool read) noexcept override {
    first_ = !read;
    return true;
  }
  bool write(std::uint8_t b) noexcept override {
    if (first_)
      at_ = b;
    else
      mem_[at_++] = b;
    first_ = false;
    return true;
  }
  std::uint8_t read(bool) noexcept override { return mem_[at_++]; }
  std::uint8_t mem_[256]{};

private:
  bool first_ = false;
  std::uint8_t at_ = 0;
};

template <class D>
vtr::task<void> read_reg(D& d, vtr::lease buf, vtr::i2c::completion& out) {
  out = co_await d.transfer(std::move(buf), vtr::i2c::message::write_read(1, 2));
}

} // namespace

int main() {
  i2c_model model;
  registers dev;
  dev.mem_[0x10] = 0x12;
  dev.mem_[0x11] = 0x34;
  model.connect(0x50, dev);
  vtr::designware::i2c_controller<i2c_model::bus, vtr::designware::testing::vclock> i2c(
      i2c_model::bus(model), model.clock, {.clock_hz = 200'000'000, .max_hz = 400'000});
  if (!i2c.start())
    return 1;
  auto d = i2c.attach({vtr::i2c::address::seven(0x50), 400'000});
  if (!d)
    return 1;
  vtr::fixed_buffer_pool<16, 1> pool;
  vtr::lease buf = pool.try_acquire();
  auto s = buf.append(3);
  s[0] = std::byte{0x10};
  vtr::i2c::completion c;
  if (!vtr::designware::testing::drive(i2c, model, read_reg(*d, std::move(buf), c)) || !c.status)
    return 1;
  std::printf("register 0x10 of 0x50: %02x %02x at %u Hz\n",
              static_cast<unsigned>(c.buffer.bytes()[1]),
              static_cast<unsigned>(c.buffer.bytes()[2]), d->clock_hz());
  return c.buffer.bytes()[1] == std::byte{0x12} && c.buffer.bytes()[2] == std::byte{0x34} ? 0 : 1;
}
