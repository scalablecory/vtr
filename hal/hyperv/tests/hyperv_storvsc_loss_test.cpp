// Writes that were in a cache when the driver could no longer know that this is the same disk
// with the same cache: it was reset, replaced or taken away, or its controller was started
// again. The next flush() must fail for them, once, and nothing else may use that up.
#include "storvsc_fixture.hpp"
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
using model::scsi_sense;
using vtr::errc;
using vtr::io::block_write;
using fixture = model::storvsc_fixture;

namespace {

constexpr vtr::time::duration moment = vtr::time::milliseconds(1);
constexpr scsi_sense reset{6, 0x29, 0};
constexpr std::array<scsi_sense, 2> replacements{{{6, 0x28, 0}, {6, 0x3f, 3}}};
const std::string ok = "ok";

// A fixture whose disk is open.
std::unique_ptr<fixture> ready(scsi_disk medium = scsi_disk{}) {
  auto f = std::make_unique<fixture>(std::move(medium));
  CHECK_EQ(f->ready(), ok);
  return f;
}
// Puts another disk in the place of the fixture's, which the next command but INQUIRY hears.
void replace(fixture& f, scsi_disk& other, scsi_sense sense = replacements[0]) {
  other.attentions = {sense};
  f.port.attach(other, 0);
}
std::string read(fixture& f) {
  std::vector<std::byte> data;
  return f.read(9, 1, data);
}
// The next flush fails, and only that one; what is written from then on is flushed.
void check_told_once(fixture& f) {
  CHECK_EQ(f.flush(), said(errc::io_failure));
  CHECK_EQ(f.flush(), ok);
  CHECK_EQ(f.write(1, 1, 1), ok);
  CHECK_EQ(f.flush(), ok);
}
// A write the host has, and whose completion a test gives with `complete`.
std::uint64_t begin_held_write(fixture& f, model::pending_result& out,
                               block_write option = block_write::none) {
  f.port.hold = true;
  f.begin_write(out, 0, 1, 1, option);
  f.pass(moment);
  CHECK_EQ(f.port.held(), std::size_t{1});
  const std::uint64_t id = f.port.held_id(0);
  f.port.hold = false;
  return id;
}
void complete(fixture& f, std::uint64_t id) {
  f.port.drop(id);
  f.port.complete(id, {.transferred = 512});
  f.pass(moment);
}

} // namespace

// --- another disk, or none --------------------------------------------------------------

