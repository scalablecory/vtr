// usb::msc::disk over the simulated host and stick (testing/sim_storage.hpp): discovery, the
// block contract, media of every shape, and each way a command can go wrong: a stalled data
// stage, a status that is not one, a device that stops answering or is pulled out, and the
// reset recovery after them.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/mass_storage_legacy.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

using namespace vtr;
using namespace vtr::usb;
using io::testing::thrown;
using usb::testing::sim_host;
using usb::testing::status_fault;
using usb::testing::storage_model;
using usb::testing::storage_options;

namespace {

struct sim_bed {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  std::uint64_t unplug_at = 0; // the packet count at which the stick is pulled out
  std::uint64_t fail_at = 0;   // the count of transfers started after which the next one fails

  sim_bed() { hc.check_dma_lines = true; }
  ~sim_bed() {
    hc.shutdown();
    CHECK_EQ(hc.toggle_mismatches, 0u);
    CHECK_EQ(hc.dma_line_faults, 0u);
  }
  sim_host& host() { return hc; }
  void plug(usb::testing::standard_function& f) { hc.attach(&f); }
  void unplug() { hc.detach(); }
  task<io::result<speed>> reset_port() { return reset_root_port(hc, ex, {}); }
  bool run(task<void> t, time::duration limit = time::seconds(200)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 2'000'000)
        return false;
      if (fail_at != 0 && hc.started == fail_at) {
        fail_at = 0;
        hc.fail_next = 1;
      }
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(32) > 0;
      progress |= hc.poll();
      if (unplug_at != 0 && hc.packets >= unplug_at) {
        unplug_at = 0;
        hc.detach();
      }
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
};
// A stick whose medium stays in it, unless the case says otherwise: such a one goes on by itself
// after a reset and a recovery.
struct rig : usb::testing::storage_rig<sim_bed> {
  explicit rig(storage_options shape = {.removable = false}) : storage_rig(shape) {}
};

storage_options at_speed(speed s, std::uint32_t block_size = 512) {
  storage_options o{.removable = false};
  o.speed = s;
  o.bulk_packet = s == speed::super ? 1024 : s == speed::high ? 512 : 64;
  o.block_size = block_size;
  return o;
}

void contract(storage_options o) {
  for (const char* name : io::testing::block_case_names) {
    rig f(o);
    REQUIRE(f.start().has_value());
    const auto r = io::testing::run_block_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.stick.invalid, 0u);
  }
}

using steps = std::vector<std::uint8_t>;
const steps full_recovery{msc::request_reset, 0x81, 0x02};

// The next command's status is `fault`: its request fails, and the one after it recovers the
// device first and works.
void recovers_from(status_fault fault, io::error code = io::error::io_failure,
                   std::uint16_t packet = 512) {
  storage_options o = at_speed(packet == 512 ? speed::high : speed::full);
  o.bulk_packet = packet;
  rig f(o);
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(7, 1, 0x5a).ok());
  f.stick.recovery.clear();
  f.stick.status_faults = {fault};
  const auto bad = f.read(7);
  CHECK(bad.kind == thrown::io_failure);
  CHECK(bad.code() == code);
  CHECK_EQ(f.drive.stats().failed, 0u); // no command that failed, whose sense is asked for
  f.stick.status_faults.clear();
  f.stick.recovery.clear();
  CHECK(f.reads_as(7, 0x5a));
  CHECK(f.stick.recovery == full_recovery);
  CHECK_EQ(f.stick.invalid, 0u);
  CHECK_EQ(f.drive.stats().recoveries, 1u);
  CHECK_EQ(f.buffers_free(), usb::testing::storage_buffers::count);
}

} // namespace

// --- the wire ------------------------------------------------------------------------------------

TEST_CASE("mass storage: a bulk-only SCSI interface is found with both endpoints") {
  storage_model m;
  const auto f = msc::find_storage(m.configurations[0]);
  REQUIRE(f.has_value());
  CHECK_EQ(f->configuration, 1);
  CHECK_EQ(f->interface, 0);
  CHECK_EQ(f->in.address, 0x81);
  CHECK_EQ(f->out.address, 0x02);
  // Interface class, subclass and protocol, its alternate setting, each endpoint's direction
  // and type: each has to be right.
  for (const auto& [at, value] : {std::pair<std::size_t, unsigned>{12, 1},
                                  {14, 3},
                                  {15, 5},
                                  {16, 0x62},
                                  {20, 0x01},
                                  {21, 3},
                                  {27, 0x82},
                                  {28, 1}}) {
    auto other = m.configurations[0];
    other[at] = static_cast<std::byte>(value);
    CHECK(!msc::find_storage(other));
  }
  CHECK(!msc::find_storage(std::span(m.configurations[0]).first(20)));
}

TEST_CASE("mass storage: endpoints of two interfaces do not make one function") {
  usb::testing::bytes c;
  usb::testing::put(c, {9, 2, 0, 0, 2, 1, 0, 0x80, 50});
  usb::testing::put(c, {9, 4, 0, 0, 1, 8, 6, 0x50, 0});
  usb::testing::put(c, {7, 5, 0x81, 2, 0, 2, 0});
  usb::testing::put(c, {9, 4, 1, 0, 2, 8, 6, 0x50, 0});
  usb::testing::put(c, {7, 5, 0x03, 2, 0, 2, 0});
  usb::testing::put(c, {7, 5, 0x84, 2, 0, 2, 0});
  c[2] = static_cast<std::byte>(c.size());
  const auto f = msc::find_storage(c);
  REQUIRE(f.has_value());
  CHECK_EQ(f->interface, 1);
  CHECK_EQ(f->in.address, 0x84);
  CHECK_EQ(f->out.address, 0x03);
}

