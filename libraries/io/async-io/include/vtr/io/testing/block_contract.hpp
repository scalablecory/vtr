// Contract suite for block_device implementations (decision 0051): the simulated device
// (block::memory_device), the Linux file backend (uring::block_file), virtio-blk (against
// its simulated device and on QEMU), NVMe.
//
// Fixture requirements:
//   typename F::device_type;  F::device_type& device();
//   vtr::lease buffer();       // fresh, capacity >= 32 KiB, storage 4096-byte aligned
//   bool run(vtr::task<void>); // drives the device's event source until the task ends
// Optional:
//   void lose_unflushed();     // power fails with every unflushed write lost, and returns
//                              // (flush_durable checks durability only with it)
// and, for a converted implementation (report.hpp's converted_fixture: its failures throw,
// decision 0096):
//   static constexpr bool throws_failures = true;
//   std::size_t buffers_free(); // leases buffer() can still hand out
// Optional for a converted one:
//   void fail_device();         // every later request fails as the hardware's does (a
//                               // medium error, a device that went away); the device
//                               // stays failed, so failed_device_throws runs last
// A refused request then throws invalid_argument with its lease back in the pool and the
// device serving the next request (invalid_requests); a failed device throws io_failure
// (failed_device_throws). A case that meets a throw it does not expect fails, naming it.
// The device has at least 64 blocks, none of them read-only unless geometry() says so;
// the suite overwrites blocks 0 to 31 and the last two.
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/thrown.hpp>

