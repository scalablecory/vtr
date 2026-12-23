// What can become of a disk's data on the simulated host: writes and flushes that end badly,
// late, twice or never, disks that change or go away, and requests at the limits. A write is
// "ok" only if the host said so for all of it.
#include "storvsc_fixture.hpp"
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hv = vtr::hyperv;
using model::said;
using model::scsi_disk;
using vtr::errc;
using vtr::io::block_write;
using fixture = model::storvsc_fixture;

namespace {

constexpr std::uint8_t write_10 = 0x2a, read_10 = 0x28, synchronize = 0x35;
constexpr vtr::time::duration moment = vtr::time::milliseconds(1);
const std::string ok = "ok", under_way;

// A fixture whose disk is open.
std::unique_ptr<fixture> ready(scsi_disk medium = scsi_disk{}) {
  auto f = std::make_unique<fixture>(std::move(medium));
  CHECK_EQ(f->ready(), ok);
  return f;
}
// Has the commands of one operation end otherwise than they did, though they were carried out.
void end_with(fixture& f, std::uint8_t operation, model::scsi_ending end) {
  f.port.ending = [operation, end](std::uint8_t heard, model::scsi_ending& ending) {
    if (heard == operation)
      ending = end;
  };
}

} // namespace

// --- writes -----------------------------------------------------------------------------

TEST_CASE("a write whose completion never comes times out, and the controller with it") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result write, other;
  f->begin_write(write, 0, 1, 1);
  f->pass(vtr::time::seconds(100));
  f->begin_read(other, 8, 1);
  f->pass(vtr::time::seconds(75));
  CHECK_EQ(write.how, under_way);
  f->pass(vtr::time::seconds(55)); // 230 s: the limit and a quarter have passed
  CHECK_EQ(write.how, said(errc::timed_out));
  CHECK_EQ(other.how, said(errc::timed_out));
  CHECK(!f->controller->running());
  // Nothing else is written where the old write may still land, and its data stays.
  CHECK_EQ(f->write(0, 1, 2), said(errc::timed_out));
  CHECK_EQ(f->data.out(), std::size_t{2});
  CHECK_EQ(f->stop(), ok);
  CHECK_EQ(f->data.out(), std::size_t{0});
  f->port.hold = false;
  CHECK_EQ(f->ready(), ok);
  CHECK_EQ(f->write(0, 1, 2), ok);
}
TEST_CASE("a write completed after it timed out gives its data back, and is no success") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result write;
  f->begin_write(write, 0, 1, 1);
  f->pass(vtr::time::seconds(230));
  CHECK_EQ(write.how, said(errc::timed_out));
  CHECK_EQ(f->data.out(), std::size_t{1});
  f->port.release();
  f->pass(moment);
  CHECK_EQ(f->data.out(), std::size_t{0});
  CHECK_EQ(f->controller->stats().writes, std::uint64_t{0});
}
TEST_CASE("requests that each end in time never time out") {
  const auto f = ready();
  for (int i = 0; i < 6; ++i) {
    f->port.hold = true;
    model::pending_result write;
    f->begin_write(write, 0, 1, 1);
    f->pass(vtr::time::seconds(170));
    f->port.release();
    f->pass(moment);
    CHECK_EQ(write.how, ok);
  }
}

