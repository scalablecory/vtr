// The storage controller's life on the simulated host: the block contract suite, starting and
// stopping, and finding out what a disk is. hyperv_storvsc_data_test.cpp has what can become
// of its data.
#include "storvsc_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hv = vtr::hyperv;
using hv::error;
using hv::storvsc_error;
using model::said;
using model::scsi_disk;
using vtr::errc;
using fixture = model::storvsc_fixture;

namespace {

const std::string ok = "ok";

void passes_contract(scsi_disk medium) {
  const auto f = std::make_unique<fixture>(std::move(medium));
  CHECK_EQ(f->ready(), ok);
  const auto result = vtr::io::testing::run_block_contract(*f);
  CHECK(result.ok());
}

vtr::task<void> finding(fixture& f, std::uint8_t target, std::span<std::uint8_t> out,
                        std::size_t room, std::string& how) {
  try {
    const auto found = co_await f.controller->find_disks(target, out, f.data.take(room));
    how = found ? std::to_string(*found) : "canceled";
  } catch (const vtr::failure& failure) {
    how = failure.what();
  }
}

} // namespace

TEST_CASE("the block contract holds with blocks of 512 bytes and the disk's forced writes") {
  passes_contract(scsi_disk(256, 512));
}
TEST_CASE("the block contract holds with blocks of 4096 bytes") {
  passes_contract(scsi_disk(256, 4096));
}
TEST_CASE("the block contract holds for a disk whose forced writes need a flush") {
  scsi_disk medium;
  medium.forced_writes = false;
  passes_contract(std::move(medium));
}
TEST_CASE("the block contract holds for a disk that knows no caching page") {
  scsi_disk medium;
  medium.knows_caching = medium.forced_writes = false;
  passes_contract(std::move(medium));
}

// --- starting and stopping ----------------------------------------------------------------

