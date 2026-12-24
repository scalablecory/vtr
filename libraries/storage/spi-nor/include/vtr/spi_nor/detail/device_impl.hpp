// The bodies of spi_nor::device (vtr/spi_nor/device.hpp, which declares them with their
// contracts and includes this file at its end; include that header).
#pragma once

#include <algorithm>
#include <utility>
#include <vtr/spi_nor/device.hpp>

namespace vtr::spi_nor {

namespace detail {

// A part that is released from power-down answers after some microseconds (3 on W25Q128JV).
inline constexpr time::duration wake_time = time::microseconds(100);
// How long an answer of all ones is waited out at open before the part counts as absent.
inline constexpr time::duration silence_limit = time::milliseconds(10);
inline constexpr time::duration open_poll = time::milliseconds(1);

constexpr time::duration poll_interval(const duration_range& takes) noexcept {
  return std::clamp(time::nanoseconds(takes.typical.ns / 8), time::duration(time::microseconds(10)),
                    time::duration(time::milliseconds(10)));
}

constexpr io::error from_bus(spi::error e) noexcept {
  switch (e) {
  case spi::error::no_buffer_space:
    return io::error::no_buffer_space;
  case spi::error::timeout:
    return io::error::timed_out;
  default:
    return io::error::io_failure;
  }
}

} // namespace detail

template <spi::device Spi, io::buffer_source Buffers>
device<Spi, Buffers>::device(exec::executor& ex, Spi& spi, Buffers& buffers, device_config config)
    : ex_(&ex), spi_(&spi), buffers_(&buffers), config_(config), turns_(ex, 1) {
  if (!config_.valid() || buffers_->buffer_size() < min_buffer)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
}

// --- transactions --------------------------------------------------------------------------

template <spi::device Spi, io::buffer_source Buffers>
device<Spi, Buffers>::transaction::transaction(Spi& spi, vtr::lease& buffer, std::uint32_t at,
                                               std::uint32_t write, std::uint32_t read) noexcept
    : buffer_(&buffer),
      transfer_(spi.transfer((buffer.set_region(at, write + read), std::move(buffer)),
                             read == 0 ? spi::message::write(write)
                                       : spi::message::write_read(write, read),
                             io::cancel_token{})) {}

template <spi::device Spi, io::buffer_source Buffers>
typename device<Spi, Buffers>::failure device<Spi, Buffers>::transaction::await_resume() {
  spi::completion done = transfer_.await_resume();
  *buffer_ = std::move(done.buffer);
  if (!done.status)
    return detail::from_bus(done.status.error());
  return std::nullopt;
}

template <spi::device Spi, io::buffer_source Buffers>
typename device<Spi, Buffers>::transaction
device<Spi, Buffers>::ask(vtr::lease& buffer, std::uint8_t opcode, std::uint32_t reply) noexcept {
  buffer.storage()[0] = static_cast<std::byte>(opcode);
  return transaction(*spi_, buffer, 0, 1, reply);
}

template <spi::device Spi, io::buffer_source Buffers>
std::uint8_t device<Spi, Buffers>::reply_byte(const vtr::lease& buffer, std::uint32_t i) noexcept {
  return std::to_integer<std::uint8_t>(buffer.storage()[1 + i]);
}

template <spi::device Spi, io::buffer_source Buffers>
void device<Spi, Buffers>::place(vtr::lease& buffer, const command& start,
                                 std::span<const std::byte> data) noexcept {
  std::byte* const out = std::ranges::copy(start.span(), buffer.storage() + command_at).out;
  std::ranges::copy(data, out);
}

// --- waiting and changing ------------------------------------------------------------------

template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure>
device<Spi, Buffers>::wait_ready(vtr::lease& buffer, time::duration interval, time::instant until) {
  for (;;) {
    const time::instant looked = ex_->now();
    const bool by_flags = part_.failures == failure_flags::flag_status;
    if (auto failed =
            co_await ask(buffer, by_flags ? opcode::read_flag_status : opcode::read_status, 1);
        failed)
      co_return failed;
    ++stats_.polls;
    status_ = reply_byte(buffer);
    if (is_ready(part_, status_))
      co_return std::nullopt;
    if (looked >= until) {
      ++stats_.timeouts;
      co_return io::error::timed_out;
    }
    co_await ex_->sleep_until(std::min(ex_->now() + interval, until));
  }
}

template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure>
device<Spi, Buffers>::clear_failure(vtr::lease& buffer) {
  if (const auto clear = clear_opcode(part_.failures)) {
    if (auto failed = co_await ask(buffer, *clear); failed)
      co_return failed;
  }
  co_return co_await ask(buffer, opcode::write_disable);
}

template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure> device<Spi, Buffers>::settle(vtr::lease& buffer) {
  if (auto failed = co_await wait_ready(buffer, detail::open_poll, settled_by_); failed)
    co_return failed;
  // Its own caller was told already, or is gone: the next program must not find its flags.
  if (auto failed = co_await clear_failure(buffer); failed)
    co_return failed;
  unsettled_ = false;
  co_return std::nullopt;
}

template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure>
device<Spi, Buffers>::change(vtr::lease& buffer, std::uint32_t bytes, duration_range takes) {
  if (auto failed = co_await ask(buffer, opcode::write_enable); failed)
    co_return failed;
  if (auto failed = co_await ask(buffer, opcode::read_status, 1); failed)
    co_return failed;
  const std::uint8_t before = reply_byte(buffer);
  if ((before & (status_bit::busy | status_bit::write_enabled)) != status_bit::write_enabled) {
    ++stats_.latch_refused;
    co_return io::error::io_failure;
  }

  unsettled_ = true; // from here on, also if this frame is destroyed
  settled_by_ = ex_->now() + takes.most;
  if (auto failed = co_await transaction(*spi_, buffer, command_at, bytes, 0); failed)
    co_return failed;
  settled_by_ = ex_->now() + takes.most;
  co_await ex_->sleep_for(std::min(takes.typical, takes.most));
  if (auto failed = co_await wait_ready(buffer, detail::poll_interval(takes), settled_by_); failed)
    co_return failed;

  const outcome said = outcome_of(part_, before, status_);
  bool latch_left = false;
  if (said == outcome::done && config_.clears_write_latch) {
    // Looked at on its own, not in the byte that said ready: the part may have changed the
    // one bit before the other.
    if (auto failed = co_await ask(buffer, opcode::read_status, 1); failed)
      co_return failed;
    latch_left = (reply_byte(buffer) & status_bit::write_enabled) != 0;
  }
  if (said != outcome::done || latch_left) {
    latch_left ? ++stats_.latch_left : ++stats_.flagged;
    if (auto failed = co_await clear_failure(buffer); failed)
      co_return failed;
  }
  unsettled_ = false;
  if (said == outcome::done && !latch_left)
    co_return std::nullopt;
  co_return said == outcome::refused ? io::error::read_only : io::error::io_failure;
}

// --- open ----------------------------------------------------------------------------------

template <spi::device Spi, io::buffer_source Buffers>
task<io::outcome<void>> device<Spi, Buffers>::open(io::cancel_token token) {
  if (token.requested())
    co_return io::block_failed(io::error::canceled);
  if (auto got = co_await turns_.acquire(token); !got)
    co_return io::block_failed(got.error());
  flash::turn held(turns_);
  vtr::lease buffer = buffers_->try_acquire(0);
  if (buffer.empty())
    co_return io::block_failed(io::error::no_buffer_space);
  open_ = false;
  ++opens_; // ends the operations that are between two pieces
  part_ = {};
  id_ = {};
  table_ = sfdp_status::reading;
  failure failed = co_await find_part(buffer, token);
  if (!failed)
    failed = co_await prepare_part(buffer);
  if (failed) {
    part_ = {};
    co_return io::block_failed(*failed);
  }
  open_ = true;
  co_return io::outcome<void>{};
}

// Wakes the part and reads what it is into id_, table_ and part_.
template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure>
device<Spi, Buffers>::find_part(vtr::lease& buffer, io::cancel_token token) {
  if (auto failed = co_await ask(buffer, opcode::release_power_down); failed)
    co_return failed;
  co_await ex_->sleep_for(detail::wake_time);
  // All ones is no part, not a busy one, unless it changes soon.
  const time::instant start = ex_->now();
  time::duration limit = std::min(detail::silence_limit, config_.open_limit);
  for (;;) {
    const failure waited = co_await wait_ready(buffer, detail::open_poll, start + limit);
    if (!waited)
      break;
    if (*waited != io::error::timed_out)
      co_return waited;
    if (status_ == 0xff)
      co_return io::error::not_connected;
    if (limit == config_.open_limit)
      co_return waited;
    limit = config_.open_limit;
  }

  // The part answered, so an identity of all ones is a part that ignores commands: busy, and
  // saying so only in the flag status register, which nothing says it has yet.
  for (;;) {
    if (auto failed = co_await ask(buffer, opcode::read_id, 3); failed)
      co_return failed;
    id_ = {reply_byte(buffer), {reply_byte(buffer, 1), reply_byte(buffer, 2)}};
    if (id_.manufacturer == 0x00)
      co_return io::error::not_connected;
    if (id_.manufacturer != 0xff)
      break;
    if (ex_->now() >= start + config_.open_limit)
      co_return io::error::timed_out;
    co_await ex_->sleep_for(detail::open_poll);
  }

  sfdp_reader reader;
  while (const auto want = reader.next()) {
    if (token.requested())
      co_return io::error::canceled;
    const command start_read = sfdp_command(want->address);
    place(buffer, start_read);
    if (auto failed = co_await transaction(*spi_, buffer, command_at, start_read.size, want->bytes);
        failed)
      co_return failed;
    reader.feed({buffer.storage() + command_at + start_read.size, want->bytes});
  }
  table_ = reader.status();
  part found = table_ == sfdp_status::ready ? reader.description() : part{};
  if (found.failures == failure_flags::none)
    found.failures = flags_of(id_);
  if (config_.correct != nullptr)
    config_.correct(id_, found);
  if (!found.valid() || config_.program_unit > found.page ||
      config_.program_unit > found.erases[0].bytes ||
      config_.program_unit >
          std::bit_floor(buffer.capacity() - command_at - sizeof(command::bytes)))
    co_return io::error::unsupported;
  part_ = found;
  co_return std::nullopt;
}

// Brings the part that find_part() found to the state the operations need.
template <spi::device Spi, io::buffer_source Buffers>
task<typename device<Spi, Buffers>::failure>
device<Spi, Buffers>::prepare_part(vtr::lease& buffer) {
  // Now that part_ says which register tells it.
  if (auto failed = co_await wait_ready(buffer, detail::open_poll, ex_->now() + config_.open_limit);
      failed)
    co_return failed;
  std::array<std::uint8_t, 2> commands{};
  std::size_t count = 0;
  if (part_.address == addressing::four_mode_write_enabled)
    commands[count++] = opcode::write_enable;
  if (part_.address == addressing::four_mode ||
      part_.address == addressing::four_mode_write_enabled)
    commands[count++] = opcode::enter_four_mode;
  if (part_.address == addressing::three && part_.has_four_mode)
    commands[count++] = opcode::leave_four_mode;
  for (std::size_t i = 0; i < count; ++i)
    if (auto failed = co_await ask(buffer, commands[i]); failed)
      co_return failed;
  if (auto failed = co_await clear_failure(buffer); failed) // whatever is left from before
    co_return failed;

  if (auto failed = co_await ask(buffer, opcode::read_status, 1); failed)
    co_return failed;
  const std::uint8_t status = reply_byte(buffer);
  if (status == 0xff)
    co_return io::error::not_connected;
  const bool flags_there =
      part_.failures == failure_flags::status_30h || part_.failures == failure_flags::status_82h;
  const int elsewhere = flags_there ? status_bit::erase_failed | status_bit::program_failed : 0;
  protection_ = static_cast<std::uint8_t>(status & config_.protection_bits & ~elsewhere);
  co_return std::nullopt;
}

// --- the operations ------------------------------------------------------------------------

template <spi::device Spi, io::buffer_source Buffers>
task<io::completion<std::size_t>> device<Spi, Buffers>::read(std::uint64_t offset,
                                                             std::uint32_t bytes, vtr::lease into,
                                                             io::cancel_token token) {
  if (!open_)
    co_return io::block_failed(io::error::closed, std::move(into));
  if (auto fits = flash::check_read(geometry(), offset, bytes, into); !fits)
    co_return io::block_failed(fits.error(), std::move(into));
  const std::uint32_t opened = opens_;
  vtr::lease buffer;
  for (std::uint32_t done = 0; done < bytes;) {
    failure failed;
    if (token.requested())
      failed = io::error::canceled;
    else if (auto got = co_await turns_.acquire(token); !got)
      failed = got.error();
    if (failed) {
      into.trim_back(done);
      co_return io::block_failed(*failed, std::move(into));
    }
    flash::turn held(turns_);
    if (opens_ != opened) {
      into.trim_back(done);
      co_return io::block_failed(io::error::closed, std::move(into));
    }
    if (buffer.empty())
      buffer = buffers_->try_acquire(0);
    if (buffer.empty())
      co_return io::block_failed(io::error::no_buffer_space, std::move(into));
    if (unsettled_)
      failed = co_await settle(buffer);
    const command start = read_command(part_, offset + done);
    const std::uint32_t piece =
        std::min(bytes - done, buffer.capacity() - command_at - std::uint32_t{start.size});
    if (!failed) {
      place(buffer, start);
      failed = co_await transaction(*spi_, buffer, command_at, start.size, piece);
    }
    if (failed) {
      into.trim_back(done);
      co_return io::block_failed(*failed, std::move(into));
    }
    std::ranges::copy(std::span(buffer.storage() + command_at + start.size, piece),
                      into.append(piece).begin());
    ++stats_.reads;
    done += piece;
  }
  co_return io::completion<std::size_t>{std::size_t{bytes}, std::move(into)};
}

template <spi::device Spi, io::buffer_source Buffers>
task<io::completion<std::size_t>>
device<Spi, Buffers>::program(std::uint64_t offset, vtr::lease data, io::cancel_token token) {
  if (!open_)
    co_return io::block_failed(io::error::closed, std::move(data));
  if (auto fits = flash::check_program(geometry(), offset, data); !fits)
    co_return io::block_failed(fits.error(), std::move(data));
  if (read_only())
    co_return io::block_failed(io::error::read_only, std::move(data));
  const std::uint32_t opened = opens_;
  const std::span<const std::byte> bytes = data.bytes();
  vtr::lease buffer;
  for (std::size_t done = 0; done < bytes.size();) {
    if (token.requested())
      co_return io::block_failed(io::error::canceled, std::move(data));
    if (auto got = co_await turns_.acquire(token); !got)
      co_return io::block_failed(got.error(), std::move(data));
    flash::turn held(turns_);
    if (opens_ != opened)
      co_return io::block_failed(io::error::closed, std::move(data));
    if (buffer.empty())
      buffer = buffers_->try_acquire(0);
    if (buffer.empty())
      co_return io::block_failed(io::error::no_buffer_space, std::move(data));
    failure failed;
    if (unsettled_)
      failed = co_await settle(buffer);
    const command start = program_command(part_, offset + done);
    const std::uint32_t room =
        std::bit_floor(buffer.capacity() - command_at - std::uint32_t{start.size});
    const std::uint32_t piece = program_piece(part_, offset + done, bytes.size() - done, room);
    if (!failed) {
      place(buffer, start, bytes.subspan(done, piece));
      failed = co_await change(buffer, start.size + piece, part_.page_takes);
    }
    if (failed)
      co_return io::block_failed(*failed, std::move(data));
    ++stats_.pages;
    done += piece;
  }
  co_return io::completion<std::size_t>{bytes.size(), std::move(data)};
}

template <spi::device Spi, io::buffer_source Buffers>
task<io::outcome<void>> device<Spi, Buffers>::erase(std::uint64_t offset, std::uint64_t bytes,
                                                    io::cancel_token token) {
  if (!open_)
    co_return io::block_failed(io::error::closed);
  if (auto fits = flash::check_erase(geometry(), offset, bytes); !fits)
    co_return io::block_failed(fits.error());
  if (read_only())
    co_return io::block_failed(io::error::read_only);
  const std::uint32_t opened = opens_;
  vtr::lease buffer;
  for (std::uint64_t done = 0; done < bytes;) {
    if (token.requested())
      co_return io::block_failed(io::error::canceled);
    if (auto got = co_await turns_.acquire(token); !got)
      co_return io::block_failed(got.error());
    flash::turn held(turns_);
    if (opens_ != opened)
      co_return io::block_failed(io::error::closed);
    if (buffer.empty())
      buffer = buffers_->try_acquire(0);
    if (buffer.empty())
      co_return io::block_failed(io::error::no_buffer_space);
    failure failed;
    if (unsettled_)
      failed = co_await settle(buffer);
    const erase_type& type = erase_piece(part_, offset + done, bytes - done);
    if (!failed) {
      const command start = erase_command(part_, type, offset + done);
      place(buffer, start);
      failed = co_await change(buffer, start.size, type.takes);
    }
    if (failed)
      co_return io::block_failed(*failed);
    ++stats_.erases;
    done += type.bytes;
  }
  co_return io::outcome<void>{};
}

} // namespace vtr::spi_nor