TEST_CASE("a write completed short, or for more than there was, failed") {
  for (const std::uint32_t bytes : {0u, 512u, 1023u, 1025u, 0xffff'ffffu}) {
    const auto f = ready();
    end_with(*f, write_10, {.transferred = bytes});
    CHECK_EQ(f->write(0, 2, 1), said(errc::io_failure));
    CHECK_EQ(f->controller->stats().short_transfers, std::uint64_t{1});
    CHECK_EQ(f->controller->stats().writes, std::uint64_t{0});
    CHECK_EQ(f->data.out(), std::size_t{0});
  }
}
TEST_CASE("a write completed with an error failed, whatever length the host gives") {
  struct {
    model::scsi_ending end;
    errc want;
  } const cases[] = {
      {{.adapter = 4, .transferred = 512}, errc::io_failure},
      {{.adapter = 0, .transferred = 512}, errc::io_failure}, // "pending"
      {{.adapter = 1, .disk = 2, .transferred = 512}, errc::io_failure},
      {{.adapter = 0x84, .disk = 2, .transferred = 512, .sense = model::scsi_sense{3, 0x0c, 0}},
       errc::io_failure},
      {{.adapter = 0x84, .disk = 2, .transferred = 512, .sense = model::scsi_sense{1, 0x18, 0}},
       errc::io_failure}, // "recovered"
      {{.adapter = 0x84, .disk = 2, .transferred = 512, .sense = model::scsi_sense{11, 0, 0}},
       errc::io_failure}, // aborted
      {{.adapter = 9, .transferred = 512}, errc::timed_out},
  };
  for (const auto& each : cases) {
    const auto f = ready();
    end_with(*f, write_10, each.end);
    CHECK_EQ(f->write(0, 1, 1), said(each.want));
    // It may have been carried out, so the driver did not send it again.
    CHECK_EQ(f->port.count(write_10), std::size_t{1});
    REQUIRE(f->disk->last_failure().has_value());
    CHECK_EQ(int{f->disk->last_failure()->adapter}, int{each.end.adapter});
  }
}
TEST_CASE("a success that the host's own status contradicts is a failure, and is counted") {
  const auto f = ready();
  end_with(*f, write_10, {.host_status = 0xc0000185, .transferred = 512});
  CHECK_EQ(f->write(0, 1, 1), said(errc::io_failure));
  CHECK_EQ(f->controller->stats().contradictory, std::uint64_t{1});
}
TEST_CASE("a completion that makes no sense fails its request and gives its data back") {
  const auto f = ready();
  f->port.edit_completion = [](std::vector<std::byte>& packet) { packet[0] = std::byte{3}; };
  CHECK_EQ(f->write(0, 1, 1), said(errc::io_failure));
  f->port.edit_completion = [](std::vector<std::byte>& packet) { packet.resize(48); };
  CHECK_EQ(f->write(0, 1, 1), said(errc::io_failure));
  CHECK_EQ(f->controller->stats().unexpected, std::uint64_t{2});
  CHECK_EQ(f->data.out(), std::size_t{0});
}

TEST_CASE("a write the disk had something to say before is sent again, and carried out once") {
  const auto f = ready();
  f->medium.attentions = {{6, 0x29, 0}, {6, 0x2a, 9}};
  CHECK_EQ(f->write(3, 1, 7), ok);
  CHECK_EQ(f->port.count(write_10), std::size_t{3});
  CHECK_EQ(f->controller->stats().repeated, std::uint64_t{2});
  CHECK_EQ(f->flush(), ok);
  CHECK(f->safe(3, 1, 7));
}
TEST_CASE("a disk that always has something to say fails the write in the end") {
  const auto f = ready();
  f->medium.attentions.assign(1000, {6, 0x5a, 0});
  CHECK_EQ(f->write(0, 1, 1), said(errc::io_failure));
  CHECK_EQ(f->port.count(write_10), std::size_t{9});
}
TEST_CASE("a busy disk is the caller's to try again, and is said at once") {
  const auto f = ready();
  f->medium.busy = 1;
  CHECK_EQ(f->write(0, 1, 1), said(errc::no_buffer_space));
  CHECK_EQ(f->port.count(write_10), std::size_t{1});
  CHECK_EQ(f->write(0, 1, 1), ok);
}

// --- completions that lie about which request they end ----------------------------------

TEST_CASE("completions that come twice, one request at a time, are taken once") {
  const auto f = ready();
  f->port.twice = true;
  std::vector<std::byte> data;
  // More often than there are slots.
  for (unsigned i = 0; i < 80; ++i) {
    CHECK_EQ(f->write(i % 8, 1, static_cast<std::uint8_t>(i)), ok);
    CHECK_EQ(f->read(i % 8, 1, data), ok);
    CHECK(data == fixture::pattern(512, static_cast<std::uint8_t>(i)));
  }
}
TEST_CASE("a completion that comes twice ends no other request in flight") {
  const auto f = ready();
  f->port.hold = true;
  std::array<model::pending_result, 3> writes;
  for (std::uint8_t i = 0; i < 3; ++i)
    f->begin_write(writes[i], i, 1, i);
  f->pass(moment);
  f->port.twice = true;
  f->port.release(1);
  f->pass(moment);
  CHECK_EQ(writes[0].how, ok);
  CHECK_EQ(writes[1].how, under_way);
  CHECK_EQ(writes[2].how, under_way);
  CHECK_EQ(f->controller->stats().unexpected, std::uint64_t{1});
  // The channel takes as many completions as were asked for, so the last true one is missing.
  f->port.twice = false;
  f->port.release();
  f->pass(vtr::time::seconds(230));
  CHECK_EQ(writes[1].how, ok);
  CHECK_EQ(writes[2].how, said(errc::timed_out));
}
TEST_CASE("a write's completion given twice is not taken for the flush's that follows it") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  f->port.hold = true;
  model::pending_result write;
  f->begin_write(write, 0, 1, 1, block_write::fua);
  f->pass(moment);
  f->port.twice = true;
  f->port.release(1);
  f->pass(moment);
  CHECK_EQ(f->port.held(), std::size_t{1}); // the flush
  CHECK_EQ(write.how, under_way);
  CHECK_EQ(f->controller->stats().unexpected, std::uint64_t{1});
  CHECK(!f->safe(0, 1, 1));
  CHECK_EQ(f->stop(), ok);
  CHECK_EQ(write.how, said(errc::timed_out));
}
TEST_CASE("a completion with a number nobody gave ends nothing") {
  const auto f = ready();
  f->port.hold = true;
  std::array<model::pending_result, 6> writes;
  for (std::uint8_t i = 0; i < 6; ++i)
    f->begin_write(writes[i], i, 1, i);
  f->pass(moment);
  const std::uint64_t id = f->port.held_id(0);
  for (const std::uint64_t wrong :
       {id ^ 64, id + (std::uint64_t{1} << 32), id - (std::uint64_t{1} << 32), id | 0xffff'ffff})
    f->port.complete(wrong, {.transferred = 512});
  f->pass(moment);
  for (const auto& each : writes)
    CHECK_EQ(each.how, under_way);
  CHECK_EQ(f->controller->stats().unexpected, std::uint64_t{4});
  CHECK_EQ(f->data.out(), std::size_t{6});
  CHECK_EQ(f->stop(), ok);
}

// --- flushes and forced writes ----------------------------------------------------------

TEST_CASE("a flush goes to the host even if the disk says that it has no cache") {
  scsi_disk medium;
  medium.write_cache = false;
  const auto f = ready(std::move(medium));
  CHECK_EQ(f->flush(), ok);
  CHECK_EQ(f->port.count(synchronize), std::size_t{1});
}
TEST_CASE("a flush the host refuses is a failure") {
  const auto f = ready();
  f->medium.refuses_flush = true;
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->flush(), said(errc::io_failure));
  CHECK_EQ(f->controller->stats().flushes, std::uint64_t{0});
}
TEST_CASE("a flush whose completion never comes times out") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result flush;
  f->begin_flush(flush);
  f->pass(vtr::time::seconds(230));
  CHECK_EQ(flush.how, said(errc::timed_out));
}
TEST_CASE("a forced write is the disk's own where it has one") {
  const auto f = ready();
  CHECK_EQ(f->write(2, 1, 9, block_write::fua), ok);
  CHECK_EQ(f->port.count(synchronize), std::size_t{0});
  CHECK(f->safe(2, 1, 9));
}
TEST_CASE("a forced write of a disk without them fails if its flush does") {
  scsi_disk medium;
  medium.forced_writes = false;
  medium.refuses_flush = true;
  const auto f = ready(std::move(medium));
  CHECK_EQ(f->write(0, 1, 1, block_write::fua), said(errc::io_failure));
  CHECK_EQ(f->port.count(write_10), std::size_t{1});
  CHECK_EQ(f->port.count(synchronize), std::size_t{1});
  CHECK_EQ(f->data.out(), std::size_t{0});
}
TEST_CASE("a forced write that fails is not followed by its flush") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  end_with(*f, write_10, {.transferred = 100});
  CHECK_EQ(f->write(0, 1, 1, block_write::fua), said(errc::io_failure));
  CHECK_EQ(f->port.count(synchronize), std::size_t{0});
}