TEST_CASE("writes unflushed when a request hears of another disk fail the next flush") {
  for (const scsi_sense sense : replacements) {
    for (const bool by_flush : {false, true}) {
      const auto f = ready();
      scsi_disk other;
      CHECK_EQ(f->write(0, 1, 1), ok);
      replace(*f, other, sense);
      CHECK_EQ(by_flush ? f->flush() : read(*f), said(errc::not_connected));
      CHECK_EQ(f->open(), ok);
      check_told_once(*f);
    }
  }
}
TEST_CASE("writes unflushed when open() itself hears of another disk fail the next flush") {
  for (const scsi_sense sense : replacements) {
    const auto f = ready();
    scsi_disk other;
    CHECK_EQ(f->write(0, 1, 1), ok);
    replace(*f, other, sense);
    CHECK_EQ(f->open(), ok);
    check_told_once(*f);
  }
}
TEST_CASE("writes unflushed when the disk was taken away fail the next flush once it is back") {
  for (const bool by_open : {false, true}) {
    const auto f = ready();
    CHECK_EQ(f->write(0, 1, 1), ok);
    f->port.detach(0);
    if (by_open)
      CHECK_EQ(f->open(), said(hv::storvsc_error::no_disk));
    else
      CHECK_EQ(f->flush(), said(errc::not_connected));
    f->port.attach(f->medium, 0);
    CHECK_EQ(f->open(), ok);
    check_told_once(*f);
  }
}
TEST_CASE("writes unflushed when open() finds something else than a disk fail the next flush") {
  const auto f = ready();
  scsi_disk drive;
  drive.kind = 5;
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.attach(drive, 0);
  CHECK_EQ(f->open(), said(hv::storvsc_error::not_a_disk));
  CHECK_EQ(read(*f), said(errc::not_connected));
  f->port.attach(f->medium, 0);
  CHECK_EQ(f->open(), ok);
  check_told_once(*f);
}
TEST_CASE("another disk loses nothing if all was flushed") {
  for (const bool by_open : {false, true}) {
    const auto f = ready();
    scsi_disk other;
    CHECK_EQ(f->write(0, 1, 1), ok);
    CHECK_EQ(f->flush(), ok);
    replace(*f, other);
    if (!by_open)
      CHECK_EQ(read(*f), said(errc::not_connected));
    CHECK_EQ(f->open(), ok);
    CHECK_EQ(f->flush(), ok);
  }
}
TEST_CASE(
    "an open() that hears of another disk and is canceled leaves the disk closed to requests") {
  const auto f = ready();
  scsi_disk other;
  replace(*f, other);
  vtr::io::cancel_source source;
  f->port.ending = [&](std::uint8_t, model::scsi_ending& ending) {
    if (ending.sense) // the attention: from then on the disk is busy
      other.busy = 1'000'000;
  };
  f->loop.after(vtr::time::milliseconds(50), [&] { source.request_cancel(); });
  CHECK_EQ(f->open(source.token()), std::string("canceled"));
  other.busy = 0;
  f->port.ending = {};
  CHECK_EQ(f->write(0, 1, 1), said(errc::not_connected));
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->write(0, 1, 1), ok);
}
TEST_CASE("a disk replaced while open() asks about it is asked everything again") {
  const auto f = ready();
  scsi_disk other(64, 4096);
  f->port.ending = [&](std::uint8_t operation, model::scsi_ending&) {
    if (operation == 0x25 && f->port.disks[0] != &other)
      replace(*f, other); // the first one has just told its size
  };
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->disk->geometry().block_size, 4096u);
  CHECK_EQ(f->disk->geometry().block_count, std::uint64_t{64});
}
TEST_CASE("a disk replaced again and again ends open() with an error") {
  const auto f = ready();
  f->port.ending = [&](std::uint8_t operation, model::scsi_ending&) {
    if (operation == 0x25)
      f->medium.attentions = {replacements[0]};
  };
  CHECK_EQ(f->open(), said(hv::storvsc_error::not_ready));
  CHECK(f->port.count(0x25) < 40);
}

// --- a controller started again ---------------------------------------------------------

TEST_CASE("writes unflushed at a stop() fail the next flush, though the stop was orderly") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->stop(), ok);
  CHECK_EQ(f->start(), ok);
  CHECK_EQ(f->open(), ok);
  check_told_once(*f);
}
TEST_CASE("writes unflushed at a rescind fail the next flush on the new channel") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->host.rescind(f->port.device);
  f->pass(moment);
  CHECK_EQ(f->stop(), ok);
  f->host.add(f->port.device);
  f->pass(moment);
  CHECK_EQ(f->start(), ok);
  CHECK_EQ(f->open(), ok);
  check_told_once(*f);
}
TEST_CASE("writes unflushed at a timeout fail the next flush after the restart") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.hold = true;
  model::pending_result late;
  f->begin_write(late, 1, 1, 1);
  f->pass(vtr::time::seconds(230));
  CHECK_EQ(late.how, said(errc::timed_out));
  CHECK_EQ(f->stop(), ok);
  f->port.hold = false;
  CHECK_EQ(f->start(), ok);
  CHECK_EQ(f->open(), ok);
  check_told_once(*f);
}
TEST_CASE("a disk opened again on the same channel loses nothing") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->flush(), ok);
  CHECK(f->safe(0, 1, 1));
}
TEST_CASE("a stop() after a flush loses nothing") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->flush(), ok);
  CHECK_EQ(f->stop(), ok);
  CHECK_EQ(f->start(), ok);
  CHECK_EQ(f->open(), ok);
  CHECK_EQ(f->flush(), ok);
}

// --- requests in flight across the change -----------------------------------------------