TEST_CASE("mass storage: a command block is laid out as the transport's table 5.1 says") {
  std::array<std::byte, msc::command_bytes> out{};
  msc::encode_command(out, 0x04030201, 0x1000, direction::in, scsi::transfer(false, 0x11223344, 8));
  const unsigned want[] = {'U', 'S',  'B',  'C',  1,    2, 3, 4, 0, 0x10, 0, 0, 0x80, 0, 10, 0x28,
                           0,   0x11, 0x22, 0x33, 0x44, 0, 0, 8, 0, 0,    0, 0, 0,    0, 0};
  for (std::size_t i = 0; i < out.size(); ++i)
    CHECK_EQ(std::to_integer<unsigned>(out[i]), want[i]);
  msc::encode_command(out, 1, 512, direction::out, scsi::transfer(true, 0, 1));
  CHECK(out[12] == std::byte{0});
}

TEST_CASE("mass storage: blocks past 2^32, or more than 65535 of them, take the 16-byte command") {
  CHECK_EQ(scsi::transfer(false, 0xffff'ffff, 0xffff).size, 10);
  const auto far = scsi::transfer(true, 0x1'0000'0000, 2);
  CHECK_EQ(far.size, 16);
  CHECK_EQ(far.bytes[0], 0x8a);
  CHECK_EQ(far.bytes[5], 1);
  CHECK_EQ(far.bytes[13], 2);
  CHECK_EQ(scsi::transfer(false, 0, 0x1'0000).size, 16);
}

TEST_CASE("mass storage: sense data is read in both formats, and only as far as it goes") {
  std::array<std::byte, 18> fixed{};
  fixed[0] = std::byte{0xf0};
  fixed[2] = std::byte{0xe6}; // the key is the low four bits
  fixed[7] = std::byte{10};
  fixed[12] = std::byte{0x28};
  fixed[13] = std::byte{0x01};
  auto s = scsi::parse_sense(fixed);
  REQUIRE(s.has_value());
  CHECK(s->key == scsi::sense_key::unit_attention);
  CHECK_EQ(s->code, 0x28);
  CHECK_EQ(s->qualifier, 1);
  CHECK_EQ(scsi::parse_sense(std::span(fixed).first(13))->code, 0x28);
  CHECK_EQ(scsi::parse_sense(std::span(fixed).first(12))->code, 0);
  fixed[7] = std::byte{4}; // the data ends at byte 12
  CHECK_EQ(scsi::parse_sense(fixed)->code, 0);
  const std::array<std::byte, 4> described{std::byte{0x72}, std::byte{0x02}, std::byte{0x3a},
                                           std::byte{0x02}};
  s = scsi::parse_sense(described);
  REQUIRE(s.has_value());
  CHECK(s->key == scsi::sense_key::not_ready);
  CHECK_EQ(s->code, 0x3a);
  CHECK_EQ(s->qualifier, 2);
  fixed[0] = std::byte{0x00};
  CHECK(!scsi::parse_sense(fixed));
  CHECK(!scsi::parse_sense(std::span(described).first(2)));
}

TEST_CASE("mass storage: identity text is printable, trimmed and never past the data") {
  std::array<std::byte, 36> data{};
  std::memcpy(data.data() + 8, "A\x01 B    Stick           1.0 ", 28);
  data[1] = std::byte{0x80};
  const auto id = scsi::parse_inquiry(data);
  REQUIRE(id.has_value());
  CHECK(id->removable);
  CHECK(std::string_view(id->vendor.data()) == "A. B");
  CHECK(std::string_view(id->product.data()) == "Stick");
  CHECK(std::string_view(scsi::parse_inquiry(std::span(data).first(9))->vendor.data()) == "A");
  CHECK(!scsi::parse_inquiry(std::span(data).first(4)));
  data[0] = std::byte{0x20}; // no such unit
  CHECK(!scsi::parse_inquiry(data));
}

TEST_CASE("mass storage: a medium is usable with 512 to 4096-byte blocks and a size that fits") {
  CHECK(scsi::usable({1, 512}));
  CHECK(scsi::usable({1, 4096}));
  CHECK(!scsi::usable({0, 512}));
  CHECK(!scsi::usable({1, 0}));
  CHECK(!scsi::usable({1, 256}));
  CHECK(!scsi::usable({1, 520}));
  CHECK(!scsi::usable({1, 8192}));
  CHECK(scsi::usable({std::uint64_t{1} << 54, 512}));
  CHECK(!scsi::usable({(std::uint64_t{1} << 54) + 1, 512}));
}

// --- the disk ------------------------------------------------------------------------------------

TEST_CASE("mass storage: the disk is a block device, in the old form too") {
  CHECK(io::block_device<msc::disk<sim_host, exec::executor>>);
  CHECK(io::block_device<msc::legacy::disk<sim_host, exec::executor>>);
}

TEST_CASE("mass storage: a stick passes the block contract at full, high and super speed") {
  contract(at_speed(speed::full));
  contract(at_speed(speed::high));
  contract(at_speed(speed::super));
}

TEST_CASE("mass storage: 4 KiB blocks pass the block contract") {
  contract(at_speed(speed::full, 4096));
  contract(at_speed(speed::super, 4096));
}

TEST_CASE("mass storage: every packet size of full speed passes the block contract") {
  for (const std::uint16_t size : {std::uint16_t{8}, std::uint16_t{16}, std::uint16_t{32}}) {
    storage_options o = at_speed(speed::full); // whose own size is 64
    o.bulk_packet = size;
    contract(o);
    o.blocks = 0x1'0000'0000 + 100; // the 32-byte capacity too comes in several packets
    rig f(o);
    REQUIRE(f.start().has_value());
    CHECK_EQ(f.drive.geometry().block_count, o.blocks);
    CHECK(std::string_view(f.drive.info().id.product.data()) == "simulated stick");
    REQUIRE(f.write(3, 128, 0x61).ok());
    CHECK(f.reads_as(130, 0x61));
    f.stick.failures = {{scsi::sense_key::medium_error, 0x11, 0x04}};
    CHECK(f.read(3).kind == thrown::io_failure);
    REQUIRE(f.drive.last_sense().has_value());
    CHECK_EQ(f.drive.last_sense()->qualifier, 4); // byte 13 of the sense data
    CHECK_EQ(f.drive.stats().recoveries, 0u);
  }
}

TEST_CASE("mass storage: a status of several packets that is wrong needs a reset recovery") {
  for (const std::uint16_t size : {std::uint16_t{8}, std::uint16_t{16}})
    for (const status_fault fault :
         {status_fault::signature, status_fault::truncated, status_fault::too_long,
          status_fault::phase_error, status_fault::stall_always})
      recovers_from(fault, io::error::io_failure, size);
}

TEST_CASE("mass storage: start identifies the stick, its medium and its units") {
  storage_options o;
  o.units = 3;
  rig f(o);
  REQUIRE(f.start().has_value());
  const auto& info = f.drive.info();
  CHECK(std::string_view(info.id.vendor.data()) == "VTR");
  CHECK(std::string_view(info.id.product.data()) == "simulated stick");
  CHECK(info.id.removable);
  CHECK_EQ(info.units, 3);
  const auto g = f.drive.geometry();
  CHECK_EQ(g.block_size, 512u);
  CHECK_EQ(g.block_count, 4096u);
  CHECK_EQ(g.max_transfer_blocks, 128u);
  CHECK_EQ(g.queue_depth, 1u);
  CHECK(!g.read_only);
  CHECK(g.volatile_cache);
}

TEST_CASE("mass storage: a stick that stalls GET MAX LUN has one unit") {
  rig f;
  f.stick.refuse_max_unit = true;
  REQUIRE(f.start().has_value());
  CHECK_EQ(f.drive.info().units, 1);
}

TEST_CASE("mass storage: a unit that is no disk is refused, and nothing stays attached") {
  storage_options o;
  o.device_type = 5; // a CD drive
  rig f(o);
  const auto r = f.start();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::unsupported);
  CHECK(!f.drive.attached());
  const auto read = f.read(0);
  CHECK(read.kind == thrown::state_conflict);
  CHECK(read.code() == io::error::closed);
  CHECK(f.find_medium().error() == io::error::closed);
}

TEST_CASE("mass storage: a full request of 64 KiB goes to the medium and back") {
  for (const speed s : {speed::full, speed::super}) {
    rig f(at_speed(s));
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(100, 128, 0x3c).ok());
    const auto r = f.read(100, 128);
    REQUIRE(r.ok());
    CHECK_EQ(*r.done.status, 65536u);
    CHECK(std::ranges::all_of(r.done.buffer.bytes(),
                              [](std::byte b) { return b == std::byte{0x3c}; }));
    CHECK_EQ(r.done.buffer.capacity(), usb::testing::storage_buffers::bytes_each);
    CHECK_EQ(f.drive.stats().blocks_written, 128u);
    CHECK_EQ(f.drive.stats().blocks_read, 128u);
  }
}

TEST_CASE("mass storage: a medium over 2 TiB is measured and reached past block 2^32") {
  storage_options o;
  o.blocks = 0x1'0000'0000 + 100;
  rig f(o);
  REQUIRE(f.start().has_value());
  CHECK_EQ(f.drive.geometry().block_count, o.blocks);
  REQUIRE(f.write(0x1'0000'0005, 1, 0x77).ok());
  CHECK(f.reads_as(0x1'0000'0005, 0x77));
  CHECK(f.reads_as(5, 0)); // not the block of the low 32 bits
  CHECK_EQ(std::ranges::count(f.stick.commands, scsi::op::write_16), 1);
}

TEST_CASE("mass storage: a medium of exactly 2^32 - 1 blocks needs no 16-byte command") {
  storage_options o;
  o.blocks = 0xffff'ffff;
  rig f(o);
  REQUIRE(f.start().has_value());
  CHECK_EQ(f.drive.geometry().block_count, 0xffff'ffffu);
  CHECK_EQ(std::ranges::count(f.stick.commands, scsi::op::service_action_in_16), 0);
}

TEST_CASE("mass storage: capacities that make no sense are refused") {
  const auto capacity = [](std::uint32_t last, std::uint32_t size) {
    std::vector<std::byte> b(8);
    for (unsigned i = 0; i < 4; ++i) {
      b[i] = static_cast<std::byte>(last >> (24 - 8 * i));
      b[4 + i] = static_cast<std::byte>(size >> (24 - 8 * i));
    }
    return b;
  };
  for (const std::uint32_t size : {0u, 1u, 520u, 2352u, 8192u, 0xffff'ffffu}) {
    rig f;
    f.stick.capacity_answer = capacity(1000, size);
    const auto r = f.start();
    REQUIRE(!r.has_value());
    CHECK(r.error() == io::error::unsupported);
    CHECK(!f.drive.ready());
  }
  rig f; // the answer ends early
  f.stick.capacity_answer = std::vector<std::byte>(7);
  CHECK(f.start().error() == io::error::io_failure);
  rig g; // the 16-byte answer claims 2^64 blocks
  g.stick.capacity_answer = capacity(0xffff'ffff, 512);
  g.stick.capacity_16_answer.assign(32, std::byte{0xff});
  CHECK(g.start().error() == io::error::unsupported);
}

TEST_CASE("mass storage: a write-protected medium reads, and refuses a write before the bus") {
  rig f;
  f.stick.write_protected = true;
  REQUIRE(f.start().has_value());
  CHECK(f.drive.geometry().read_only);
  CHECK(f.reads_as(0, 0));
  const auto sent = f.stick.commands.size();
  const auto w = f.write(0, 1, 1);
  CHECK(w.kind == thrown::state_conflict);
  CHECK(w.code() == io::error::read_only);
  CHECK_EQ(f.stick.commands.size(), sent);
}

TEST_CASE("mass storage: protection the stick reports only at the write is read_only too") {
  rig f;
  f.stick.not_supported = {scsi::op::mode_sense_6};
  f.stick.write_protected = true;
  REQUIRE(f.start().has_value()); // a stick without MODE SENSE is taken as writable
  CHECK(!f.drive.geometry().read_only);
  const auto w = f.write(0, 1, 1);
  CHECK(w.kind == thrown::state_conflict);
  CHECK(w.code() == io::error::read_only);
  CHECK(f.reads_as(0, 0));
}

TEST_CASE("mass storage: a reader without a medium stays attached and takes one later") {
  rig f;
  f.stick.medium = false;
  const auto r = f.start();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::not_connected);
  CHECK(f.drive.attached());
  CHECK(!f.drive.ready());
  const auto read = f.read(0);
  CHECK(read.kind == thrown::io_failure);
  CHECK(read.code() == io::error::not_connected);
  f.stick.medium = true;
  f.stick.attentions = {{scsi::sense_key::unit_attention, scsi::code_medium_changed, 0}};
  REQUIRE(f.find_medium().has_value());
  CHECK(f.reads_as(0, 0));
}

TEST_CASE("mass storage: a unit becoming ready is waited for, and not for ever") {
  rig f;
  f.stick.becoming_ready = 5;
  REQUIRE(f.start().has_value());
  CHECK_EQ(f.stick.becoming_ready, 0u);
  rig g;
  g.stick.becoming_ready = 1'000'000;
  const auto before = g.world.now();
  CHECK(g.start().error() == io::error::timed_out);
  CHECK(g.world.now() - before < msc::ready_limit + time::seconds(2));
  CHECK(g.drive.attached());
}

TEST_CASE("mass storage: a medium changed while in use ends its use until it is measured again") {
  for (const scsi::sense s : {scsi::sense{scsi::sense_key::unit_attention, 0x28, 0},
                              scsi::sense{scsi::sense_key::unit_attention, 0x2a, 0x09},
                              scsi::sense{scsi::sense_key::not_ready, 0x3a, 0}}) {
    rig f;
    REQUIRE(f.start().has_value());
    f.stick.attentions = {s};
    const auto w = f.write(3, 1, 9);
    CHECK(w.kind == thrown::io_failure);
    CHECK(w.code() == io::error::not_connected);
    CHECK_EQ(f.drive.stats().media_lost, 1u);
    // The other medium is not written to, though the unit would now take it.
    const auto sent = f.stick.commands.size();
    CHECK(f.write(3, 1, 9).code() == io::error::not_connected);
    CHECK(f.flush().code() == io::error::not_connected);
    CHECK_EQ(f.stick.commands.size(), sent);
    f.stick.o_.blocks = 2048;
    REQUIRE(f.find_medium().has_value());
    CHECK_EQ(f.drive.geometry().block_count, 2048u);
    CHECK(f.reads_as(3, 0));
  }
}

TEST_CASE("mass storage: a failed command whose sense is lost ends the use of the medium") {
  for (const status_fault lost : {status_fault::truncated, status_fault::never}) {
    rig f;
    REQUIRE(f.start().has_value());
    f.stick.attentions = {{scsi::sense_key::unit_attention, scsi::code_medium_changed, 0}};
    f.stick.status_faults = {status_fault::none, lost}; // of the write, of REQUEST SENSE
    const auto first = f.write(3, 1, 9);
    CHECK(first.kind == thrown::io_failure);
    CHECK(first.code() ==
          (lost == status_fault::never ? io::error::timed_out : io::error::io_failure));
    CHECK(f.stick.attentions.empty()); // the unit has said it, and would take the next write
    const auto sent = f.stick.commands.size();
    CHECK(f.write(3, 1, 9).code() == io::error::not_connected);
    CHECK_EQ(f.stick.commands.size(), sent);
    CHECK_EQ(f.drive.stats().media_lost, 1u);
    f.stick.status_faults.clear(); // `never` stays until then
    REQUIRE(f.find_medium().has_value());
    CHECK(f.reads_as(3, 0));
  }
}

TEST_CASE("mass storage: a reset or a broken-off command ends the use of a removable medium") {
  const scsi::sense reset{scsi::sense_key::unit_attention, scsi::code_reset, 0};
  for (const bool removable : {true, false})
    for (const status_fault fault :
         {status_fault::none, status_fault::phase_error, status_fault::never}) {
      rig f({.removable = removable});
      REQUIRE(f.start().has_value());
      REQUIRE(f.write(3, 1, 9).ok());
      REQUIRE(f.flush().ok());
      if (fault == status_fault::none)
        f.stick.attentions = {reset};
      else
        f.stick.status_faults = {fault};
      const auto first = f.write(4, 1, 8);
      CHECK_EQ(first.ok(), fault == status_fault::none && !removable);
      if (fault == status_fault::none && removable)
        CHECK(first.code() == io::error::not_connected);
      f.stick.status_faults.clear(); // `never` stays until then
      const auto sent = f.stick.commands.size();
      CHECK_EQ(f.drive.ready(), !removable);
      CHECK_EQ(f.drive.stats().media_lost, removable ? 1u : 0u);
      if (!removable) {
        CHECK(f.write(4, 1, 8).ok());
        continue;
      }
      CHECK(f.write(4, 1, 8).code() == io::error::not_connected);
      CHECK(f.flush().code() == io::error::not_connected); // it tells of what may be lost
      CHECK_EQ(f.stick.commands.size(), sent);
      REQUIRE(f.find_medium().has_value());
      CHECK(f.reads_as(3, 9));
      CHECK(f.write(4, 1, 8).ok());
      CHECK(f.flush().ok());
    }
}

TEST_CASE("mass storage: a removable stick that reports its own start is used at once") {
  const scsi::sense reset{scsi::sense_key::unit_attention, scsi::code_reset, 0};
  for (const std::size_t times : {1, 2, 3}) { // to the first commands, one after another
    rig f({.removable = true});
    f.stick.attentions.assign(times, reset);
    REQUIRE(f.start().has_value());
    CHECK(f.drive.ready());
    CHECK(f.stick.attentions.empty());
    CHECK_EQ(f.drive.stats().media_lost, 0u);
    CHECK(f.write(3, 1, 9).ok());
    CHECK(f.flush().ok());
    // And at each find_medium(), as after a reset of the port.
    f.stick.attentions.assign(times, reset);
    const auto before = f.world.now();
    REQUIRE(f.find_medium().has_value());
    CHECK(f.world.now() - before < msc::ready_poll);
    CHECK(f.reads_as(3, 9));
  }
}

TEST_CASE("mass storage: a canceled request leaves a removable medium in use") {
  rig f({.removable = true});
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(3, 1, 7).ok());
  f.stick.status_faults = {status_fault::never};
  io::cancel_source src;
  exec::executor::deadline later(f.ex, src, f.world.now() + time::seconds(1));
  CHECK(f.read(3, 1, src.token()).code() == io::error::canceled);
  f.stick.status_faults.clear();
  CHECK(f.reads_as(3, 7));
  CHECK_EQ(f.drive.stats().recoveries, 1u);
}

TEST_CASE("mass storage: other unit attentions repeat the command, a bounded number of times") {
  const scsi::sense reset{scsi::sense_key::unit_attention, scsi::code_reset, 0};
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.attentions = {reset, reset, reset};
  REQUIRE(f.write(3, 2, 9).ok());
  CHECK_EQ(f.drive.stats().attentions, 3u);
  f.stick.attentions = {reset};
  CHECK(f.reads_as(4, 9)); // no byte of the refused try stays in the buffer
  f.stick.attentions.assign(20, reset);
  const auto r = f.read(3);
  CHECK(r.kind == thrown::io_failure);
  CHECK_EQ(f.stick.attentions.size(), 20u - msc::attention_tries);
}

TEST_CASE("mass storage: a failed command throws by its sense, in either format") {
  for (const bool described : {false, true}) {
    rig f;
    f.stick.descriptor_sense = described;
    REQUIRE(f.start().has_value());
    f.stick.failures = {{scsi::sense_key::medium_error, 0x11, 0x04}};
    const auto r = f.read(3);
    CHECK(r.kind == thrown::io_failure);
    CHECK(r.code() == io::error::io_failure);
    REQUIRE(f.drive.last_sense().has_value());
    CHECK(f.drive.last_sense()->key == scsi::sense_key::medium_error);
    CHECK_EQ(f.drive.last_sense()->code, 0x11);
    CHECK_EQ(f.drive.last_sense()->qualifier, 4);
    f.stick.failures = {{scsi::sense_key::illegal_request, 0x21, 0}};
    CHECK(f.read(3).kind == thrown::io_failure); // the caller's request was a good one
    CHECK(f.reads_as(3, 0));
    CHECK(!f.drive.last_sense().has_value());
    CHECK_EQ(f.drive.stats().recoveries, 0u); // a failed command is no broken transport
  }
}

TEST_CASE("mass storage: a recovered error is success") {
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.failures = {{scsi::sense_key::recovered_error, 0x17, 1}};
  CHECK(f.flush().ok());
}

TEST_CASE("mass storage: a stick without a cache command flushes at once") {
  rig f;
  f.stick.not_supported = {scsi::op::synchronize_cache_10};
  REQUIRE(f.start().has_value());
  CHECK(f.flush().ok());
  CHECK(f.write(1, 1, 5, io::block_write::fua).ok());
  CHECK_EQ(f.drive.stats().sync_refused, 2u);
  rig g;
  REQUIRE(g.start().has_value());
  g.stick.failures = {{scsi::sense_key::medium_error, 0x0c, 0}};
  CHECK(g.flush().kind == thrown::io_failure); // any other failure is one
}

// --- writes the stick lost -----------------------------------------------------------------------

namespace {

constexpr scsi::sense reset_reported{scsi::sense_key::unit_attention, scsi::code_reset, 0};

// The stick has no power for a moment, and reports it with `how` at the next command.
void power_blink(rig& f, scsi::sense how = reset_reported) {
  f.stick.lose_unflushed();
  f.stick.attentions = {how};
}

// The next flush fails for lost writes, and the one after it, with nothing new written, does not.
void fails_one_flush(rig& f) {
  const std::uint64_t before = f.drive.stats().writes_lost;
  const auto first = f.flush();
  CHECK(first.kind == thrown::io_failure);
  REQUIRE(!first.ok());
  CHECK(first.code() == io::error::io_failure);
  CHECK_EQ(f.drive.stats().writes_lost, before + 1);
  CHECK(f.flush().ok());
  CHECK_EQ(f.drive.stats().writes_lost, before + 1);
}

} // namespace

TEST_CASE("mass storage: a reset reported before, on or between the writes fails one flush") {
  enum class place : std::uint8_t { before_flush, on_flush, between_writes };
  for (const place at : {place::before_flush, place::on_flush, place::between_writes}) {
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    power_blink(f);
    if (at == place::before_flush)
      CHECK(f.reads_as(3, 0)); // the read is repeated, and the write is gone
    if (at == place::between_writes)
      REQUIRE(f.write(4, 1, 8).ok());
    CHECK_EQ(f.drive.stats().attentions, at == place::on_flush ? 0u : 1u);
    fails_one_flush(f);
    CHECK_EQ(f.drive.stats().attentions, 1u);
    CHECK(f.reads_as(3, 0));
    REQUIRE(f.write(3, 1, 9).ok()); // the caller writes it again
    CHECK(f.flush().ok());
    f.stick.lose_unflushed();
    CHECK(f.reads_as(3, 9));
  }
}

TEST_CASE("mass storage: a reset with nothing written since the last good flush fails nothing") {
  rig f;
  REQUIRE(f.start().has_value());
  power_blink(f);
  CHECK(f.flush().ok());
  REQUIRE(f.write(3, 1, 9).ok());
  CHECK(f.flush().ok());
  power_blink(f);
  CHECK(f.flush().ok());
  power_blink(f);
  REQUIRE(f.write(4, 1, 8).ok()); // reported before the write was carried out
  CHECK(f.flush().ok());
  f.stick.lose_unflushed();
  CHECK(f.reads_as(3, 9));
  CHECK(f.reads_as(4, 8));
  CHECK_EQ(f.drive.stats().writes_lost, 0u);
}

TEST_CASE("mass storage: every kind of reset counts, and of commands cleared the power loss") {
  for (std::uint8_t kind = 0; kind <= 7; ++kind) {
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    power_blink(f, {scsi::sense_key::unit_attention, scsi::code_reset, kind});
    fails_one_flush(f);
  }
  for (std::uint8_t kind = 0; kind <= 3; ++kind) {
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    f.stick.attentions = {{scsi::sense_key::unit_attention, scsi::code_commands_cleared, kind}};
    CHECK_EQ(f.flush().ok(), kind != scsi::qualifier_power_loss);
  }
}

TEST_CASE("mass storage: a fua write after a reset fails once for the writes before it") {
  rig f;
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(3, 1, 9).ok());
  power_blink(f);
  const auto r = f.write(4, 1, 8, io::block_write::fua);
  CHECK(r.kind == thrown::io_failure);
  CHECK_EQ(f.drive.stats().writes_lost, 1u);
  CHECK(f.write(4, 1, 8, io::block_write::fua).ok());
}

TEST_CASE("mass storage: a disk started again, or with its medium gone, still tells the loss") {
  {
    rig f; // the port is reset and the stick enumerated again; it reports nothing
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    f.stick.lose_unflushed();
    REQUIRE(f.start().has_value());
    fails_one_flush(f);
    REQUIRE(f.start().has_value()); // nothing written since
    CHECK(f.flush().ok());
  }
  const scsi::sense changed{scsi::sense_key::unit_attention, scsi::code_medium_changed, 0};
  for (const bool flushed : {false, true}) {
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    power_blink(f, changed);
    CHECK(f.read(3).code() == io::error::not_connected);
    if (flushed) // it fails before the bus, and has told it
      CHECK(f.flush().code() == io::error::not_connected);
    REQUIRE(f.find_medium().has_value());
    if (flushed)
      CHECK(f.flush().ok());
    else
      fails_one_flush(f);
  }
}

TEST_CASE("mass storage: a flush that is canceled leaves the loss to be told") {
  rig f;
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(3, 1, 9).ok());
  power_blink(f);
  CHECK(f.reads_as(3, 0));
  f.stick.status_faults = {status_fault::never};
  io::cancel_source src;
  exec::executor::deadline later(f.ex, src, f.world.now() + time::seconds(1));
  static constexpr auto flush = [](rig& r, io::cancel_token stop, bool& canceled) -> task<void> {
    const auto done = co_await r.drive.flush(stop);
    canceled = !done && done.error() == io::error::canceled;
  };
  bool canceled = false;
  REQUIRE(f.run(flush(f, src.token(), canceled)));
  CHECK(canceled);
  f.stick.status_faults.clear();
  fails_one_flush(f);
}

TEST_CASE("mass storage: a deferred error is an earlier write's, and the command goes again") {
  for (const bool described : {false, true}) {
    rig f;
    f.stick.descriptor_sense = described;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(3, 1, 9).ok());
    power_blink(f, {scsi::sense_key::medium_error, 0x0c, 0, true}); // a write error
    CHECK(f.reads_as(4, 0));
    fails_one_flush(f);
    // One that the unit recovered from lost nothing, but its command was not carried out.
    REQUIRE(f.write(4, 1, 6).ok());
    f.stick.attentions = {{scsi::sense_key::recovered_error, 0x0c, 1, true}};
    REQUIRE(f.write(5, 1, 7).ok());
    CHECK(f.reads_as(5, 7));
    CHECK(f.flush().ok());
  }
}