namespace vtr::io::testing {

namespace block_cases {

// Block `lba`'s pattern for round `seed`: every byte depends on both, so a block read
// from the wrong place or a stale round does not match.
inline void fill_block(std::span<std::byte> b, std::uint64_t lba, std::uint8_t seed) noexcept {
  for (std::size_t i = 0; i < b.size(); ++i)
    b[i] = static_cast<std::byte>((i * 7) ^ (lba * 131) ^ (seed * 29) ^ (i >> 8));
}
inline bool is_block(std::span<const std::byte> b, std::uint64_t lba, std::uint8_t seed) noexcept {
  for (std::size_t i = 0; i < b.size(); ++i)
    if (b[i] != static_cast<std::byte>((i * 7) ^ (lba * 131) ^ (seed * 29) ^ (i >> 8)))
      return false;
  return true;
}

// A lease holding `count` patterned blocks starting at `lba`.
template <class F>
vtr::lease pattern(F& f, std::uint64_t lba, std::uint32_t count, std::uint8_t seed) {
  const std::uint32_t bs = f.device().geometry().block_size;
  vtr::lease l = f.buffer();
  for (std::uint32_t i = 0; i < count; ++i)
    fill_block(l.append(bs), lba + i, seed);
  return l;
}

template <class F>
vtr::task<bool> write_ok(F& f, std::uint64_t lba, std::uint32_t count, std::uint8_t seed,
                         block_write o = block_write::none) {
  const std::uint32_t bs = f.device().geometry().block_size;
  auto c = co_await f.device().write_blocks(lba, pattern(f, lba, count, seed), {}, o);
  co_return c.status && *c.status == std::size_t{count} * bs && !c.buffer.empty();
}

template <class F>
vtr::task<bool> read_is(F& f, std::uint64_t lba, std::uint32_t count, std::uint8_t seed) {
  const std::uint32_t bs = f.device().geometry().block_size;
  auto c = co_await f.device().read_blocks(lba, count, f.buffer());
  if (!c.status || *c.status != std::size_t{count} * bs || c.buffer.size() != *c.status)
    co_return false;
  for (std::uint32_t i = 0; i < count; ++i)
    if (!is_block(c.buffer.bytes().subspan(std::size_t{i} * bs, bs), lba + i, seed))
      co_return false;
  co_return true;
}

template <class F>
vtr::task<void> geometry(F& f, report& r) {
  const block_geometry g = f.device().geometry();
  VTR_CONTRACT(r, valid_geometry(g));
  VTR_CONTRACT(r, g.block_count >= 64);
  VTR_CONTRACT(r, g.buffer_alignment <= 4096);
  VTR_CONTRACT(r, !g.read_only);
  co_return;
}

template <class F>
vtr::task<void> write_read(F& f, report& r) {
  const std::uint64_t last = f.device().geometry().block_count - 1;
  for (std::uint64_t lba : {std::uint64_t{0}, std::uint64_t{1}, last - 1, last}) {
    VTR_CONTRACT(r, co_await write_ok(f, lba, 1, 1));
  }
  for (std::uint64_t lba : {std::uint64_t{0}, std::uint64_t{1}, last - 1, last}) {
    VTR_CONTRACT(r, co_await read_is(f, lba, 1, 1));
  }
  // Overwritten: the newer round is what reads see.
  VTR_CONTRACT(r, co_await write_ok(f, 1, 1, 2));
  VTR_CONTRACT(r, co_await read_is(f, 1, 1, 2));
  VTR_CONTRACT(r, co_await read_is(f, 0, 1, 1));
}

template <class F>
vtr::task<void> multi_block(F& f, report& r) {
  const block_geometry g = f.device().geometry();
  const std::uint32_t room = f.buffer().capacity() / g.block_size;
  std::uint32_t n = g.max_transfer_blocks < 8 ? g.max_transfer_blocks : 8;
  n = n < room ? n : room;
  VTR_CONTRACT(r, co_await write_ok(f, 4, n, 3));
  for (std::uint32_t i = 0; i < n; ++i) {
    VTR_CONTRACT(r, co_await read_is(f, 4 + i, 1, 3));
  }
  VTR_CONTRACT(r, co_await read_is(f, 4, n, 3));
}

// A write sends the lease's active region, wherever it starts in the storage: here 4 KiB
// in (aligned for any buffer_alignment the suite allows), after 4 KiB of other bytes and
// before more of them.
template <class F>
vtr::task<void> write_offset(F& f, report& r) {
  auto& d = f.device();
  const std::uint32_t bs = d.geometry().block_size;
  const std::uint32_t room = (f.buffer().capacity() - 8192) / bs;
  const std::uint32_t n = room < 2 ? room : 2;
  VTR_CONTRACT(r, n >= 1);
  vtr::lease l = f.buffer();
  std::memset(l.append(4096).data(), 0xa5, 4096);
  l.trim_front(4096);
  for (std::uint32_t i = 0; i < n; ++i)
    fill_block(l.append(bs), 28 + i, 11);
  std::memset(l.spare().data(), 0x5a, l.tailroom());
  auto c = co_await d.write_blocks(28, std::move(l));
  VTR_CONTRACT(r, c.status && *c.status == std::size_t{n} * bs);
  VTR_CONTRACT(r, c.buffer.offset() == 4096 && c.buffer.size() == n * bs);
  VTR_CONTRACT(r, co_await read_is(f, 28, n, 11));
}

// A flush makes every write completed before it durable, and so does FUA. Runs when the
// fixture can cut the power with every unflushed write lost (`lose_unflushed()`: power
// fails, then returns); otherwise it passes without checking.
template <class F>
vtr::task<void> flush_durable(F& f, report& r) {
  if constexpr (requires { f.lose_unflushed(); }) {
    VTR_CONTRACT(r, co_await write_ok(f, 28, 2, 12));
    auto c = co_await f.device().flush({});
    VTR_CONTRACT(r, c.has_value());
    f.lose_unflushed();
    VTR_CONTRACT(r, co_await read_is(f, 28, 2, 12));
    VTR_CONTRACT(r, co_await write_ok(f, 30, 1, 13, block_write::fua));
    f.lose_unflushed();
    VTR_CONTRACT(r, co_await read_is(f, 30, 1, 13));
  } else {
    (void)f;
    (void)r;
  }
  co_return;
}

// A read appends after what the lease already holds and leaves it alone.
template <class F>
vtr::task<void> read_appends(F& f, report& r) {
  auto& d = f.device();
  const std::uint32_t bs = d.geometry().block_size;
  VTR_CONTRACT(r, co_await write_ok(f, 12, 1, 4));
  vtr::lease l = f.buffer();
  // The prefix is one block, so the spare region stays aligned for any alignment <= bs.
  auto head = l.append(bs);
  std::memset(head.data(), 0x5a, bs);
  auto c = co_await d.read_blocks(12, 1, std::move(l));
  VTR_CONTRACT(r, c.status && *c.status == bs);
  VTR_CONTRACT(r, c.buffer.size() == 2 * bs);
  VTR_CONTRACT(r, c.buffer.bytes()[0] == std::byte{0x5a} &&
                      c.buffer.bytes()[bs - 1] == std::byte{0x5a});
  VTR_CONTRACT(r, is_block(c.buffer.bytes().subspan(bs, bs), 12, 4));
}

// The request is refused with invalid_argument and the lease comes back as it went in; a
// converted device throws invalid_argument (invalid_argument) instead, the lease released
// (invalid_requests checks the pool).
template <class F>
vtr::task<bool> read_refused(F& f, std::uint64_t lba, std::uint32_t count, vtr::lease l) {
  if constexpr (converted_fixture<F>) {
    thrown kind = thrown::none;
    error code{};
    try {
      (void)co_await f.device().read_blocks(lba, count, std::move(l));
    } catch (const vtr::failure& e) {
      kind = kind_of(e);
      code = e.code();
    }
    co_return kind == thrown::invalid_argument&& code == error::invalid_argument;
  } else {
    const std::byte* s = l.storage();
    const std::uint32_t off = l.offset(), size = l.size();
    auto c = co_await f.device().read_blocks(lba, count, std::move(l));
    co_return !c.status && c.status.error() == error::invalid_argument && c.buffer.storage() == s &&
        c.buffer.offset() == off && c.buffer.size() == size;
  }
}
template <class F>
vtr::task<bool> write_refused(F& f, std::uint64_t lba, vtr::lease l) {
  if constexpr (converted_fixture<F>) {
    thrown kind = thrown::none;
    error code{};
    try {
      (void)co_await f.device().write_blocks(lba, std::move(l));
    } catch (const vtr::failure& e) {
      kind = kind_of(e);
      code = e.code();
    }
    co_return kind == thrown::invalid_argument&& code == error::invalid_argument;
  } else {
    const std::byte* s = l.storage();
    const std::uint32_t off = l.offset(), size = l.size();
    auto c = co_await f.device().write_blocks(lba, std::move(l));
    co_return !c.status && c.status.error() == error::invalid_argument && c.buffer.storage() == s &&
        c.buffer.offset() == off && c.buffer.size() == size;
  }
}

// The leases buffer() can still hand out, for a converted fixture (0 otherwise: unchecked).
template <class F>
std::size_t free_buffers(F& fixture) {
  if constexpr (converted_fixture<F>)
    return fixture.buffers_free();
  else
    return 0;
}

// Every malformed request is refused with invalid_argument, the lease back as it was (in
// its pool, for a converted device), and the device serves the next request.
template <class F>
vtr::task<void> invalid_requests(F& f, report& r) {
  auto& d = f.device();
  const std::size_t free_before = free_buffers(f);
  const block_geometry g = d.geometry();
  const std::uint32_t bs = g.block_size;
  const std::uint64_t n = g.block_count;
  VTR_CONTRACT(r, co_await read_refused(f, 0, 0, f.buffer()));                 // no blocks
  VTR_CONTRACT(r, co_await read_refused(f, n, 1, f.buffer()));                 // past the end
  VTR_CONTRACT(r, co_await read_refused(f, n - 1, 2, f.buffer()));             // runs off the end
  VTR_CONTRACT(r, co_await read_refused(f, ~std::uint64_t{0}, 1, f.buffer())); // wraps
  {
    vtr::lease small = f.buffer();
    small.set_region(0, small.capacity() - bs + 1); // room for less than one block
    VTR_CONTRACT(r, co_await read_refused(f, 0, 1, std::move(small)));
  }
  VTR_CONTRACT(r, co_await write_refused(f, 0, vtr::lease{})); // no buffer
  VTR_CONTRACT(r, co_await write_refused(f, 0, f.buffer()));   // nothing to write
  {
    vtr::lease odd = f.buffer();
    odd.append(bs + 1); // not a whole number of blocks
    VTR_CONTRACT(r, co_await write_refused(f, 0, std::move(odd)));
  }
  VTR_CONTRACT(r, co_await write_refused(f, n - 1, pattern(f, n - 1, 2, 5))); // runs off
  VTR_CONTRACT(r, co_await write_refused(f, n, pattern(f, n, 1, 5)));
  if (g.max_transfer_blocks < f.buffer().capacity() / bs) { // over the transfer limit
    VTR_CONTRACT(r, co_await read_refused(f, 0, g.max_transfer_blocks + 1, f.buffer()));
    VTR_CONTRACT(r, co_await write_refused(f, 0, pattern(f, 0, g.max_transfer_blocks + 1, 5)));
  }
  if (g.buffer_alignment > 1) { // misaligned data
    vtr::lease l = f.buffer();
    l.set_region(1, 0);
    VTR_CONTRACT(r, co_await read_refused(f, 0, 1, std::move(l)));
    vtr::lease w = f.buffer();
    w.set_region(1, bs);
    VTR_CONTRACT(r, co_await write_refused(f, 0, std::move(w)));
  }
  VTR_CONTRACT(r, free_buffers(f) == free_before);
  // Nothing refused reached the device: block n - 1 still reads as written by write_read
  // when it ran first, and is at least readable.
  auto c = co_await d.read_blocks(n - 1, 1, f.buffer());
  VTR_CONTRACT(r, c.status && *c.status == bs);
}

// The kind and code an operation threw, recorded after its handler ended.
struct caught {
  thrown kind = thrown::none;
  error code{};
};
template <class F>
vtr::task<caught> read_failure(F& fixture, std::uint64_t lba) {
  caught out;
  try {
    (void)co_await fixture.device().read_blocks(lba, 1, fixture.buffer());
  } catch (const vtr::failure& e) {
    out = {kind_of(e), e.code()};
  }
  co_return out;
}
template <class F>
vtr::task<caught> write_failure(F& fixture, std::uint64_t lba) {
  caught out;
  try {
    (void)co_await fixture.device().write_blocks(lba, pattern(fixture, lba, 1, 14));
  } catch (const vtr::failure& e) {
    out = {kind_of(e), e.code()};
  }
  co_return out;
}
inline bool is_io_failure(const caught& seen) noexcept { return seen.kind == thrown::io_failure; }

// A device that failed (the fixture's fail_device()) throws io_failure from a read and a
// write, the code the device's (io_failure, timed_out, ...), with every lease back in its
// pool. Runs for a converted fixture with fail_device(); the device stays failed.
template <class F>
vtr::task<void> failed_device_throws(F& fixture, report& results) {
  if constexpr (converted_fixture<F> && requires { fixture.fail_device(); }) {
    const std::size_t free_before = fixture.buffers_free();
    fixture.fail_device();
    const caught read = co_await read_failure(fixture, 3);
    VTR_CONTRACT(results, is_io_failure(read));
    const caught written = co_await write_failure(fixture, 3);
    VTR_CONTRACT(results, is_io_failure(written));
    VTR_CONTRACT(results, fixture.buffers_free() == free_before);
  } else {
    (void)fixture;
    (void)results;
  }
  co_return;
}

template <class F>
vtr::task<void> flush(F& f, report& r) {
  VTR_CONTRACT(r, co_await write_ok(f, 14, 2, 6));
  auto c = co_await f.device().flush({});
  VTR_CONTRACT(r, c.has_value());
  VTR_CONTRACT(r, co_await read_is(f, 14, 2, 6));
  // A flush with nothing written since is fine too.
  auto again = co_await f.device().flush({});
  VTR_CONTRACT(r, again.has_value());
}

template <class F>
vtr::task<void> fua(F& f, report& r) {
  VTR_CONTRACT(r, co_await write_ok(f, 16, 1, 7, block_write::fua));
  VTR_CONTRACT(r, co_await read_is(f, 16, 1, 7));
}

template <class F>
vtr::task<void> write_child(F& f, std::uint64_t lba, std::uint8_t seed, bool& ok) {
  ok = co_await write_ok(f, lba, 1, seed);
}
template <class F>
vtr::task<void> read_child(F& f, std::uint64_t lba, std::uint8_t seed, bool& ok) {
  ok = co_await read_is(f, lba, 1, seed);
}

// Up to four requests in flight at once, each to its own block, all complete.
template <class F>
vtr::task<void> concurrent(F& f, report& r) {
  const std::uint32_t depth = f.device().geometry().queue_depth;
  std::array<bool, 4> ok{};
  if (depth >= 4) {
    co_await vtr::when_all(write_child(f, 20, 8, ok[0]), write_child(f, 21, 8, ok[1]),
                           write_child(f, 22, 8, ok[2]), write_child(f, 23, 8, ok[3]));
    VTR_CONTRACT(r, ok[0] && ok[1] && ok[2] && ok[3]);
    co_await vtr::when_all(read_child(f, 23, 8, ok[0]), read_child(f, 22, 8, ok[1]),
                           read_child(f, 21, 8, ok[2]), read_child(f, 20, 8, ok[3]));
    VTR_CONTRACT(r, ok[0] && ok[1] && ok[2] && ok[3]);
  } else if (depth >= 2) {
    co_await vtr::when_all(write_child(f, 20, 8, ok[0]), write_child(f, 21, 8, ok[1]));
    VTR_CONTRACT(r, ok[0] && ok[1]);
    co_await vtr::when_all(read_child(f, 21, 8, ok[0]), read_child(f, 20, 8, ok[1]));
    VTR_CONTRACT(r, ok[0] && ok[1]);
  } else {
    VTR_CONTRACT(r, co_await write_ok(f, 20, 1, 8));
    VTR_CONTRACT(r, co_await read_is(f, 20, 1, 8));
  }
}

// A token canceled before the request: nothing is submitted, the lease comes back.
template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto& d = f.device();
  cancel_source src;
  src.request_cancel();
  vtr::lease l = f.buffer();
  const std::byte* s = l.storage();
  auto c = co_await d.read_blocks(0, 1, std::move(l), src.token());
  VTR_CONTRACT(r, !c.status && c.status.error() == error::canceled);
  VTR_CONTRACT(r, c.buffer.storage() == s);
  auto w = co_await d.write_blocks(24, pattern(f, 24, 1, 9), src.token());
  VTR_CONTRACT(r, !w.status && w.status.error() == error::canceled && !w.buffer.empty());
  auto fl = co_await d.flush(src.token());
  VTR_CONTRACT(r, !fl && fl.error() == error::canceled);
}

template <class F, class D>
vtr::task<void> read_canceled_or_done(F& f, D& d, cancel_token t, report& r, std::uint8_t seed) {
  auto c = co_await d.read_blocks(26, 1, f.buffer(), t);
  // Either outcome is allowed (best effort); the lease comes back either way.
  VTR_CONTRACT(r, !c.buffer.empty());
  if (c.status) {
    VTR_CONTRACT(r, is_block(c.buffer.bytes(), 26, seed));
  } else {
    VTR_CONTRACT(r, c.status.error() == error::canceled);
  }
}

inline vtr::task<void> cancel_soon(cancel_source& src) {
  src.request_cancel();
  co_return;
}

// A cancel while a read is in flight: canceled or completed, the lease back, and the
// device still serves requests afterwards.
template <class F>
vtr::task<void> cancel_in_flight(F& f, report& r) {
  auto& d = f.device();
  VTR_CONTRACT(r, co_await write_ok(f, 26, 1, 10));
  cancel_source src;
  co_await vtr::when_all(read_canceled_or_done(f, d, src.token(), r, 10), cancel_soon(src));
  if (!r.ok())
    co_return;
  VTR_CONTRACT(r, co_await read_is(f, 26, 1, 10));
}

// Runs one case; a vtr::failure that escapes it (a converted device throwing where the case
// expected a value) fails the case instead of reaching the fixture's detached task.
template <class F>
vtr::task<void> guarded(vtr::task<void> (*fn)(F&, report&), F& fixture, report& results) {
  bool threw = false;
  try {
    co_await fn(fixture, results);
  } catch (const vtr::failure&) {
    threw = true;
  }
  if (threw && results.ok())
    results.expr = "an operation threw a vtr::failure the case did not expect";
}

} // namespace block_cases

