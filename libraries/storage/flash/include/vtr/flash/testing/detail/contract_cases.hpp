// The cases of the flash contract suite (vtr/flash/testing/contract.hpp, which says what a
// fixture has, names the cases and runs them; include that header).
#pragma once

#include <algorithm>
#include <concepts>
#include <span>
#include <vtr/coro/when_all.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/flash/testing/operations.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/thrown.hpp>

namespace vtr::flash::testing {

using io::testing::report;
using io::testing::thrown;

// The fixture can take the power away, and can make the part stay busy.
template <class F>
concept can_cut = requires(F& f, unsigned step) {
  f.cut_at(step);
  { f.powered() } -> std::same_as<bool>;
  f.power_on();
};
template <class F>
concept can_stick = requires(F& f) {
  f.stick();
  f.unstick();
};

namespace cases {

// The byte a round `seed` puts at `offset`: a byte from another place or round differs.
constexpr std::byte pattern(std::uint64_t offset, std::uint8_t seed) noexcept {
  return static_cast<std::byte>((offset * 7) ^ (offset >> 8) * 131 ^ (seed * 29u));
}

// How much one operation of the suite moves: whole program units, at most an erase unit.
template <class F>
std::uint32_t chunk(F& f) {
  const geometry g = f.device().geometry();
  const std::uint32_t room = f.buffer().capacity();
  return std::min(room - room % g.program_unit, g.erase_unit);
}

template <class F>
vtr::task<bool> program_ok(F& f, std::uint64_t offset, std::uint32_t bytes, std::uint8_t seed) {
  vtr::lease data = f.buffer();
  std::uint64_t at = offset;
  for (std::byte& b : data.append(bytes))
    b = pattern(at++, seed);
  auto done = co_await f.device().program(offset, std::move(data));
  co_return done.status && *done.status == bytes&& done.buffer.size() == bytes;
}

template <class F>
vtr::task<bool> erase_ok(F& f, std::uint64_t offset, std::uint64_t bytes) {
  const auto done = co_await f.device().erase(offset, bytes);
  co_return done.has_value();
}

// `bytes` bytes at `offset` are round `seed`'s, or, with no seed, erased.
inline constexpr int erased = -1;
template <class F>
vtr::task<bool> holds(F& f, std::uint64_t offset, std::uint64_t bytes, int seed) {
  const std::uint32_t most = chunk(f);
  for (const std::uint64_t end = offset + bytes; offset < end;) {
    const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(end - offset, most));
    auto got = co_await f.device().read(offset, n, f.buffer());
    if (!got.status || *got.status != n || got.buffer.size() != n)
      co_return false;
    for (const std::byte b : got.buffer.bytes()) {
      const std::byte want =
          seed == erased ? std::byte{0xff} : pattern(offset, static_cast<std::uint8_t>(seed));
      if (b != want)
        co_return false;
      ++offset;
    }
  }
  co_return true;
}

template <class F>
vtr::task<void> geometry_valid(F& f, report& r) {
  const geometry g = f.device().geometry();
  VTR_CONTRACT(r, g.valid());
  VTR_CONTRACT(r, g.bytes / g.erase_unit >= 8);
  VTR_CONTRACT(r, f.buffer().capacity() >= 64 && f.buffer().capacity() >= 2 * g.program_unit);
}

template <class F>
vtr::task<void> erased_reads_ones(F& f, report& r) {
  const std::uint32_t unit = f.device().geometry().erase_unit;
  VTR_CONTRACT(r, co_await erase_ok(f, 0, 2 * std::uint64_t{unit}));
  VTR_CONTRACT(r, co_await holds(f, 0, 2 * std::uint64_t{unit}, erased));
}

// What is programmed is read back, whole and from the middle, and the rest stays erased.
template <class F>
vtr::task<void> program_read(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint32_t n = std::max(g.program_unit, chunk(f) / 2 / g.program_unit * g.program_unit);
  VTR_CONTRACT(r, co_await erase_ok(f, g.erase_unit, g.erase_unit));
  VTR_CONTRACT(r, co_await program_ok(f, g.erase_unit, n, 1));
  VTR_CONTRACT(r, co_await holds(f, g.erase_unit, n, 1));
  if (n > 2) {
    VTR_CONTRACT(r, co_await holds(f, g.erase_unit + 1, n - 2, 1));
  }
  if (n < g.erase_unit) {
    VTR_CONTRACT(r, co_await holds(f, g.erase_unit + std::uint64_t{n}, g.erase_unit - n, erased));
  }
}

// Every program unit can be programmed on its own, in any order.
template <class F>
vtr::task<void> single_units(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint32_t units = std::min(8u, g.erase_unit / g.program_unit);
  VTR_CONTRACT(r, co_await erase_ok(f, 0, g.erase_unit));
  for (std::uint32_t i = units; i-- > 0;) {
    VTR_CONTRACT(r, co_await program_ok(f, std::uint64_t{i} * g.program_unit, g.program_unit, 2));
  }
  VTR_CONTRACT(r, co_await holds(f, 0, std::uint64_t{units} * g.program_unit, 2));
}

// A whole erase unit, by programs that start one program unit into whatever pages the part
// has: none of them ends where a page does.
template <class F>
vtr::task<void> across_pages(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint32_t most = chunk(f);
  VTR_CONTRACT(r, co_await erase_ok(f, 0, 2 * std::uint64_t{g.erase_unit}));
  const std::uint64_t end = std::uint64_t{g.erase_unit} + g.program_unit;
  for (std::uint64_t at = g.program_unit; at < end;) {
    const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(end - at, most));
    VTR_CONTRACT(r, co_await program_ok(f, at, n, 3));
    at += n;
  }
  VTR_CONTRACT(r, co_await holds(f, 0, g.program_unit, erased));
  VTR_CONTRACT(r, co_await holds(f, g.program_unit, g.erase_unit, 3));
  if (g.program_unit < g.erase_unit) {
    VTR_CONTRACT(r, co_await holds(f, end, g.erase_unit - g.program_unit, erased));
  }
}