TEST_CASE("the controller starts at the host's newest version that it knows") {
  fixture f;
  CHECK_EQ(f.start(), ok);
  CHECK(f.controller->running());
  CHECK(f.controller->version() == hv::storage_version::v6_0);
  CHECK_EQ(f.controller->max_transfer_bytes(), 0x40000u);
  CHECK(f.port.steps == std::vector<std::uint32_t>({7, 9, 10, 8}));
}
TEST_CASE("a host that knows only the older version is asked again") {
  fixture f;
  f.port.versions = {0x0501};
  CHECK_EQ(f.start(), ok);
  CHECK(f.controller->version() == hv::storage_version::v5_1);
  CHECK(f.port.proposed == std::vector<std::uint16_t>({0x0600, 0x0501}));
}
TEST_CASE("a host that knows neither version is a failure, once both were proposed") {
  fixture f;
  f.port.versions = {0x0402};
  CHECK_EQ(f.start(), said(storvsc_error::no_version));
  CHECK_EQ(f.port.proposed.size(), std::size_t{2});
  CHECK(!f.controller->running());
}
TEST_CASE("a step the host refuses ends the start") {
  for (const std::uint32_t step : {7u, 10u, 8u}) {
    fixture f;
    f.port.step_status[step] = 0xc0000001;
    CHECK_EQ(f.start(), said(storvsc_error::refused));
  }
}
TEST_CASE("a step the host does not answer ends the start in time") {
  for (const std::uint32_t step : {7u, 9u, 10u, 8u}) {
    fixture f;
    f.port.mute = {step};
    const auto before = f.ex.now();
    CHECK_EQ(f.start(), said(error::host_timeout));
    CHECK((f.ex.now() - before).ns < vtr::time::seconds(11).ns);
  }
}
TEST_CASE("a start can be canceled at every step, and done again") {
  for (const std::uint32_t step : {7u, 9u, 10u, 8u}) {
    fixture f;
    f.port.mute = {step};
    vtr::io::cancel_source source;
    f.loop.after(vtr::time::milliseconds(50), [&] { source.request_cancel(); });
    CHECK_EQ(f.start(8, 4, source.token()), std::string("canceled"));
    CHECK_EQ(f.stop(), ok);
    CHECK(!f.returned.empty());
    f.port.mute.clear();
    CHECK_EQ(f.ready(), ok);
  }
}
TEST_CASE("an answer to a step that makes no sense ends the start") {
  const auto how = [](std::size_t answer, std::size_t at, std::uint8_t value) {
    std::size_t answers = 0;
    fixture f;
    f.port.edit = [&](std::vector<std::byte>& packet) {
      if (++answers == answer)
        packet[at] = std::byte{value};
    };
    return f.start();
  };
  const std::string nonsense = said(storvsc_error::bad_reply);
  CHECK_EQ(how(1, 0, 3), nonsense);  // no completion
  CHECK_EQ(how(2, 12, 1), nonsense); // another version than proposed
  CHECK_EQ(how(3, 26, 0), nonsense); // no transfer at all
  CHECK_EQ(how(3, 25, 1), ok);       // not whole pages
}
TEST_CASE("an answer that comes again is not the next step's") {
  fixture f;
  f.port.mute = {9};
  f.port.edit = [&f, first = true](std::vector<std::byte>& packet) mutable {
    if (std::exchange(first, false))
      f.loop.after(vtr::time::milliseconds(1), [&f, packet] {
        f.port.say(11, 0x1'ffff'ffffull, packet); // the first step's number
      });
  };
  CHECK_EQ(f.start(), said(error::host_timeout));
  CHECK_EQ(f.controller->stats().unexpected, std::uint64_t{1});
}
TEST_CASE("the most a request moves is whole pages of what the host takes") {
  fixture f;
  f.port.max_transfer = 0x2e00; // 23 blocks, of which 16 are whole pages
  CHECK_EQ(f.ready(), ok);
  CHECK_EQ(f.disk->geometry().max_transfer_blocks, 16u);
  fixture generous;
  generous.port.max_transfer = 0x800000;
  CHECK_EQ(generous.ready(), ok);
  CHECK_EQ(generous.disk->geometry().max_transfer_blocks, 512u);
}
TEST_CASE("a rescind while the controller starts ends the start") {
  fixture f;
  f.port.mute = {10};
  f.loop.after(vtr::time::milliseconds(50), [&] { f.host.rescind(f.port.device); });
  CHECK_EQ(f.start(), said(error::channel_ended));
}
TEST_CASE("a controller in use is not started again") {
  fixture f;
  CHECK_EQ(f.start(), ok);
  CHECK_EQ(f.start(), said(error::channel_in_use));
  CHECK(f.controller->running());
}
TEST_CASE("a start refused while another opens the channel leaves that one its configuration") {
  fixture f;
  f.port.mute = {10}; // so the start ends at its own bound
  std::string first, second;
  f.begin_start(first, vtr::time::seconds(3));
  f.begin_start(second, vtr::time::seconds(1));
  CHECK_EQ(second, said(error::channel_in_use));
  f.pass(vtr::time::milliseconds(2'900));
  CHECK_EQ(first, std::string());
  f.pass(vtr::time::milliseconds(200));
  CHECK_EQ(first, said(error::host_timeout));
}
TEST_CASE("a stop lets what is in flight end first") {
  fixture f;
  CHECK_EQ(f.ready(), ok);
  f.port.hold = true;
  std::array<model::pending_result, 3> results;
  for (std::uint8_t i = 0; i < 3; ++i)
    f.begin_write(results[i], i, 1, i);
  f.loop.after(vtr::time::seconds(20), [&f] { f.port.release(); });
  CHECK_EQ(f.stop(), ok);
  for (const auto& each : results)
    CHECK_EQ(each.how, ok);
}
TEST_CASE("a stop gives up on what the host does not complete, and gets its data back") {
  fixture f;
  CHECK_EQ(f.ready(), ok);
  f.port.hold = true;
  model::pending_result write;
  f.begin_write(write, 0, 1, 1);
  const auto before = f.ex.now();
  CHECK_EQ(f.stop(), ok);
  CHECK((f.ex.now() - before).ns < vtr::time::seconds(32).ns);
  CHECK_EQ(write.how, said(errc::timed_out));
  CHECK_EQ(f.data.out(), std::size_t{0});
}
TEST_CASE("a controller whose host does not let go is lost until it has") {
  fixture f;
  CHECK_EQ(f.ready(), ok);
  f.host.late[hv::channel_message_type::gpadl_teardown] = vtr::time::seconds(30);
  CHECK_EQ(f.stop(), said(hv::error::host_timeout));
  CHECK_EQ(f.stop(), ok); // nothing to do
  CHECK(f.start() != ok);
  f.host.late.clear();
  f.pass(vtr::time::seconds(60));
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.ready(), ok);
}
TEST_CASE("a controller destroyed without a stop releases nothing the host still has") {
  fixture f;
  CHECK_EQ(f.ready(), ok);
  f.port.hold = true;
  model::pending_result write;
  f.begin_write(write, 0, 1, 1);
  f.pass(vtr::time::seconds(300)); // it times out, and its lease stays
  CHECK_EQ(write.how, said(errc::timed_out));
  CHECK_EQ(f.data.out(), std::size_t{1});
  f.disk.reset();
  f.controller.reset();
  f.bus_fixture<>::pass(vtr::time::seconds(5));
  f.lost = 1;
}

// --- what a disk is -----------------------------------------------------------------------

TEST_CASE("a disk is what it says it is") {
  scsi_disk medium(1000, 4096);
  medium.read_only = true;
  medium.write_cache = false;
  fixture f(std::move(medium));
  CHECK_EQ(f.ready(), ok);
  const auto geometry = f.disk->geometry();
  CHECK_EQ(geometry.block_size, 4096u);
  CHECK_EQ(geometry.block_count, std::uint64_t{1000});
  CHECK_EQ(geometry.max_transfer_blocks, 64u);
  CHECK(geometry.read_only && !geometry.volatile_cache && geometry.native_fua);
  CHECK(geometry.queue_depth >= 16 && geometry.queue_depth <= 64);
  CHECK_EQ(f.port.count(0x9e), std::size_t{0});
}
TEST_CASE("a disk too large for the short question is asked the long one") {
  fixture f(scsi_disk(0x1'8000'0000));
  CHECK_EQ(f.ready(), ok);
  CHECK_EQ(f.disk->geometry().block_count, std::uint64_t{0x1'8000'0000});
  CHECK_EQ(f.write(0x1'7fff'ffff, 1, 5), ok);
  CHECK_EQ(f.port.count(0x8a), std::size_t{1});
}
TEST_CASE("nothing at an address, and no disk there, are told apart") {
  fixture f;
  scsi_disk drive;
  drive.kind = 5;
  f.port.attach(drive, 3);
  CHECK_EQ(f.start(), ok);
  hv::storvsc_disk nothing(*f.controller, {.lun = 2}), dvd(*f.controller, {.lun = 3});
  CHECK_EQ(f.open(nothing), said(storvsc_error::no_disk));
  CHECK_EQ(f.open(dvd), said(storvsc_error::not_a_disk));
}
TEST_CASE("a disk of blocks that no request could move is refused") {
  fixture f(scsi_disk(16, 0x80000));
  CHECK_EQ(f.ready(), said(storvsc_error::bad_reply));
}
TEST_CASE("a new disk has things to say first, and that is no failure") {
  fixture f;
  f.medium.attentions = {{6, 0x29, 0}, {6, 0x3f, 0x0e}, {6, 0x28, 0}, {6, 0x3f, 3}};
  CHECK_EQ(f.ready(), ok);
  CHECK_EQ(f.controller->stats().repeated, std::uint64_t{4});
  CHECK_EQ(f.write(0, 1, 1), ok);
}
TEST_CASE("a disk that is busy is asked again, for a time") {
  fixture f;
  f.medium.busy = 5;
  CHECK_EQ(f.ready(), ok);
  fixture never;
  never.medium.busy = 1'000'000;
  CHECK_EQ(never.start(), ok);
  const auto before = never.ex.now();
  CHECK_EQ(never.open(), said(storvsc_error::not_ready));
  CHECK((never.ex.now() - before).ns < vtr::time::seconds(11).ns);
  CHECK_EQ(never.port.heard.size(), std::size_t{100});
}
TEST_CASE("an answer about a disk that fails or makes no sense is a failure") {
  const auto how = [](std::uint8_t operation, model::scsi_ending end) {
    fixture f;
    f.port.ending = [&](std::uint8_t heard, model::scsi_ending& ending) {
      if (heard == operation)
        ending = end;
    };
    return f.ready();
  };
  const model::scsi_ending broken = model::refused_with({4, 0x44, 0});
  CHECK_EQ(how(0x12, broken), said(storvsc_error::command_failed));
  CHECK_EQ(how(0x25, broken), said(storvsc_error::command_failed));
  CHECK_EQ(how(0x1a, broken), ok);
  CHECK_EQ(how(0x12, {.transferred = 0}), said(storvsc_error::bad_reply));
  CHECK_EQ(how(0x25, {.transferred = 7}), said(storvsc_error::bad_reply));
  CHECK_EQ(how(0x25, {.transferred = 0xffff'ffff}), ok); // no more than was asked for
}
TEST_CASE("opening a disk can be canceled, and leaves it as it was") {
  fixture f;
  CHECK_EQ(f.ready(), ok);
  f.medium.blocks = 128;
  f.medium.attentions = {{6, 0x2a, 9}};
  CHECK_EQ(f.write(0, 1, 1), ok);
  CHECK(f.disk->changed());
  f.medium.busy = 1'000'000;
  vtr::io::cancel_source source;
  f.loop.after(vtr::time::milliseconds(50), [&] { source.request_cancel(); });
  CHECK_EQ(f.open(source.token()), std::string("canceled"));
  CHECK(f.disk->changed());
  CHECK_EQ(f.disk->geometry().block_count, std::uint64_t{256});
  f.medium.busy = 0;
  CHECK_EQ(f.write(1, 1, 2), ok);
  CHECK_EQ(f.open(), ok);
  CHECK(!f.disk->changed());
  CHECK_EQ(f.disk->geometry().block_count, std::uint64_t{128});
}
TEST_CASE("scratch memory that is too small is refused") {
  fixture f;
  CHECK_EQ(f.start(), ok);
  CHECK_EQ(f.open(*f.disk, {}, 63), said(error::bad_shared_memory));
  CHECK_EQ(f.open(*f.disk, {}, 64), ok);
  std::string how;
  std::array<std::uint8_t, 1> units{};
  f.run_all(finding(f, 0, units, 15, how));
  CHECK_EQ(how, said(error::bad_shared_memory));
}

// --- several disks, and several lives -----------------------------------------------------

TEST_CASE("the units of a target are found, more than there is room for included") {
  fixture f;
  std::array<scsi_disk, 3> more;
  f.port.attach(more[0], 4);
  f.port.attach(more[1], 200);
  f.port.attach(more[2], 1, 1);
  CHECK_EQ(f.start(), ok);
  std::array<std::uint8_t, 8> units{};
  std::string how;
  f.run_all(finding(f, 0, units, 4096, how));
  CHECK_EQ(how, std::string("3"));
  CHECK(units[0] == 0 && units[1] == 4 && units[2] == 200);
  f.run_all(finding(f, 1, units, 4096, how));
  CHECK_EQ(how, std::string("1"));
  CHECK_EQ(int{units[0]}, 1);
  f.run_all(finding(f, 0, units, 24, how)); // room for two
  CHECK_EQ(how, std::string("3"));
  f.port.disks.clear();
  f.run_all(finding(f, 0, units, 4096, how));
  CHECK_EQ(how, std::string("0"));
}
TEST_CASE("each disk of a controller has its own data and its own size") {
  fixture f;
  scsi_disk second(64, 4096);
  f.port.attach(second, 1);
  CHECK_EQ(f.ready(), ok);
  hv::storvsc_disk other(*f.controller, {.lun = 1});
  CHECK_EQ(f.open(other), ok);
  CHECK_EQ(f.write(5, 1, 1), ok);
  model::pending_result result;
  f.run_all(fixture::writing(other, 5, f.filled(1, 2, 4096), vtr::io::block_write::fua, result));
  CHECK_EQ(result.how, ok);
  f.medium.flush();
  CHECK(f.safe(5, 1, 1));
  const auto want = fixture::pattern(4096, 2);
  CHECK(std::equal(want.begin(), want.end(), second.stable.begin() + 5 * 4096));
}
TEST_CASE("a disk takes requests only once it is open, and again after each start") {
  fixture f;
  std::vector<std::byte> data;
  CHECK_EQ(f.start(), ok);
  CHECK_EQ(f.write(0, 1, 1), said(errc::closed));
  CHECK_EQ(f.open(), ok);
  CHECK_EQ(f.write(0, 1, 1), ok);
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.write(0, 1, 1), said(errc::closed));
  CHECK_EQ(f.flush(), said(errc::closed));
  CHECK_EQ(f.start(), ok);
  CHECK_EQ(f.read(0, 1, data), said(errc::closed));
  CHECK_EQ(f.open(), ok);
  CHECK_EQ(f.read(0, 1, data), ok);
  CHECK(data == fixture::pattern(512, 1));
}