TEST_CASE("mass storage: a stick without a cache command loses nothing in a reset") {
  rig f;
  f.stick.not_supported = {scsi::op::synchronize_cache_10};
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(3, 1, 9).ok());
  f.stick.attentions = {reset_reported};
  CHECK(f.reads_as(3, 9));
  CHECK(f.flush().ok());
  CHECK_EQ(f.drive.stats().writes_lost, 0u);
}

// --- the transport ------------------------------------------------------------------------------

TEST_CASE("mass storage: a failed command that ends its data short, not stalled, is the same") {
  rig f;
  f.stick.stall_failures = false;
  REQUIRE(f.start().has_value());
  f.stick.recovery.clear();
  f.stick.failures = {{scsi::sense_key::medium_error, 0x11, 0},
                      {scsi::sense_key::medium_error, 0x03, 0}};
  CHECK(f.read(3).kind == thrown::io_failure);
  CHECK(f.write(3, 1, 1).kind == thrown::io_failure);
  CHECK(f.stick.recovery.empty());
  CHECK(f.reads_as(3, 0));
}

TEST_CASE("mass storage: a stalled data stage is cleared on its endpoint and the status read") {
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.recovery.clear();
  f.stick.failures = {{scsi::sense_key::medium_error, 0x11, 0}};
  CHECK(f.read(3).kind == thrown::io_failure);
  CHECK(f.stick.recovery == steps{0x81});
  f.stick.recovery.clear();
  f.stick.failures = {{scsi::sense_key::medium_error, 0x03, 0}};
  CHECK(f.write(3, 1, 1).kind == thrown::io_failure);
  CHECK(f.stick.recovery == steps{0x02});
  CHECK(f.write(3, 1, 1).ok());
  CHECK_EQ(f.stick.invalid, 0u);
}

