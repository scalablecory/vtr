// The bodies of the simulated SDIO card and controller (../sim_io_card.hpp, which declares
// them and includes this file at its end; include that header).
#pragma once

#include <algorithm>
#include <utility>
#include <vtr/sdio/testing/sim_io_card.hpp> // IWYU pragma: keep

namespace vtr::sdio::testing {

// CURRENT_STATE in R6 and R1 of a card without SD memory: 15 (4.10.8).
inline constexpr std::uint32_t io_only_state = 15u << 9;

// --- the card ------------------------------------------------------------------------------------

inline sim_io_card::sim_io_card(card_options options) : common(cis_end), o_(options) {
  build_cis();
  power_cycle();
}

inline void sim_io_card::build_cis() {
  std::uint32_t at = cis_begin;
  auto put = [&](std::initializer_list<std::uint8_t> bytes) {
    for (const std::uint8_t b : bytes)
      common[at++] = b;
  };
  auto low = [](std::uint32_t v) { return static_cast<std::uint8_t>(v); };
  auto high = [](std::uint32_t v) { return static_cast<std::uint8_t>(v >> 8); };
  cis_at[0] = at;
  put({0x15, 6, 1, 0, 'v', 't', 'r', 0}); // CISTPL_VERS_1, which a reader may skip
  put({0x00});                            // a null tuple
  put({0x20, 4, 0xd0, 0x02, 0xa6, 0xa9}); // CISTPL_MANFID
  put({0x21, 2, 0x0c, 0});                // CISTPL_FUNCID
  put({0x22, 4, 0, 32, 0, o_.speed});     // CISTPL_FUNCE for function 0
  put({0xff});
  for (std::uint8_t n = 1; n <= o_.functions; ++n) {
    cis_at[n] = at;
    put({0x21, 2, 0x0c, 0});
    put({0x22, 42, 1});
    const std::uint32_t body = at - 1;
    at = body + 42;
    common[body + 0x0c] = low(o_.max_block_size[n]);
    common[body + 0x0d] = high(o_.max_block_size[n]);
    common[body + 0x1c] = low(o_.ready_ticks);
    common[body + 0x1d] = high(o_.ready_ticks);
    put({0xff});
  }
}

inline void sim_io_card::reset_io() {
  std::fill_n(common.begin(), cis_begin, std::uint8_t{0});
  common[cccr::revision] = 0x32; // CCCR 2.00, SDIO 2.00
  common[cccr::capability] = o_.capability;
  auto pointer = [&](std::uint32_t at, std::uint32_t to) {
    for (std::uint32_t i = 0; i < 3; ++i)
      common[at + i] = static_cast<std::uint8_t>(to >> (8 * i));
  };
  pointer(cccr::common_cis, cis_at[0]);
  for (std::uint8_t n = 1; n <= o_.functions; ++n) {
    common[fbr::base(n)] = n == 2 ? 7 : 0; // the WLAN interface, or none
    pointer(fbr::base(n) + fbr::cis, cis_at[n]);
  }
  state_ = state::idle;
  power_up_ = o_.power_up_polls;
  left_ = 0;
}

inline void sim_io_card::power_cycle() {
  reset_io();
  late_ = 0;
}

inline std::uint8_t sim_io_card::pending() const noexcept {
  std::uint8_t bits = 0;
  for (std::uint8_t n = 1; n <= o_.functions; ++n)
    if (functions[n].cause && ((common[cccr::interrupt_enable] >> n) & 1) != 0)
      bits |= static_cast<std::uint8_t>(1u << n);
  return bits;
}

inline bool sim_io_card::interrupt() const noexcept {
  if (removed || state_ != state::command ||
      (common[cccr::interrupt_enable] & cccr::master_interrupt) == 0)
    return false;
  return idle_interrupt || pending() != 0;
}

inline bool sim_io_card::take_wire(std::uint8_t index, wire& out_what) {
  for (auto it = wires_.begin(); it != wires_.end(); ++it) {
    if (it->index != index)
      continue;
    if (it->skip > 0) {
      --it->skip;
      return false;
    }
    out_what = it->what;
    if (--it->times == 0)
      wires_.erase(it);
    return true;
  }
  return false;
}

inline reply sim_io_card::command(const sd::command& sent) {
  log.push_back(sent.index);
  wire what{};
  const bool disturbed = take_wire(sent.index, what);
  if (removed || (disturbed && what == wire::command_dropped))
    return {};
  if (disturbed && what == wire::command_damaged) {
    late_ |= flag::com_crc_error;
    return {};
  }
  if (disturbed && what == wire::command_illegal)
    return refuse_command();
  reply r = answer(sent);
  if (disturbed && what == wire::answer_dropped)
    r.answered = false;
  if (disturbed && what == wire::answer_damaged)
    r.crc_error = true;
  return r;
}

inline reply sim_io_card::refuse_command() {
  late_ |= flag::illegal_command;
  return {};
}

inline reply sim_io_card::answer(const sd::command& c) {
  const auto says = [](std::uint32_t word) { return reply{.answered = true, .words = {word}}; };
  switch (c.index) {
  case sd::cmd::go_idle_state: // the I/O side takes no notice (4.4)
    return {};
  case cmd::io_send_op_cond: {
    if (state_ != state::idle && state_ != state::ready)
      return refuse_command();
    std::uint32_t word = std::uint32_t{o_.functions} << 28 | std::uint32_t{o_.memory} << 27 |
                         (o_.voltages & 0xff'ffff);
    if ((c.argument & 0xff'ffff) == 0) // an inquiry
      return says(word | std::uint32_t{power_up_ == 0} << 31);
    word &= 0xff00'0000 | c.argument; // of its voltages, those that were offered
    if ((c.argument & o_.voltages) == 0)
      violations.push_back("CMD5 with a voltage the card does not have");
    if (power_up_ != 0) {
      power_up_ -= power_up_ > 0;
      return says(word);
    }
    state_ = state::ready;
    return says(word | 1u << 31);
  }
  case sd::cmd::send_relative_addr:
    if (state_ != state::ready && state_ != state::standby)
      return refuse_command();
    state_ = state::standby;
    late_ = 0; // R6 and R1 have the flags too, and an answer clears them
    return says(std::uint32_t{o_.address} << 16 | io_only_state);
  case sd::cmd::select_card:
    if (state_ != state::standby || (c.argument >> 16) != o_.address)
      return refuse_command();
    state_ = state::command;
    late_ = 0;
    return says(io_only_state);
  case cmd::io_rw_direct:
    return state_ == state::command ? direct(c.argument) : refuse_command();
  case cmd::io_rw_extended:
    return state_ == state::command ? extended_command(c.argument) : refuse_command();
  default:
    return refuse_command();
  }
}

inline std::uint32_t sim_io_card::r5_word(std::uint32_t flags, std::uint8_t data) {
  const std::uint32_t now = left_ != 0 ? 2u << 12 : 1u << 12; // TRN or CMD
  return std::exchange(late_, 0) | flags | now | data;
}

inline reply sim_io_card::direct(std::uint32_t argument) {
  const bool write = (argument >> 31) != 0;
  const auto function = static_cast<std::uint8_t>((argument >> 28) & 7);
  const std::uint32_t address = (argument >> 9) & (address_space - 1);
  const auto value = static_cast<std::uint8_t>(argument);
  const bool stops = write && function == 0 && address == cccr::io_abort;
  if (stops && refuse_abort)
    return {};
  if (left_ != 0 && !stops) { // no SDC: the only CMD52 of a transfer is an abort (table 6-2)
    violations.push_back("CMD52 during a transfer");
    return refuse_command();
  }
  if (function > o_.functions)
    return {.answered = true, .words = {r5_word(flag::function_number, 0)}};
  if (function != 0) {
    if (((common[cccr::io_enable] >> function) & 1) == 0)
      violations.push_back("a register of a function that is not enabled");
    if (const std::uint32_t flags = std::exchange(functions[function].refuse, 0); flags != 0)
      return {.answered = true, .words = {r5_word(flags, 0)}};
  }
  std::uint8_t data = value;
  if (write)
    write_register(function, address, value);
  else
    data = read_register(function, address);
  return {.answered = true, .words = {r5_word(0, data)}};
}

inline reply sim_io_card::extended_command(std::uint32_t argument) {
  const auto function = static_cast<std::uint8_t>((argument >> 28) & 7);
  const bool blocks = ((argument >> 27) & 1) != 0;
  const std::uint32_t count = argument & 0x1ff;
  if (left_ != 0) {
    violations.push_back("CMD53 during a transfer");
    return refuse_command();
  }
  if ((common[cccr::bus_interface] & cccr::pull_up_off) == 0)
    violations.push_back("CMD53 with the pull-up on DAT3");
  if (function == 0 || function > o_.functions)
    return {.answered = true, .words = {r5_word(flag::function_number, 0)}};
  if (((common[cccr::io_enable] >> function) & 1) == 0)
    violations.push_back("CMD53 to a function that is not enabled");
  if (const std::uint32_t flags = std::exchange(functions[function].refuse, 0); flags != 0)
    return {.answered = true, .words = {r5_word(flags, 0)}};
  const std::uint32_t at = fbr::base(function) + fbr::block_size;
  const std::uint32_t set = common[at] | std::uint32_t{common[at + 1]} << 8;
  block_ = blocks ? set : (count == 0 ? max_bytes : count);
  if (blocks && (o_.capability & cccr::multi_block) == 0)
    violations.push_back("blocks on a card without them");
  if (blocks && count == 0)
    violations.push_back("a transfer without an end");
  if (block_ == 0 || block_ > o_.max_block_size[function]) {
    violations.push_back("a block larger than the function's largest");
    return {.answered = true, .words = {r5_word(flag::out_of_range, 0)}};
  }
  left_ = blocks ? count : 1;
  done_ = 0;
  function_ = function;
  writing_ = (argument >> 31) != 0;
  counting_ = ((argument >> 26) & 1) != 0;
  at_ = (argument >> 9) & (address_space - 1);
  return {.answered = true, .words = {r5_word(0, 0)}};
}

inline bool sim_io_card::read_block(std::span<std::byte> out, bool& out_crc) {
  if (removed || left_ == 0 || writing_ || stop_after_blocks == static_cast<int>(done_))
    return false;
  if (out.size() != block_)
    violations.push_back("a block of another size than the card sends");
  for (std::byte& b : out) {
    b = std::byte{read_register(function_, at_)};
    at_ += counting_;
  }
  out_crc = damage_block == static_cast<int>(done_);
  if (out_crc)
    damage_block = -1;
  ++done_;
  --left_;
  return true;
}

inline bool sim_io_card::write_block(std::span<const std::byte> in, bool& out_crc) {
  if (removed || left_ == 0 || !writing_ || stop_after_blocks == static_cast<int>(done_))
    return false;
  if (in.size() != block_)
    violations.push_back("a block of another size than the card takes");
  out_crc = damage_block == static_cast<int>(done_);
  if (out_crc) { // the card drops it and waits
    damage_block = -1;
    return true;
  }
  for (const std::byte b : in) {
    write_register(function_, at_, std::to_integer<std::uint8_t>(b));
    at_ += counting_;
  }
  ++done_;
  --left_;
  return true;
}

inline std::uint8_t sim_io_card::read_register(std::uint8_t function, std::uint32_t address) {
  if (function == 0)
    return read_common(address);
  sim_function& f = functions[function];
  if (address == fifo_address) {
    if (f.fifo_out.empty())
      return 0;
    const std::uint8_t value = f.fifo_out.front();
    f.fifo_out.pop_front();
    return value;
  }
  return address < f.memory.size() ? f.memory[address] : 0;
}

inline void sim_io_card::write_register(std::uint8_t function, std::uint32_t address,
                                        std::uint8_t value) {
  if (function == 0)
    return write_common(address, value);
  sim_function& f = functions[function];
  ++f.writes[address];
  if (address == fifo_address)
    f.fifo_in.push_back(value);
  else if (address == cause_address)
    f.cause = f.cause && f.cause_sticks;
  else if (address < f.memory.size())
    f.memory[address] = value;
}

inline std::uint8_t sim_io_card::read_common(std::uint32_t address) {
  if (address == cccr::interrupt_pending)
    return pending();
  if (address == cccr::io_ready) {
    std::uint8_t ready = 0;
    for (std::uint8_t n = 1; n <= o_.functions; ++n) {
      if (functions[n].still_ready_polls > 0) { // going down, whatever is written meanwhile
        --functions[n].still_ready_polls;
        ready |= static_cast<std::uint8_t>(1u << n);
        continue;
      }
      if (((common[cccr::io_enable] >> n) & 1) == 0)
        continue;
      if (functions[n].ready_polls > 0)
        --functions[n].ready_polls;
      else if (functions[n].ready_polls == 0)
        ready |= static_cast<std::uint8_t>(1u << n);
    }
    return ready;
  }
  return address < common.size() ? common[address] : 0;
}

inline void sim_io_card::write_common(std::uint32_t address, std::uint8_t value) {
  const auto real = static_cast<std::uint8_t>((2u << o_.functions) - 2); // functions' bits
  ++functions[0].writes[address];
  if (address == cccr::io_abort) {
    if ((value & cccr::card_reset) != 0) {
      ++resets;
      reset_io();
      return;
    }
    ++aborts;
    if ((value & 7) == function_)
      left_ = 0;
  } else if (address == cccr::io_enable) {
    common[address] = value & real;
  } else if (address == cccr::interrupt_enable) {
    common[address] = value & (real | cccr::master_interrupt);
  } else if (address == cccr::bus_interface ||
             (address >= cccr::vendor && address < cccr::vendor_end)) {
    common[address] = value;
  } else if (address >= fbr::base(1) && address < fbr::base(8) &&
             ((address & 0xff) == fbr::block_size || (address & 0xff) == fbr::block_size + 1)) {
    if ((o_.capability & cccr::multi_block) != 0)
      common[address] = value;
  } else {
    violations.push_back("a write to a read-only register of function 0");
  }
}

// --- the controller -----------------------------------------------------------------------

inline io::result<std::uint32_t> sim_io_host::set_clock(std::uint32_t hz) noexcept {
  clock_hz = hz;
  return hz;
}

inline io::result<void> sim_io_host::set_bus_width(std::uint8_t bits) noexcept {
  width = bits;
  return {};
}

inline void sim_io_host::finish(io::result<void> status) noexcept {
  sd::request* r = std::exchange(running_, nullptr);
  r->status = status;
  r->on_complete(*r);
}

inline void sim_io_host::begin() {
  sd::request& r = *running_;
  if (closed)
    return finish(std::unexpected(io::error::closed));
  if (r.token.requested())
    return finish(std::unexpected(io::error::canceled));
  if (!present)
    return finish(std::unexpected(io::error::not_connected));
  commands.push_back(r.cmd);
  const bool data = r.data != sd::data_direction::none;
  if (card_->selected() && data && card_->wide() != (width == 4))
    violations.push_back("the host's bus width is not the card's");
  const reply said = card_->command(r.cmd);
  if (r.cmd.response == sd::response_type::none)
    return finish({});
  if (!said.answered)
    return finish(std::unexpected(io::error::timed_out));
  if (said.crc_error)
    return finish(std::unexpected(io::error::io_failure));
  r.response = said.words;
  if (!data)
    return finish({});
  if ((said.words[0] & flag::failures) != 0)
    return finish(std::unexpected(io::error::io_failure));
  moved_ = 0;
}

inline void sim_io_host::move() {
  sd::request& r = *running_;
  if (r.token.requested())
    return finish(std::unexpected(io::error::canceled));
  bool crc = false, moved = false;
  if (r.data == sd::data_direction::read) {
    std::vector<std::byte> block(r.block_size);
    moved = card_->read_block(block, crc);
    if (moved && !crc)
      std::ranges::copy(block, r.buffer.append(r.block_size).begin());
  } else {
    moved = card_->write_block(
        r.buffer.bytes().subspan(std::size_t{moved_} * r.block_size, r.block_size), crc);
  }
  if (!moved)
    return finish(std::unexpected(io::error::timed_out));
  if (crc)
    return finish(std::unexpected(io::error::io_failure));
  if (++moved_ == r.blocks)
    finish({});
}

inline bool sim_io_host::poll() noexcept {
  if (fn_ != nullptr && !card_->transferring() && card_->interrupt()) {
    std::exchange(fn_, nullptr)(context_);
    return true;
  }
  if (running_ != nullptr) { // in its data stage, or stuck
    if (stuck && !running_->token.requested())
      return false;
    move();
    return true;
  }
  running_ = queue_.pop_front();
  if (running_ == nullptr)
    return false;
  if (!stuck || running_->token.requested())
    begin();
  return true;
}

} // namespace vtr::sdio::testing