// An erase changes its own units and no byte beside them.
template <class F>
vtr::task<void> erase_neighbours(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint64_t unit = g.erase_unit, last = unit - g.program_unit;
  VTR_CONTRACT(r, co_await erase_ok(f, 0, 3 * unit));
  VTR_CONTRACT(r, co_await program_ok(f, last, g.program_unit, 4));
  VTR_CONTRACT(r, co_await program_ok(f, unit, g.program_unit, 4));
  if (last != 0) {
    VTR_CONTRACT(r, co_await program_ok(f, unit + last, g.program_unit, 4));
  }
  VTR_CONTRACT(r, co_await program_ok(f, 2 * unit, g.program_unit, 4));
  VTR_CONTRACT(r, co_await erase_ok(f, unit, unit));
  VTR_CONTRACT(r, co_await holds(f, unit, unit, erased));
  VTR_CONTRACT(r, co_await holds(f, last, g.program_unit, 4));
  VTR_CONTRACT(r, co_await holds(f, 2 * unit, g.program_unit, 4));
}

template <class F>
vtr::task<void> last_unit(F& f, report& r) {
  const geometry g = f.device().geometry();
  VTR_CONTRACT(r, co_await erase_ok(f, g.bytes - g.erase_unit, g.erase_unit));
  VTR_CONTRACT(r, co_await program_ok(f, g.bytes - g.program_unit, g.program_unit, 5));
  VTR_CONTRACT(r, co_await holds(f, g.bytes - g.program_unit, g.program_unit, 5));
}

// A read appends: what the lease held is still in front.
template <class F>
vtr::task<void> read_appends(F& f, report& r) {
  VTR_CONTRACT(r, co_await erase_ok(f, 0, f.device().geometry().erase_unit));
  auto got = co_await f.device().read(3, 20, filled(f, 10));
  VTR_CONTRACT(r, got.status && *got.status == 20 && got.buffer.size() == 30);
  VTR_CONTRACT(r, std::ranges::count(got.buffer.bytes().first(10), std::byte{0x3c}) == 10);
  VTR_CONTRACT(r, std::ranges::count(got.buffer.bytes().subspan(10), std::byte{0xff}) == 20);
}

// Refused as misuse: the ending is invalid_argument.
inline bool refused(const ending& e) noexcept {
  return e.threw == io::testing::caught{thrown::invalid_argument, vtr::errc::invalid_argument};
}