TEST_CASE("mass storage: a command that passed with less data than asked is a failure") {
  for (const bool stalls : {false, true}) {
    rig f;
    REQUIRE(f.start().has_value());
    f.stick.ended_by_stall = stalls;
    f.stick.short_data = 2;
    CHECK(f.read(3, 4).kind == thrown::io_failure);
    CHECK(f.write(3, 4, 1).kind == thrown::io_failure);
    f.stick.silent_short = 2; // the residue says nothing is missing
    CHECK(f.read(3, 4).kind == thrown::io_failure);
    CHECK(f.write(3, 4, 1).kind == thrown::io_failure);
    f.stick.padded = 2; // every byte moves, and the residue says half of them count
    CHECK(f.read(3, 4).kind == thrown::io_failure);
    CHECK(f.write(3, 4, 1).kind == thrown::io_failure);
    CHECK_EQ(f.drive.stats().recoveries, 0u);
    CHECK_EQ(f.drive.stats().blocks_read, 0u);
    CHECK_EQ(f.drive.stats().blocks_written, 0u);
    CHECK(f.write(3, 4, 1).ok());
  }
}

TEST_CASE("mass storage: a status that is not valid or meaningful needs a reset recovery") {
  recovers_from(status_fault::signature);
  recovers_from(status_fault::stale_tag);
  recovers_from(status_fault::truncated);
  recovers_from(status_fault::too_long);
  recovers_from(status_fault::phase_error);
  recovers_from(status_fault::reserved);
  recovers_from(status_fault::residue);
}