TEST_CASE("a disk reset with writes in its cache fails the next flush, once") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->medium.lose_power();
  f->medium.attentions = {{6, 0x29, 0}};
  std::vector<std::byte> data;
  CHECK_EQ(f->read(5, 1, data), ok); // the read is told of the reset
  CHECK_EQ(f->flush(), said(errc::io_failure));
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->flush(), ok);
  CHECK(f->safe(0, 1, 1));
}
TEST_CASE("the flush that is told of the reset fails, and so does every other in flight") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.hold = true;
  std::array<model::pending_result, 2> flushes;
  for (auto& each : flushes)
    f->begin_flush(each);
  f->pass(moment);
  f->medium.lose_power();
  f->medium.attentions = {{6, 0x29, 0}};
  f->port.hold = false;
  f->port.release();
  f->pass(moment);
  for (const auto& each : flushes)
    CHECK_EQ(each.how, said(errc::io_failure));
  CHECK_EQ(f->flush(), ok);
}
TEST_CASE("a forced write whose flush is told of the reset fails") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  f->port.hold = true;
  model::pending_result write;
  f->begin_write(write, 0, 1, 1, block_write::fua);
  f->pass(moment);
  f->port.release(1);
  f->pass(moment);
  f->medium.lose_power();
  f->medium.attentions = {{6, 0x29, 0}};
  f->port.hold = false;
  f->port.release();
  f->pass(moment);
  CHECK_EQ(write.how, said(errc::io_failure));
}
TEST_CASE("a reset with nothing in the cache loses nothing") {
  const auto flushed = ready();
  CHECK_EQ(flushed->write(0, 1, 1), ok);
  CHECK_EQ(flushed->flush(), ok);
  CHECK_EQ(flushed->write(1, 1, 1, block_write::fua), ok);
  flushed->medium.attentions = {{6, 0x29, 0}};
  CHECK_EQ(flushed->flush(), ok);
  scsi_disk medium;
  medium.write_cache = false;
  const auto cacheless = ready(std::move(medium));
  CHECK_EQ(cacheless->write(0, 1, 1), ok);
  cacheless->medium.attentions = {{6, 0x29, 0}};
  CHECK_EQ(cacheless->flush(), ok);
}
TEST_CASE("a write completed after a flush was asked for is not covered by it") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result flush;
  f->begin_flush(flush);
  f->pass(moment);
  f->port.hold = false;
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.release();
  f->pass(moment);
  CHECK_EQ(flush.how, ok);
  f->medium.attentions = {{6, 0x29, 0}};
  CHECK_EQ(f->flush(), said(errc::io_failure));
}