// Each wrong request throws invalid_argument, its lease goes back, and nothing is changed.
template <class F>
vtr::task<void> refusals(F& f, report& r) {
  const std::uint64_t size = f.device().geometry().bytes;
  const std::uint32_t pu = f.device().geometry().program_unit;
  const std::uint32_t eu = f.device().geometry().erase_unit;
  VTR_CONTRACT(r, co_await erase_ok(f, 0, eu));
  const std::size_t free = f.buffers_free();
  struct request {
    std::uint64_t offset, bytes;
  };
  const request erases[] = {{0, 0},
                            {eu / 2, eu},
                            {0, eu / 2},
                            {size, eu},
                            {size - eu, 2 * std::uint64_t{eu}},
                            {eu, ~std::uint64_t{0} - eu + 1}};
  for (const request& q : erases) {
    ending e;
    co_await erase_into(f, q.offset, q.bytes, {}, e);
    VTR_CONTRACT(r, refused(e));
  }
  const request programs[] = {{0, 0}, {size, pu}, {size - pu, 2 * std::uint64_t{pu}}};
  for (const request& q : programs) {
    ending e;
    co_await program_into(f, q.offset, filled(f, static_cast<std::uint32_t>(q.bytes)), {}, e);
    VTR_CONTRACT(r, refused(e));
  }
  if (pu > 1) {
    ending bad_offset, bad_size;
    co_await program_into(f, pu / 2, filled(f, pu), {}, bad_offset);
    co_await program_into(f, 0, filled(f, pu / 2), {}, bad_size);
    VTR_CONTRACT(r, refused(bad_offset) && refused(bad_size));
  }
  const std::uint32_t room = f.buffer().capacity();
  const request reads[] = {{0, 0}, {size, 1}, {size - 1, 2}, {0, std::uint64_t{room} + 1}};
  for (const request& q : reads) {
    ending e;
    co_await read_into(f, q.offset, static_cast<std::uint32_t>(q.bytes), f.buffer(), {}, e);
    VTR_CONTRACT(r, refused(e));
  }
  ending no_lease;
  co_await read_into(f, 0, 1, {}, {}, no_lease);
  VTR_CONTRACT(r, refused(no_lease));
  VTR_CONTRACT(r, f.buffers_free() == free);
  VTR_CONTRACT(r, co_await holds(f, 0, eu, erased));
}

// Canceled before it starts: a value, the lease as it was, and nothing sent to the part.
template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  const geometry g = f.device().geometry();
  VTR_CONTRACT(r, co_await erase_ok(f, 0, g.erase_unit));
  VTR_CONTRACT(r, co_await program_ok(f, 0, g.program_unit, 6));
  io::cancel_source src;
  src.request_cancel();
  ending erase, program, read;
  co_await erase_into(f, 0, g.erase_unit, src.token(), erase);
  co_await program_into(f, g.erase_unit - g.program_unit, filled(f, g.program_unit), src.token(),
                        program);
  co_await read_into(f, 0, 8, filled(f, 4), src.token(), read);
  VTR_CONTRACT(r, erase.canceled && program.canceled && read.canceled);
  VTR_CONTRACT(r, co_await holds(f, 0, g.program_unit, 6));
  VTR_CONTRACT(r, co_await holds(f, g.erase_unit - g.program_unit, g.program_unit,
                                 g.program_unit == g.erase_unit ? 6 : erased));
}

// Canceled while the part works: it ends as canceled or completed, whatever is beside its
// range is untouched, and its range can be erased and used again.
template <class F>
vtr::task<void> cancel_in_flight(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint64_t unit = g.erase_unit;
  VTR_CONTRACT(r, co_await erase_ok(f, 0, 4 * unit));
  VTR_CONTRACT(r, co_await program_ok(f, unit - g.program_unit, g.program_unit, 7));
  VTR_CONTRACT(r, co_await program_ok(f, 3 * unit, g.program_unit, 7));
  {
    io::cancel_source src;
    ending e;
    co_await vtr::when_all(program_into(f, unit, filled(f, chunk(f)), src.token(), e),
                           cancel_now(src));
    VTR_CONTRACT(r, e.canceled || e.completed);
  }
  {
    io::cancel_source src;
    ending e;
    co_await vtr::when_all(erase_into(f, unit, 2 * unit, src.token(), e), cancel_now(src));
    VTR_CONTRACT(r, e.canceled || e.completed);
  }
  VTR_CONTRACT(r, co_await holds(f, unit - g.program_unit, g.program_unit, 7));
  VTR_CONTRACT(r, co_await holds(f, 3 * unit, g.program_unit, 7));
  VTR_CONTRACT(r, co_await erase_ok(f, unit, 2 * unit));
  VTR_CONTRACT(r, co_await program_ok(f, unit, g.program_unit, 8));
  VTR_CONTRACT(r, co_await holds(f, unit, g.program_unit, 8));
}