TEST_CASE("mass storage: a stalled or empty status is read once more, and only once") {
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.recovery.clear();
  f.stick.status_faults = {status_fault::stall_once};
  CHECK(f.reads_as(3, 0));
  CHECK(f.stick.recovery == steps{0x81});
  f.stick.status_faults = {status_fault::empty_first};
  CHECK(f.reads_as(3, 0));
  CHECK_EQ(f.drive.stats().recoveries, 0u);
  recovers_from(status_fault::stall_always);
}

TEST_CASE("mass storage: a status that never comes ends at the limit") {
  recovers_from(status_fault::never, io::error::timed_out);
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.status_faults = {status_fault::never};
  const auto before = f.world.now();
  CHECK(f.read(0).code() == io::error::timed_out);
  CHECK(f.world.now() - before >= msc::data_limit);
  CHECK(f.world.now() - before < msc::data_limit + time::seconds(1));
  CHECK_EQ(f.drive.stats().timeouts, 1u);
}

TEST_CASE("mass storage: a stick that stopped answering fails each request in bounded time") {
  rig f;
  REQUIRE(f.start().has_value());
  f.stick.dead = true;
  f.stick.refuse_reset = true;
  CHECK(f.read(0).code() == io::error::timed_out);
  for (int i = 0; i < 3; ++i) {
    const auto before = f.world.now();
    CHECK(f.read(0).kind == thrown::io_failure);
    CHECK(f.world.now() - before < time::seconds(1)); // the recovery is refused at once
  }
  CHECK_EQ(f.drive.stats().failed_recoveries, 3u);
  // Back again, the recovery still due is done.
  f.stick.dead = f.stick.refuse_reset = false;
  f.stick.recovery.clear();
  CHECK(f.reads_as(0, 0));
  CHECK(f.stick.recovery == full_recovery);
}

