// Fuzz target: everything a USB stick sends. An even first byte reads the rest as a
// configuration (find_storage), a command status, and INQUIRY, sense, capacity and mode data.
// An odd one runs usb::msc::disk over the simulated stick with each of its packets changed as
// the input says: passed on, stalled, not answered, broken, cut, or with bytes of the input in
// its place. The disk must end every request, keep to its geometry, give every buffer back, and
// say it read only what it was asked for.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/block.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

namespace {

using namespace vtr;
using usb::testing::reply;

void require(bool holds) {
  if (!holds)
    std::abort();
}

void parse(std::span<const std::byte> in) {
  if (const auto f = usb::msc::find_storage(in))
    require(f->in.dir() == usb::direction::in && f->out.dir() == usb::direction::out &&
            f->in.max_packet != 0 && f->out.max_packet != 0);
  if (const auto s = usb::msc::parse_status(in)) {
    require(in.size() == usb::msc::status_bytes);
    if (usb::msc::answers(*s, 7, 512))
      require(s->tag == 7 && s->residue <= 512 && s->status <= 1);
  }
  (void)usb::scsi::parse_sense(in);
  if (const auto id = usb::scsi::parse_inquiry(in))
    require(id->vendor.back() == 0 && id->product.back() == 0);
  for (const auto& c : {usb::scsi::parse_capacity_10(in), usb::scsi::parse_capacity_16(in)})
    if (c && usb::scsi::usable(*c))
      require(c->blocks * c->block_size / c->block_size == c->blocks);
  (void)usb::scsi::parse_write_protect(in);
}

// The input, a byte at a time; zeros after its end.
struct script {
  std::span<const std::byte> left;
  std::uint8_t next() {
    if (left.empty())
      return 0;
    const auto b = std::to_integer<std::uint8_t>(left.front());
    left = left.subspan(1);
    return b;
  }
};

class hostile_stick : public usb::testing::storage_model {
public:
  using storage_model::storage_model;
  script* input = nullptr;
  std::optional<reply> forced(std::uint8_t how) {
    switch (how) {
    case 1:
      return reply::stall;
    case 2:
      return reply::nak;
    case 3:
      return reply::error;
    default:
      return std::nullopt;
    }
  }
  reply in(std::uint8_t ep, std::size_t max, usb::testing::bytes& data) override {
    const std::uint8_t how = input->next() % 8;
    if (const auto r = forced(how))
      return *r;
    const reply r = storage_model::in(ep, max, data);
    if (r != reply::ack)
      return r;
    if (how == 4) // some of its bytes, from the input
      for (std::uint8_t n = input->next() % 8; n > 0 && !data.empty(); --n)
        data[input->next() % data.size()] = std::byte{input->next()};
    if (how == 5)
      data.resize(data.size() * input->next() / 256);
    if (how == 6)
      data.resize(input->next() * max / 128); // up to twice a packet
    return r;
  }
  reply out(std::uint8_t ep, std::span<const std::byte> packet) override {
    const auto r = forced(input->next() % 16);
    return r ? *r : storage_model::out(ep, packet);
  }

protected:
  reply class_request(const usb::setup_packet& s, std::span<const std::byte> out,
                      usb::testing::bytes& in) override {
    const std::uint8_t how = input->next() % 8;
    if (how == 1)
      return reply::stall;
    const reply r = storage_model::class_request(s, out, in);
    if (how == 4)
      for (auto& b : in)
        b = std::byte{input->next()};
    return r;
  }
};

struct bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  ~bed() { hc.shutdown(); }
  // Every wait has a limit, so each task ends.
  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int spins = 0; !hook.done; ++spins) {
      require(spins < 1'000'000);
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      require(ex.next_timer() != time::instant::max());
      world.wait(ex.next_timer());
    }
  }
};

using disk_t = usb::msc::disk<usb::testing::sim_host, exec::executor>;

task<void> use(disk_t& drive, usb::device& d, usb::msc::storage_function f,
               usb::testing::storage_buffers& buffers) {
  auto up = co_await drive.start(d, f, {});
  if (!up)
    up = co_await drive.find_medium({});
  if (!up)
    co_return;
  const auto g = drive.geometry();
  require(io::valid_geometry(g) && drive.ready());
  for (int round = 0; round < 3; ++round) {
    try {
      const auto r =
          co_await drive.read_blocks(static_cast<std::uint64_t>(round), 2, buffers.take());
      require(!r.status || (*r.status == 2 * g.block_size && r.buffer.size() == 2 * g.block_size));
    } catch (const vtr::failure&) {
    }
    lease data = buffers.take();
    data.append(g.block_size);
    try {
      const auto r = co_await drive.write_blocks(0, std::move(data), {}, io::block_write::fua);
      require(!r.status || *r.status == g.block_size);
    } catch (const vtr::failure&) {
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  if ((data[0] & 1) == 0) {
    parse(in.subspan(1));
    return 0;
  }
  script input{in.subspan(1)};
  usb::testing::storage_options shape;
  shape.blocks = 64;
  if ((data[0] & 2) != 0) {
    shape.speed = usb::speed::super;
    shape.bulk_packet = 1024;
  } else if ((data[0] & 4) != 0) { // full speed: 8, 16, 32 or 64
    shape.speed = usb::speed::full;
    shape.bulk_packet = static_cast<std::uint16_t>(8u << ((data[0] >> 3) & 3));
  }
  static usb::testing::storage_buffers buffers;
  hostile_stick stick(shape);
  stick.input = &input;
  bed b;
  b.hc.attach(&stick);
  b.hc.set_port_reset(true);
  b.hc.set_port_reset(false);
  usb::device d; // as enumerate() leaves it
  d.speed = shape.speed;
  d.address = stick.address = 1;
  d.ep0 = usb::control_pipe(1, stick.max_packet0, shape.speed);
  const auto f = usb::msc::find_storage(stick.configurations[0]);
  require(f.has_value());
  disk_t drive(b.hc, b.ex);
  b.run(use(drive, d, *f, buffers));
  require(buffers.available() == usb::testing::storage_buffers::count);
  return 0;
}