// --- disks and controllers that change or go away ---------------------------------------

TEST_CASE("a rescind with writes in flight fails them; their data comes back if the host says so") {
  for (const bool answers : {true, false}) {
    const auto f = ready();
    f->host.answers_rescinded = answers;
    f->host.closes_after = vtr::time::milliseconds(300);
    f->port.hold = true;
    std::array<model::pending_result, 4> writes;
    for (std::uint8_t i = 0; i < 4; ++i)
      f->begin_write(writes[i], i, 1, i);
    f->pass(moment);
    CHECK_EQ(f->port.held(), std::size_t{4});
    f->host.rescind(f->port.device);
    f->pass(moment);
    for (const auto& each : writes)
      CHECK_EQ(each.how, said(errc::not_connected));
    CHECK_EQ(f->data.out(), std::size_t{4}); // the host may still read it
    CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
    CHECK_EQ(f->stop(), ok);
    CHECK(f->returned.empty() == !answers);
    f->lost = answers ? 0 : 4; // a host that says nothing keeps them
    CHECK_EQ(f->data.out(), f->lost);
    // Either way the controller starts again when it comes back.
    f->port.hold = false;
    f->host.add(f->port.device);
    f->pass(moment);
    CHECK_EQ(f->ready(), ok);
    CHECK_EQ(f->write(0, 1, 1), ok);
  }
}
TEST_CASE("a corrupt ring fails what is in flight and keeps its data until the stop") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result write;
  f->begin_write(write, 0, 1, 1);
  f->pass(moment);
  f->host.set_index(*f->port.channel(), true, 0, 3);
  f->host.interrupt(*f->port.channel());
  f->pass(moment);
  CHECK_EQ(write.how, said(errc::io_failure));
  CHECK_EQ(f->data.out(), std::size_t{1});
  CHECK_EQ(f->stop(), ok);
  CHECK_EQ(f->data.out(), std::size_t{0});
}
TEST_CASE("a disk taken away fails its requests without asking the host again") {
  const auto f = ready();
  f->port.detach(0);
  f->port.say_operation(11);
  CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
  CHECK_EQ(f->controller->bus_changes(), std::uint64_t{1});
  const std::size_t heard = f->port.heard.size();
  std::vector<std::byte> data;
  CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
  CHECK_EQ(f->read(0, 1, data), said(errc::not_connected));
  CHECK_EQ(f->flush(), said(errc::not_connected));
  CHECK_EQ(f->port.heard.size(), heard);
  CHECK(f->controller->running()); // the others go on
  f->port.attach(f->medium, 0);
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->write(0, 1, 1), ok);
}
TEST_CASE("a write that finds another disk in the place of its own is not sent to it") {
  for (const model::scsi_sense sense : {model::scsi_sense{6, 0x28, 0}, {6, 0x3f, 3}}) {
    const auto f = ready();
    f->medium.attentions = {sense};
    CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
    CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
    CHECK_EQ(f->port.count(write_10), std::size_t{1});
    CHECK_EQ(f->open(), ok);
    CHECK_EQ(f->write(0, 1, 1), ok);
  }
}
TEST_CASE("a disk that shrinks fails what lies past its end, and says that it changed") {
  const auto f = ready();
  f->medium.blocks = 100;
  CHECK_EQ(f->write(100, 1, 1), said(errc::out_of_range));
  CHECK(f->disk->changed());
  CHECK_EQ(f->write(99, 1, 1), ok);
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->write(100, 1, 1), said(errc::invalid_argument));
}
TEST_CASE("a disk that grows has its new blocks once it was opened again") {
  const auto f = ready();
  f->medium = scsi_disk(512);
  f->medium.attentions = {{6, 0x2a, 9}};
  CHECK_EQ(f->write(255, 1, 1), ok);
  CHECK(f->disk->changed());
  CHECK_EQ(f->write(256, 1, 1), said(errc::invalid_argument));
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->write(511, 1, 1), ok);
}
TEST_CASE("a read-only disk is sent no write") {
  scsi_disk medium;
  medium.read_only = true;
  const auto f = ready(std::move(medium));
  CHECK_EQ(f->write(0, 1, 1), said(errc::read_only));
  CHECK_EQ(f->port.count(write_10), std::size_t{0});
  std::vector<std::byte> data;
  CHECK_EQ(f->read(0, 1, data), ok);
}
TEST_CASE("a disk that becomes read-only fails the write that finds out, and those after") {
  const auto f = ready();
  f->medium.read_only = true;
  CHECK_EQ(f->write(0, 1, 1), said(errc::read_only));
  CHECK_EQ(f->write(0, 1, 1), said(errc::read_only));
  CHECK_EQ(f->port.count(write_10), std::size_t{1});
  CHECK(f->disk->geometry().read_only);
}