TEST_CASE("mass storage: a controller that hangs in the recovery is left at the request's limit") {
  rig f;
  REQUIRE(f.start().has_value());
  f.hc.hang = true;
  CHECK(f.read(0).code() == io::error::timed_out);
  const auto before = f.world.now();
  CHECK(f.read(0).code() == io::error::timed_out);
  CHECK(f.world.now() - before < request_limit + time::seconds(1));
  f.hc.hang = false;
  CHECK(f.reads_as(0, 0));
}

TEST_CASE("mass storage: a bus error at any packet of a command is recovered from") {
  for (unsigned skip = 0; skip < 3; ++skip) { // the command, the data, the status
    rig f;
    REQUIRE(f.start().has_value());
    REQUIRE(f.write(9, 1, 0x42).ok());
    const auto base = f.hc.started;
    f.stick.recovery.clear();
    f.fail_at = base + skip;
    CHECK(f.read(9).kind == thrown::io_failure);
    CHECK_EQ(f.fail_at, 0u);
    CHECK(f.reads_as(9, 0x42));
    CHECK(f.stick.recovery == full_recovery);
    CHECK_EQ(f.stick.invalid, 0u);
  }
}

TEST_CASE("mass storage: a stick pulled out during a transfer fails it and gives its buffer back") {
  for (const bool writes : {false, true}) {
    rig f;
    REQUIRE(f.start().has_value());
    f.unplug_at = f.hc.packets + 40;
    const auto r = writes ? f.write(0, 128, 1) : f.read(0, 128);
    CHECK_EQ(f.unplug_at, 0u);
    CHECK(r.kind == thrown::io_failure);
    CHECK(r.code() == io::error::not_connected);
    CHECK_EQ(f.buffers_free(), usb::testing::storage_buffers::count);
    CHECK(f.read(0).code() == io::error::not_connected);
    // Another stick in the same port, after detach(), owes no recovery.
    f.drive.detach();
    CHECK(f.read(0).code() == io::error::closed);
    f.plug(f.stick);
    f.stick.recovery.clear();
    REQUIRE(f.start().has_value());
    CHECK(f.stick.recovery.empty());
    CHECK(f.write(0, 1, 3).ok());
    CHECK(f.reads_as(0, 3));
  }
}

