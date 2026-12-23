// ioring::block_file against the block contract, cached and unbuffered; what becomes durable
// and how; and its refusals.
#include "ioring_fixtures.hpp"

#include "../src/system.hpp"

#include <vtr/io/testing/block_contract.hpp>

using namespace vtr;
using namespace vtr::ioring::testing;

namespace {
void contract(file_fixture& f) {
  for (const char* name : io::testing::block_case_names) {
    const auto r = io::testing::run_block_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
}
} // namespace

TEST_CASE("ioring block_file: passes the block contract through the system cache") {
  file_fixture f;
  CHECK_EQ(f.dev.geometry().block_count, 2048u); // 1 MiB of 512-byte blocks
  CHECK_EQ(f.dev.geometry().buffer_alignment, 1u);
  CHECK_EQ(f.dev.geometry().queue_depth, 256u);
  CHECK(!f.dev.geometry().native_fua);
  contract(f);
}

TEST_CASE("ioring block_file: passes the block contract unbuffered with 4096-byte blocks") {
  file_fixture f({.block_size = 4096, .direct = true});
  CHECK(f.dev.geometry().buffer_alignment >= 512u);
  CHECK(f.dev.geometry().native_fua);
  contract(f);
}

TEST_CASE("ioring block_file: a write lands at its block's offset") {
  file_fixture f({.block_size = 4096});
  ending e;
  REQUIRE(f.run(write_from(f.dev, 5, f.filled(4096, 0x3c), &e)));
  CHECK(e.status && *e.status == 4096u);
  CHECK_EQ(f.scratch.byte_at(5 * 4096 - 1), 0);
  CHECK_EQ(f.scratch.byte_at(5 * 4096), 0x3c);
  CHECK_EQ(f.scratch.byte_at(6 * 4096 - 1), 0x3c);
  CHECK_EQ(f.scratch.byte_at(6 * 4096), 0);
}

TEST_CASE("ioring block_file: a durable write is flushed when cached and written through when "
          "unbuffered") {
  static FILE_WRITE_FLAGS asked;
  static decltype(&::BuildIoRingWriteFile) real;
  real = ioring::functions().write;
  const replaced spy(
      ioring::functions().write,
      +[](HIORING ring, IORING_HANDLE_REF file, IORING_BUFFER_REF from, UINT32 bytes, UINT64 at,
          FILE_WRITE_FLAGS flags, UINT_PTR data, IORING_SQE_FLAGS entry) {
        asked = flags;
        return real(ring, file, from, bytes, at, flags, data, entry);
      });
  for (const bool direct : {false, true}) {
    file_fixture f({.block_size = 4096, .direct = direct});
    ending e;
    REQUIRE(f.run(write_from(f.dev, 0, f.filled(4096, 1), &e)));
    CHECK(e.status && *e.status == 4096u);
    CHECK_EQ(int(asked), int(FILE_WRITE_FLAGS_NONE));
    CHECK_EQ(f.files.stats().flushes, 0u);
    REQUIRE(f.run(write_from(f.dev, 0, f.filled(4096, 1), &e, io::block_write::fua)));
    CHECK(e.status && *e.status == 4096u);
    CHECK_EQ(int(asked), int(direct ? FILE_WRITE_FLAGS_WRITE_THROUGH : FILE_WRITE_FLAGS_NONE));
    CHECK_EQ(f.files.stats().flushes, direct ? 0u : 1u);
  }
}

TEST_CASE("ioring block_file: a file that shrank under it gives a short read: io_failure thrown, "
          "the lease back in its pool") {
  file_fixture f;
  // The geometry still says 2048 blocks; the file now ends half-way through block 10.
  f.scratch.resize(10 * 512 + 256);
  ending e;
  for (const std::uint64_t block : {10u, 11u}) {
    REQUIRE(f.run(read_into(f.dev, block, f.buffer(), &e)));
    CHECK(!e.status);
    CHECK(e.code == io::error::io_failure);
    CHECK(e.kind == thrown::io_failure);
    CHECK_EQ(f.pool.available(), buffer_count);
  }
  REQUIRE(f.run(read_into(f.dev, 9, f.buffer(), &e)));
  CHECK(e.status && *e.status == 512u);
}

TEST_CASE("ioring block_file: refuses bad options, small files, and what is not a file") {
  iocp::port p;
  ioring::ring r(p);
  const auto refused = [&](const char* path, const ioring::block_options& o, io::error code) {
    const auto got = open_file(r, path, o);
    return got.kind == thrown::invalid_argument && got.code == code;
  };
  const scratch_file small(511);
  CHECK(refused(small.path(), {}, io::error::invalid_argument));
  const scratch_file ok(4096);
  CHECK(refused(ok.path(), {.block_size = 768}, io::error::invalid_argument));
  CHECK(refused(ok.path(), {.block_size = 256}, io::error::invalid_argument));
  CHECK(refused(ok.path(), {.max_transfer_blocks = 0}, io::error::invalid_argument));
  CHECK(refused("\xff.bin", {}, io::error::invalid_argument)); // not UTF-8
  CHECK(refused("NUL", {}, io::error::unsupported));
  const auto missing = open_file(r, "no-such-file-here");
  CHECK(missing.kind == thrown::io_failure);
  CHECK(missing.code == io::error::io_failure);
  // The part of a block at the end is not addressable.
  const scratch_file odd(4096 + 100);
  const auto part = open_file(r, odd.path());
  REQUIRE(part.kind == thrown::none);
  CHECK_EQ(part.file.geometry().block_count, 8u);
}

TEST_CASE("ioring block_file: a read-only file refuses writes and has nothing to flush") {
  file_fixture f({.read_only = true});
  CHECK(f.dev.geometry().read_only);
  ending e;
  REQUIRE(f.run(write_from(f.dev, 0, f.filled(512, 1), &e)));
  CHECK(e.code == io::error::read_only);
  CHECK(e.kind == thrown::state_conflict);
  CHECK_EQ(f.pool.available(), buffer_count);
  REQUIRE(f.run(flush_all(f.dev, &e)));
  CHECK(e.status.has_value());
  CHECK_EQ(f.files.stats().flushes, 0u);
}

TEST_CASE("ioring block_file: a closed file refuses every operation as closed") {
  file_fixture f;
  f.dev.close();
  ending e;
  const auto closed = [&] {
    return e.code == io::error::closed && e.kind == thrown::state_conflict;
  };
  REQUIRE(f.run(read_into(f.dev, 0, f.buffer(), &e)));
  CHECK(closed());
  REQUIRE(f.run(write_from(f.dev, 0, f.filled(512, 1), &e)));
  CHECK(closed());
  REQUIRE(f.run(flush_all(f.dev, &e)));
  CHECK(closed());
  CHECK_EQ(f.pool.available(), buffer_count);
}

TEST_CASE("ioring block_file: a flush does not hold the loop") {
  static PTP_SIMPLE_CALLBACK work;
  static void* context;
  // The pool's thread that has not come to it yet: the flush runs when the test says so.
  const replaced later(
      ioring::functions().start_work,
      +[](PTP_SIMPLE_CALLBACK run, PVOID with, PTP_CALLBACK_ENVIRON) {
        work = run;
        context = with;
        return TRUE;
      });
  file_fixture f;
  ending flushed;
  ending read;
  start_detached(flush_all(f.dev, &flushed));
  REQUIRE(f.run(read_into(f.dev, 0, f.buffer(), &read)));
  CHECK(read.status.has_value());
  CHECK(!flushed.done);
  work(nullptr, context);
  CHECK(!flushed.done); // it ends from the port
  CHECK(turn_until(f.events, [&] { return flushed.done; }));
  CHECK(flushed.status.has_value());
}

TEST_CASE("ioring block_file: a flush that ends while the loop sleeps wakes it") {
  static PTP_SIMPLE_CALLBACK work;
  const replaced slow(
      ioring::functions().start_work,
      +[](PTP_SIMPLE_CALLBACK run, PVOID with, PTP_CALLBACK_ENVIRON around) {
        work = run;
        return ::TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE i, PVOID slot) {
              ::Sleep(20);
              work(i, slot);
            },
            with, around);
      });
  file_fixture f;
  ending e;
  start_detached(flush_all(f.dev, &e));
  f.events.wait(now() + time::seconds(5));
  CHECK(e.done);
}

TEST_CASE("ioring block_file: a flush Windows has no thread for fails at once with "
          "no_buffer_space") {
  file_fixture f;
  ending e;
  {
    const replaced none(
        ioring::functions().start_work,
        +[](PTP_SIMPLE_CALLBACK, PVOID, PTP_CALLBACK_ENVIRON) { return FALSE; });
    REQUIRE(f.run(flush_all(f.dev, &e)));
    CHECK(!e.status);
    CHECK(e.code == io::error::no_buffer_space);
    CHECK(e.kind == thrown::none);
    // A durable write that is written and cannot be flushed is not durable.
    REQUIRE(f.run(write_from(f.dev, 0, f.filled(512, 1), &e, io::block_write::fua)));
    CHECK(!e.status);
    CHECK(e.code == io::error::no_buffer_space);
    CHECK_EQ(f.files.in_flight(), 0u);
  }
  REQUIRE(f.run(flush_all(f.dev, &e)));
  CHECK(e.status.has_value());
}