// Operations on different ranges in flight together, all with the right bytes.
template <class F>
vtr::task<void> erase_child(F& f, std::uint64_t offset, std::uint64_t bytes, bool& ok) {
  ok = co_await erase_ok(f, offset, bytes);
}
template <class F>
vtr::task<void> program_child(F& f, std::uint64_t offset, std::uint32_t bytes, bool& ok) {
  ok = co_await program_ok(f, offset, bytes, 10);
}
template <class F>
vtr::task<void> holds_child(F& f, std::uint64_t offset, std::uint64_t bytes, bool& ok) {
  ok = co_await holds(f, offset, bytes, 9);
}
template <class F>
vtr::task<void> concurrent(F& f, report& r) {
  const geometry g = f.device().geometry();
  const std::uint64_t unit = g.erase_unit;
  VTR_CONTRACT(r, co_await erase_ok(f, 0, 4 * unit));
  VTR_CONTRACT(r, co_await program_ok(f, 0, g.program_unit, 9));
  bool erased_two = false, programmed = false, read_one = false, read_two = false;
  co_await vtr::when_all(
      erase_child(f, 2 * unit, 2 * unit, erased_two), program_child(f, unit, chunk(f), programmed),
      holds_child(f, 0, g.program_unit, read_one), holds_child(f, 0, g.program_unit, read_two));
  VTR_CONTRACT(r, erased_two && programmed && read_one && read_two);
  VTR_CONTRACT(r, co_await holds(f, unit, chunk(f), 10));
  VTR_CONTRACT(r, co_await holds(f, 2 * unit, 2 * unit, erased));
}

// The power goes off at each step of an erase of two units and a program over them in turn.
// What had completed before is there afterwards, and what was cut can be erased and used.
template <class F>
vtr::task<void> power_cuts(F& f, report& r) {
  if constexpr (can_cut<F>) {
    const geometry g = f.device().geometry();
    const std::uint64_t unit = g.erase_unit;
    const std::uint32_t n = chunk(f);
    unsigned cuts = 0;
    for (unsigned step = 0;; ++step) {
      VTR_CONTRACT(r, step < 100'000);
      VTR_CONTRACT(r, co_await erase_ok(f, 0, 4 * unit));
      VTR_CONTRACT(r, co_await program_ok(f, unit - g.program_unit, g.program_unit, 11));
      VTR_CONTRACT(r, co_await program_ok(f, 3 * unit, g.program_unit, 11));
      f.cut_at(step);
      ending erase, program;
      co_await erase_into(f, unit, 2 * unit, {}, erase);
      if (erase.completed)
        co_await program_into(f, unit, filled(f, n), {}, program);
      const bool cut = !f.powered();
      const ending& last = erase.completed ? program : erase;
      VTR_CONTRACT(r, cut ? last.threw.kind == thrown::io_failure : last.completed);
      if (cut) {
        ending off;
        co_await read_into(f, 0, 1, f.buffer(), {}, off);
        VTR_CONTRACT(r, off.threw.kind == thrown::io_failure);
      }
      f.power_on();
      VTR_CONTRACT(r, co_await holds(f, unit - g.program_unit, g.program_unit, 11));
      VTR_CONTRACT(r, co_await holds(f, 3 * unit, g.program_unit, 11));
      if (cut && erase.completed && std::uint64_t{n} + g.program_unit <= 2 * unit) {
        VTR_CONTRACT(r, co_await holds(f, 3 * unit - g.program_unit, g.program_unit, erased));
      }
      if (!cut)
        break;
      ++cuts;
    }
    VTR_CONTRACT(r, cuts >= 3); // at least an erase's two units and a page
  } else {
    r.expr = "not tested here: the fixture cannot cut the power";
  }
  co_return;
}

// A part that stays busy: the operation throws timed_out, so do those after it, and all
// works again once the part is ready.
template <class F>
vtr::task<void> stays_busy(F& f, report& r) {
  if constexpr (can_stick<F>) {
    const geometry g = f.device().geometry();
    constexpr io::testing::caught timed_out{thrown::io_failure, vtr::errc::timed_out};
    VTR_CONTRACT(r, co_await erase_ok(f, 0, 2 * std::uint64_t{g.erase_unit}));
    VTR_CONTRACT(r, co_await program_ok(f, g.erase_unit, g.program_unit, 12));
    const std::size_t free = f.buffers_free();
    f.stick();
    ending program, read, erase;
    co_await program_into(f, 0, filled(f, g.program_unit), {}, program);
    co_await read_into(f, g.erase_unit, g.program_unit, f.buffer(), {}, read);
    co_await erase_into(f, 0, g.erase_unit, {}, erase);
    VTR_CONTRACT(r, program.threw == timed_out);
    VTR_CONTRACT(r, read.threw == timed_out);
    VTR_CONTRACT(r, erase.threw == timed_out);
    VTR_CONTRACT(r, f.buffers_free() == free);
    f.unstick();
    VTR_CONTRACT(r, co_await holds(f, g.erase_unit, g.program_unit, 12));
    VTR_CONTRACT(r, co_await erase_ok(f, 0, g.erase_unit));
    VTR_CONTRACT(r, co_await program_ok(f, 0, g.program_unit, 13));
    VTR_CONTRACT(r, co_await holds(f, 0, g.program_unit, 13));
  } else {
    r.expr = "not tested here: the fixture cannot keep the part busy";
  }
  co_return;
}

} // namespace cases

} // namespace vtr::flash::testing