TEST_CASE("mass storage: a canceled request returns canceled with its buffer and is recovered") {
  rig f;
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(3, 1, 7).ok());
  f.stick.recovery.clear();
  f.stick.status_faults = {status_fault::never};
  io::cancel_source src;
  exec::executor::deadline later(f.ex, src, f.world.now() + time::seconds(1));
  const auto r = f.read(3, 1, src.token());
  CHECK(r.kind == thrown::none);
  REQUIRE(!r.ok());
  CHECK(r.code() == io::error::canceled);
  CHECK(!r.done.buffer.empty());
  CHECK_EQ(r.done.buffer.size(), 0u);
  CHECK_EQ(r.done.buffer.capacity(), usb::testing::storage_buffers::bytes_each);
  CHECK_EQ(f.drive.stats().timeouts, 0u);
  f.stick.status_faults.clear();
  CHECK(f.reads_as(3, 7));
  CHECK(f.stick.recovery == full_recovery);
}

TEST_CASE("mass storage: a second request while one runs is refused as a value") {
  rig f;
  REQUIRE(f.start().has_value());
  usb::testing::storage_outcome first, second, third;
  static constexpr auto both = [](rig& r, usb::testing::storage_outcome& a,
                                  usb::testing::storage_outcome& b,
                                  usb::testing::storage_outcome& c) -> task<void> {
    co_await when_all(rig::read_task(r, 1, 1, {}, a), rig::write_task(r, 2, 1, 5, {}, b),
                      rig::flush_task(r, c));
  };
  REQUIRE(f.run(both(f, first, second, third)));
  CHECK(first.ok());
  for (const auto* refused : {&second, &third}) {
    CHECK(refused->kind == thrown::none);
    REQUIRE(!refused->ok());
    CHECK(refused->code() == io::error::no_buffer_space);
  }
  CHECK(!second.done.buffer.empty());
  CHECK_EQ(f.drive.stats().refused_busy, 2u);
  CHECK(f.reads_as(2, 0));
}