// failed_device_throws is last: it leaves the device failed.
inline constexpr const char* block_case_names[] = {"geometry",
                                                   "write_read",
                                                   "multi_block",
                                                   "read_appends",
                                                   "write_offset",
                                                   "invalid_requests",
                                                   "flush",
                                                   "fua",
                                                   "flush_durable",
                                                   "concurrent",
                                                   "cancel_before",
                                                   "cancel_in_flight",
                                                   "failed_device_throws"};

template <class F>
report run_block_case(F& f, std::string_view name) {
  using namespace block_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"geometry", &geometry<F>},
      {"write_read", &write_read<F>},
      {"multi_block", &multi_block<F>},
      {"read_appends", &read_appends<F>},
      {"write_offset", &write_offset<F>},
      {"invalid_requests", &invalid_requests<F>},
      {"flush", &block_cases::flush<F>},
      {"fua", &fua<F>},
      {"flush_durable", &flush_durable<F>},
      {"concurrent", &concurrent<F>},
      {"cancel_before", &cancel_before<F>},
      {"cancel_in_flight", &cancel_in_flight<F>},
      {"failed_device_throws", &failed_device_throws<F>},
  };
  static_assert(std::size(cases) == std::size(block_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(guarded(c.fn, f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no block contract case of that name";
  return r;
}

template <class F>
report run_block_contract(F& f) {
  for (const char* name : block_case_names)
    if (report r = run_block_case(f, name); !r.ok())
      return r;
  return {};
}

} // namespace vtr::io::testing
