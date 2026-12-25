// The bodies of flash::memory_device (vtr/flash/memory_device.hpp, which declares them with
// their contracts and includes this file at its end; include that header).
#pragma once

#include <algorithm>
#include <utility>
#include <vtr/flash/memory_device.hpp>

namespace vtr::flash {

inline memory_device::memory_device(exec::executor& ex, std::span<std::byte> media,
                                    std::span<unit_state> units, memory_config config)
    : ex_(&ex), media_(media), units_(units), config_(config), turns_(ex, 1), noise_(config.seed) {
  if (!config_.valid() || !geometry().valid() ||
      units_.size() != media_.size() / config_.program_unit)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
}

// --- operations in flight ------------------------------------------------------------------

inline memory_device::operation::operation(memory_device& dev, access what, std::uint64_t at,
                                           std::uint64_t n) noexcept
    : device(dev), kind(what), offset(at), bytes(n) {
  device.operations_.for_each([this](operation& other) {
    const bool reads = kind == access::read && other.kind == access::read;
    if (!reads && offset < other.offset + other.bytes && other.offset < offset + bytes)
      ++device.stats_.forbidden_overlaps;
  });
  device.operations_.push_back(*this);
}

inline memory_device::operation::~operation() {
  intrusive_list<operation>::erase(*this);
  if (begun_)
    device.mark(offset, bytes, unit_state::unspecified);
}

inline std::optional<io::error> memory_device::refusal(access kind) const noexcept {
  if (!powered_)
    return io::error::not_connected;
  if (kind != access::read && config_.read_only)
    return io::error::read_only;
  if (busy_)
    return io::error::timed_out;
  return std::nullopt;
}

inline std::optional<io::error> memory_device::piece_end(bool changes_media) noexcept {
  if (stuck_) {
    busy_ = true;
    ++stats_.timeouts;
    return io::error::timed_out;
  }
  if (std::exchange(fail_next_, false))
    return io::error::io_failure;
  if (changes_media && step())
    return io::error::not_connected;
  return std::nullopt;
}

inline bool memory_device::step() noexcept {
  if (!cut_in_)
    return false;
  if (*cut_in_ != 0) {
    --*cut_in_;
    return false;
  }
  cut_in_.reset();
  powered_ = false;
  ++stats_.cuts;
  return true;
}

// --- the media -----------------------------------------------------------------------------

inline void memory_device::mark(std::uint64_t offset, std::uint64_t bytes, unit_state s) noexcept {
  const auto first = static_cast<std::size_t>(offset / config_.program_unit);
  std::ranges::fill(units_.subspan(first, static_cast<std::size_t>(bytes / config_.program_unit)),
                    s);
}

inline void memory_device::program_page(std::uint64_t offset,
                                        std::span<const std::byte> data) noexcept {
  const auto first = static_cast<std::size_t>(offset / config_.program_unit);
  for (unit_state& unit : units_.subspan(first, data.size() / config_.program_unit)) {
    if (unit == unit_state::erased) {
      unit = unit_state::programmed;
    } else {
      unit = unit_state::unspecified;
      ++stats_.unerased_programs;
    }
  }
  std::ranges::copy(data, media_.begin() + static_cast<std::ptrdiff_t>(offset));
}

inline std::byte memory_device::settled(std::uint64_t offset) const noexcept {
  const random::key start{config_.seed, starts_};
  const std::uint64_t unit = offset / config_.program_unit, at = offset % config_.program_unit;
  const std::uint64_t choice[2] = {unit, 0}, noise[2] = {unit, at / 8 + 1};
  switch (random::siphash24_words(start, choice) % 3) {
  case 0:
    return media_[static_cast<std::size_t>(offset)];
  case 1:
    return std::byte{0xff};
  default:
    return static_cast<std::byte>(random::siphash24_words(start, noise) >> (8 * (at % 8)));
  }
}

inline bool memory_device::unreadable(std::uint64_t offset, std::uint32_t bytes) noexcept {
  if (!config_.unspecified_fails)
    return false;
  const std::uint64_t last = (offset + bytes - 1) / config_.program_unit;
  for (std::uint64_t unit = offset / config_.program_unit; unit <= last; ++unit) {
    if (units_[static_cast<std::size_t>(unit)] != unit_state::unspecified)
      continue;
    std::uint64_t choice = 0;
    if (config_.unspecified == unspecified_reads::settle_at_start) {
      const std::uint64_t which[2] = {unit, ~std::uint64_t{0}}; // settled() uses the others
      choice = random::siphash24_words({config_.seed, starts_}, which);
    } else {
      (void)noise_.fill(std::as_writable_bytes(std::span(&choice, 1)));
    }
    if (choice % 2 == 0)
      return true;
  }
  return false;
}

inline void memory_device::copy_out(std::uint64_t offset, std::span<std::byte> out) noexcept {
  while (!out.empty()) {
    const std::size_t into_unit = static_cast<std::size_t>(offset % config_.program_unit);
    const std::size_t n = std::min<std::size_t>(out.size(), config_.program_unit - into_unit);
    const std::span<std::byte> part = out.first(n);
    std::ranges::copy(media_.subspan(static_cast<std::size_t>(offset), n), part.begin());
    if (state_of(offset) != unit_state::unspecified) {
      // it reads as it was programmed or erased
    } else if (config_.unspecified == unspecified_reads::settle_at_start) {
      for (std::size_t i = 0; i < n; ++i)
        part[i] = settled(offset + i);
    } else {
      std::byte choice{};
      (void)noise_.fill({&choice, 1}); // a seeded source does not fail
      if (std::to_integer<unsigned>(choice) % 3 == 1)
        std::ranges::fill(part, std::byte{0xff});
      else if (std::to_integer<unsigned>(choice) % 3 == 2)
        (void)noise_.fill(part);
    }
    out = out.subspan(n);
    offset += n;
  }
}

// --- the operations ------------------------------------------------------------------------

inline task<io::completion<std::size_t>> memory_device::read(std::uint64_t offset,
                                                             std::uint32_t bytes, vtr::lease into,
                                                             io::cancel_token token) {
  if (auto fits = check_read(geometry(), offset, bytes, into); !fits)
    co_return io::block_failed(fits.error(), std::move(into));
  operation op(*this, access::read, offset, bytes);
  if (token.requested())
    co_return io::block_failed(io::error::canceled, std::move(into));
  if (auto got = co_await turns_.acquire(token); !got)
    co_return io::block_failed(got.error(), std::move(into));
  turn held(turns_);
  if (auto no = refusal(op.kind))
    co_return io::block_failed(*no, std::move(into));
  co_await ex_->sleep_for(stuck_ ? config_.busy_limit : config_.read_time);
  if (auto why = piece_end(false))
    co_return io::block_failed(*why, std::move(into));
  if (unreadable(offset, bytes))
    co_return io::block_failed(io::error::io_failure, std::move(into));
  copy_out(offset, into.append(bytes));
  ++stats_.reads;
  co_return io::completion<std::size_t>{std::size_t{bytes}, std::move(into)};
}

inline task<io::completion<std::size_t>>
memory_device::program(std::uint64_t offset, vtr::lease data, io::cancel_token token) {
  if (auto fits = check_program(geometry(), offset, data); !fits)
    co_return io::block_failed(fits.error(), std::move(data));
  const std::span<const std::byte> bytes = data.bytes();
  operation op(*this, access::program, offset, bytes.size());
  for (std::size_t done = 0; done < bytes.size();) {
    if (token.requested())
      co_return io::block_failed(io::error::canceled, std::move(data));
    if (auto got = co_await turns_.acquire(token); !got)
      co_return io::block_failed(got.error(), std::move(data));
    turn held(turns_);
    if (auto no = refusal(op.kind))
      co_return io::block_failed(*no, std::move(data));
    op.begin();
    co_await ex_->sleep_for(stuck_ ? config_.busy_limit : config_.page_time);
    const std::uint64_t at = offset + done, into_page = at % config_.page;
    const auto piece = bytes.subspan(
        done, std::min(bytes.size() - done, static_cast<std::size_t>(config_.page - into_page)));
    if (auto why = piece_end(true)) {
      std::ranges::copy(piece, media_.begin() + static_cast<std::ptrdiff_t>(at));
      if (!powered_ && config_.damage == cut_damage::whole_page)
        mark(at - into_page, config_.page, unit_state::unspecified);
      co_return io::block_failed(*why, std::move(data));
    }
    program_page(at, piece);
    ++stats_.pages;
    done += piece.size();
    if (done == bytes.size())
      op.finish();
    if (step())
      co_return io::block_failed(io::error::not_connected, std::move(data));
  }
  ++stats_.programs;
  co_return io::completion<std::size_t>{bytes.size(), std::move(data)};
}

inline task<io::outcome<void>> memory_device::erase(std::uint64_t offset, std::uint64_t bytes,
                                                    io::cancel_token token) {
  if (auto fits = check_erase(geometry(), offset, bytes); !fits)
    co_return io::block_failed(fits.error());
  operation op(*this, access::erase, offset, bytes);
  for (std::uint64_t done = 0; done < bytes;) {
    if (token.requested())
      co_return io::block_failed(io::error::canceled);
    if (auto got = co_await turns_.acquire(token); !got)
      co_return io::block_failed(got.error());
    turn held(turns_);
    if (auto no = refusal(op.kind))
      co_return io::block_failed(*no);
    op.begin();
    co_await ex_->sleep_for(stuck_ ? config_.busy_limit : config_.erase_time);
    if (auto why = piece_end(true))
      co_return io::block_failed(*why);
    std::ranges::fill(media_.subspan(static_cast<std::size_t>(offset + done), config_.erase_unit),
                      std::byte{0xff});
    mark(offset + done, config_.erase_unit, unit_state::erased);
    ++stats_.units_erased;
    done += config_.erase_unit;
    if (done == bytes)
      op.finish();
    if (step())
      co_return io::block_failed(io::error::not_connected);
  }
  ++stats_.erases;
  co_return io::outcome<void>{};
}

static_assert(device<memory_device>);

} // namespace vtr::flash