TEST_CASE("mass storage: destroying a disk panics while a request of it runs") {
  rig f;
  REQUIRE(f.start().has_value());
  const auto [aborted, text] = vtr::testing::panics_with([&] {
    usb::testing::storage_outcome out;
    auto reading = rig::read_task(f, 1, 1, {}, out);
    reading.handle().resume();
    std::destroy_at(&f.drive);
    std::_Exit(0);
  });
  CHECK(aborted);
  CHECK(text.contains("usb: a disk was destroyed while a request ran"));
}

TEST_CASE("mass storage: a disk says whether its device answers, unless a request runs") {
  static constexpr auto ask = [](rig& r, int& there) -> task<void> {
    const bool answers = co_await r.drive.present(time::milliseconds(100));
    there = answers ? 1 : 0;
  };
  static constexpr auto beside = [](rig& r, bool first, int& there,
                                    usb::testing::storage_outcome& a) -> task<void> {
    if (first)
      co_await when_all(ask(r, there), rig::read_task(r, 1, 1, {}, a));
    else
      co_await when_all(rig::read_task(r, 1, 1, {}, a), ask(r, there));
  };
  rig f;
  int there = -1;
  REQUIRE(f.run(ask(f, there)));
  CHECK_EQ(there, 0); // it has no device yet
  REQUIRE(f.start().has_value());
  REQUIRE(f.run(ask(f, there)));
  CHECK_EQ(there, 1);
  usb::testing::storage_outcome refused, read;
  REQUIRE(f.run(beside(f, true, there, refused)));
  CHECK_EQ(there, 1);
  REQUIRE(!refused.ok());
  CHECK(refused.code() == io::error::no_buffer_space);
  REQUIRE(f.run(beside(f, false, there, read)));
  CHECK_EQ(there, 0); // not known: the read has the buffer
  CHECK(read.ok());
}

TEST_CASE("mass storage: endpoints with packet sizes no bulk pipe has are refused") {
  for (const unsigned size : {4u, 100u, 2048u}) {
    rig f;
    f.stick.configurations[0][22] = static_cast<std::byte>(size & 0xff);
    f.stick.configurations[0][23] = static_cast<std::byte>(size >> 8);
    const auto r = f.start();
    REQUIRE(!r.has_value());
    CHECK(!f.drive.attached());
  }
}