// --- limits -----------------------------------------------------------------------------

TEST_CASE("a request of the most the host takes goes through from any place in a page") {
  const auto f = ready(scsi_disk(2048));
  const std::uint32_t most = f->disk->geometry().max_transfer_blocks;
  CHECK_EQ(most, 512u);
  const auto want = fixture::pattern(most * std::size_t{512}, 3);
  for (const std::uint32_t offset : {0u, 4u, 4092u}) {
    vtr::lease data = f->data.take(most * std::size_t{512} + 4096);
    data.set_region(offset, 0);
    std::ranges::copy(want, data.append(most * 512).begin());
    model::pending_result write;
    f->run_all(fixture::writing(*f->disk, 1000, std::move(data), block_write::fua, write));
    CHECK_EQ(write.how, ok);
    CHECK(f->safe(1000, most, 3));
    model::pending_result read;
    vtr::lease room = f->data.take(most * std::size_t{512} + 4096);
    room.set_region(offset, 0);
    f->run_all(fixture::reading(*f->disk, 1000, most, std::move(room), read));
    CHECK_EQ(read.how, ok);
    CHECK(read.data == want);
  }
  CHECK_EQ(f->port.largest, 0x40000u);
  CHECK_EQ(f->write(0, most + 1, 1), said(errc::invalid_argument));
}
TEST_CASE("requests past the last slot are refused at once, their data given back") {
  const auto f = std::make_unique<fixture>();
  CHECK_EQ(f->start(32, 16), ok);
  CHECK_EQ(f->open(), ok);
  f->port.hold = true;
  std::vector<model::pending_result> writes(hv::storvsc_requests + 3);
  for (std::size_t i = 0; i < writes.size(); ++i)
    f->begin_write(writes[i], i, 1, static_cast<std::uint8_t>(i));
  for (std::size_t i = hv::storvsc_requests; i < writes.size(); ++i)
    CHECK_EQ(writes[i].how, said(errc::no_buffer_space));
  CHECK_EQ(f->data.out(), hv::storvsc_requests);
  f->port.release();
  f->pass(moment);
  for (std::size_t i = 0; i < hv::storvsc_requests; ++i)
    CHECK_EQ(writes[i].how, ok);
}
TEST_CASE("a full ring refuses a request at once, and takes one when there is room") {
  const auto f = std::make_unique<fixture>();
  CHECK_EQ(f->start(4, 2), ok); // a page of data each way
  CHECK_EQ(f->open(), ok);
  f->port.channel()->paused = true;
  std::vector<model::pending_result> writes(hv::storvsc_requests);
  std::size_t refused = 0;
  for (std::size_t i = 0; i < writes.size(); ++i) {
    f->begin_write(writes[i], i, 1, static_cast<std::uint8_t>(i));
    refused += writes[i].how == said(errc::no_buffer_space) ? 1 : 0;
  }
  CHECK(refused > 0 && refused < writes.size());
  CHECK(writes.size() - refused >= f->disk->geometry().queue_depth);
  f->host.resume(*f->port.channel());
  f->pass(moment);
  CHECK_EQ(f->data.out(), std::size_t{0});
  CHECK_EQ(f->write(0, 1, 1), ok);
}
TEST_CASE("the depth a disk gives is what the ring takes of the largest requests") {
  const auto f = std::make_unique<fixture>(scsi_disk(4096));
  CHECK_EQ(f->start(4, 2), ok);
  CHECK_EQ(f->open(), ok);
  const auto geometry = f->disk->geometry();
  CHECK(geometry.queue_depth > 1 && geometry.queue_depth < hv::storvsc_requests);
  f->port.channel()->paused = true;
  std::vector<model::pending_result> reads(geometry.queue_depth);
  for (auto& each : reads) {
    vtr::lease room = f->data.take(geometry.max_transfer_blocks * std::size_t{512} + 4096);
    room.set_region(2048, 0); // one page more than an aligned one
    vtr::start_detached(
        fixture::reading(*f->disk, 0, geometry.max_transfer_blocks, std::move(room), each));
    CHECK_EQ(each.how, under_way);
  }
  f->host.resume(*f->port.channel());
  f->pass(moment);
  for (const auto& each : reads)
    CHECK_EQ(each.how, ok);
}
TEST_CASE("a flush that finds no room after its write is sent when there is some") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = std::make_unique<fixture>(std::move(medium));
  CHECK_EQ(f->start(4, 2), ok);
  CHECK_EQ(f->open(), ok);
  f->port.hold = true;
  model::pending_result forced;
  f->begin_write(forced, 0, 1, 1, block_write::fua);
  f->pass(moment);
  // The host reads no more, others fill the ring, and the write is completed.
  f->port.channel()->paused = true;
  std::vector<model::pending_result> others(hv::storvsc_requests - 1);
  for (auto& each : others)
    f->begin_flush(each);
  CHECK_EQ(others.back().how, said(errc::no_buffer_space));
  f->port.release(1);
  const std::uint64_t sleeps = f->loop.sleeps;
  f->pass(moment);
  CHECK(f->loop.sleeps - sleeps < 10); // it waits, and does not spin
  CHECK_EQ(forced.how, under_way);
  // The host is asked to say when there is room (the ring's field 3): nothing else may wake it.
  CHECK(f->host.index(*f->port.channel(), false, 3) != 0);
  f->port.hold = false;
  f->host.resume(*f->port.channel());
  f->pass(moment);
  CHECK_EQ(forced.how, ok);
  CHECK(f->safe(0, 1, 1));
}
TEST_CASE("many requests in flight each get their own data") {
  const auto f = ready();
  f->port.hold = true;
  std::array<model::pending_result, 16> writes, reads;
  for (std::uint8_t i = 0; i < 16; ++i)
    f->begin_write(writes[i], i * 4u, 4, i);
  CHECK_EQ(f->port.deepest, std::size_t{16});
  f->port.release();
  f->pass(moment);
  for (std::uint8_t i = 0; i < 16; ++i)
    f->begin_read(reads[i], i * 4u, 4);
  f->port.release();
  f->pass(moment);
  for (std::uint8_t i = 0; i < 16; ++i) {
    CHECK_EQ(writes[i].how, ok);
    CHECK(reads[i].data == fixture::pattern(2048, i));
  }
  CHECK_EQ(f->controller->stats().reads, std::uint64_t{16});
}
TEST_CASE("a read completed short gives no data") {
  const auto f = ready();
  end_with(*f, read_10, {.transferred = 511});
  std::vector<std::byte> data;
  CHECK_EQ(f->read(0, 1, data), said(errc::io_failure));
  CHECK(data.empty());
}