TEST_CASE("a write sent before a reset and completed after it fails the next flush") {
  const auto f = ready();
  model::pending_result write;
  const std::uint64_t id = begin_held_write(*f, write);
  f->medium.attentions = {reset};
  CHECK_EQ(read(*f), ok); // hears of the reset
  complete(*f, id);
  CHECK_EQ(write.how, ok);
  check_told_once(*f);
}
TEST_CASE("a write sent to a disk and completed after another took its place fails the flush") {
  for (const bool cache : {true, false}) { // of the new disk
    const auto f = ready();
    scsi_disk other;
    other.write_cache = cache;
    model::pending_result write;
    const std::uint64_t id = begin_held_write(*f, write);
    replace(*f, other);
    CHECK_EQ(f->open(), ok);
    complete(*f, id);
    CHECK_EQ(write.how, ok);
    check_told_once(*f);
  }
}
TEST_CASE("a write that is sent again after a reset is not lost by it") {
  const auto f = ready();
  f->medium.attentions = {reset};
  CHECK_EQ(f->write(0, 1, 1), ok);
  CHECK_EQ(f->flush(), ok);
  CHECK(f->safe(0, 1, 1));
}
TEST_CASE("a flush in flight when another disk took the place fails, and has then told") {
  const auto f = ready();
  scsi_disk other;
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.hold = true;
  model::pending_result flush;
  f->begin_flush(flush);
  f->pass(moment);
  f->port.hold = false;
  const std::uint64_t id = f->port.held_id(0);
  replace(*f, other);
  CHECK_EQ(f->open(), ok);
  f->port.drop(id);
  f->port.complete(id, {});
  f->pass(moment);
  CHECK_EQ(flush.how, said(errc::io_failure));
  CHECK_EQ(f->flush(), ok);
}
TEST_CASE("a flush does not tell for a write completed after it was asked for") {
  const auto f = ready();
  f->port.hold = true;
  model::pending_result early;
  f->begin_flush(early);
  f->pass(moment);
  f->port.hold = false;
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->medium.attentions = {reset};
  CHECK_EQ(read(*f), ok);
  f->port.release();
  f->pass(moment);
  CHECK_EQ(early.how, said(errc::io_failure));
  check_told_once(*f);
}
TEST_CASE("a flush abandoned by its caller tells nobody") {
  const auto f = ready();
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.hold = true;
  {
    auto flush = f->disk->flush();
    CHECK(!flush.await_ready());
    CHECK(flush.await_suspend(std::noop_coroutine()));
  }
  f->pass(moment);
  f->port.hold = false;
  f->medium.attentions = {reset};
  CHECK_EQ(read(*f), ok);
  f->port.release();
  f->pass(moment);
  check_told_once(*f);
}

// --- forced writes of a disk that has none of its own -----------------------------------

TEST_CASE("a forced write succeeds after a reset, and leaves the loss for flush() to tell") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->medium.attentions = {reset};
  CHECK_EQ(f->write(2, 1, 2, block_write::fua), ok); // hears of it, and is sent again
  CHECK_EQ(f->write(3, 1, 3, block_write::fua), ok);
  CHECK(f->safe(2, 1, 2));
  check_told_once(*f);
}
TEST_CASE("a forced write that fails for a reset leaves the other writes for flush() to tell") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  CHECK_EQ(f->write(0, 1, 1), ok);
  f->port.hold = true;
  model::pending_result write;
  f->begin_write(write, 2, 1, 2, block_write::fua);
  f->pass(moment);
  f->port.release(1);
  f->pass(moment);
  f->medium.attentions = {reset}; // for its flush to hear
  f->port.hold = false;
  f->port.release();
  f->pass(moment);
  CHECK_EQ(write.how, said(errc::io_failure));
  check_told_once(*f);
}
TEST_CASE("a forced write completed after a reset fails, as its cache may have been lost") {
  scsi_disk medium;
  medium.forced_writes = false;
  const auto f = ready(std::move(medium));
  model::pending_result write;
  const std::uint64_t id = begin_held_write(*f, write, block_write::fua);
  f->medium.attentions = {reset};
  CHECK_EQ(read(*f), ok);
  complete(*f, id);
  CHECK_EQ(write.how, said(errc::io_failure));
}