// --- callers that go away ---------------------------------------------------------------

TEST_CASE("a write abandoned by its caller keeps its data until the host is done with it") {
  const auto f = ready();
  f->port.hold = true;
  {
    auto write = f->disk->write_blocks(0, f->filled(1, 1));
    CHECK(!write.await_ready());
    CHECK(write.await_suspend(std::noop_coroutine()));
  }
  CHECK_EQ(f->data.out(), std::size_t{1});
  f->disk.reset(); // nothing of it is needed any more
  f->port.release();
  f->pass(moment);
  CHECK_EQ(f->data.out(), std::size_t{0});
}
TEST_CASE("a caller that is told of an end may destroy the controller") {
  for (const bool fails : {false, true}) {
    const auto f = ready();
    f->port.hold = true;
    std::string how;
    const auto gone = [](fixture& all, std::string& out) -> vtr::task<void> {
      model::pending_result own;
      co_await fixture::writing(*all.disk, 0, all.filled(1, 1), block_write::none, own);
      out = own.how;
      all.disk.reset();
      all.controller.reset();
    };
    vtr::start_detached(gone(*f, how));
    if (fails)
      f->host.rescind(f->port.device);
    else
      f->port.release();
    // One turn of the loop at a time: it must not poll a controller that is gone.
    for (int turn = 0; f->controller && turn < 1000; ++turn) {
      f->bus_fixture<>::pass(vtr::time::microseconds(1));
      if (f->controller)
        (void)f->controller->poll();
    }
    CHECK(!f->controller);
    CHECK_EQ(how, fails ? said(errc::not_connected) : ok);
    f->lost = fails ? 1 : 0; // the host still had it
  }
}
