// The bodies of the mass storage driver: the transport's encodings, the stages of a command and
// the reset recovery, then the disk's operations. Contracts are in `../mass_storage.hpp`, which
// includes this file at its end; included first, it includes mass_storage.hpp, which then
// finishes this file's definitions.
#pragma once

#include <algorithm>
#include <bit>
#include <cstring>
#include <vtr/core/endian.hpp>
#include <vtr/usb/mass_storage.hpp> // IWYU pragma: keep

namespace vtr::usb::msc {

inline std::optional<storage_function> find_storage(std::span<const std::byte> config) noexcept {
  const auto head = parse_configuration_header(config);
  if (!head || head->total_length > config.size())
    return std::nullopt;
  storage_function f;
  f.configuration = head->value;
  bool inside = false, have_in = false, have_out = false;
  descriptor_walker walk(config.first(head->total_length));
  while (const auto v = walk.next()) {
    if (const auto i = parse_interface(*v)) {
      inside = i->interface_class == class_storage && i->interface_subclass == subclass_scsi &&
               i->interface_protocol == protocol_bulk && i->alternate == 0;
      have_in = have_out = false;
      f.interface = i->number;
      continue;
    }
    const auto e = inside ? parse_endpoint(*v) : std::nullopt;
    if (!e || e->type != transfer_type::bulk)
      continue;
    bool& have = e->dir() == direction::in ? have_in : have_out;
    if (!have)
      (e->dir() == direction::in ? f.in : f.out) = *e;
    have = true;
    if (have_in && have_out)
      return f;
  }
  return std::nullopt;
}

inline void encode_command(std::span<std::byte, command_bytes> out, std::uint32_t tag,
                           std::uint32_t bytes, direction dir,
                           const scsi::command& block) noexcept {
  std::memset(out.data(), 0, out.size());
  store_le32(out.data(), command_signature);
  store_le32(out.data() + 4, tag);
  store_le32(out.data() + 8, bytes);
  out[12] = std::byte{static_cast<std::uint8_t>(bytes != 0 && dir == direction::in ? 0x80 : 0)};
  out[14] = std::byte{block.size}; // byte 13 is the unit: 0
  std::memcpy(out.data() + 15, block.bytes.data(), block.bytes.size());
}

inline std::optional<command_status> parse_status(std::span<const std::byte> packet) noexcept {
  if (packet.size() != status_bytes || load_le32(packet.data()) != status_signature)
    return std::nullopt;
  return command_status{load_le32(packet.data() + 4), load_le32(packet.data() + 8),
                        std::to_integer<std::uint8_t>(packet[12])};
}

namespace detail {
// The most packets of one bulk transfer (DWC2 takes 1023).
inline constexpr std::uint32_t max_packets = 512;

// A lease of `memory` for `bytes` from an endpoint that sends `packet` at a time: with room for
// whole packets and no more, or the transfer would take the next stage's too. It is at the end
// of whole cache lines, the unit a controller that is not coherent is lent.
inline vtr::lease packets_for(std::uint32_t bytes, std::uint32_t packet,
                              std::span<std::byte> memory) noexcept {
  const std::uint32_t room = (bytes + packet - 1) / packet * packet;
  const std::uint32_t lines = (room + 63) / 64 * 64;
  vtr::lease part = vtr::lease::borrow(memory.first(lines));
  part.set_region(lines - room, 0);
  return part;
}

// A pipe's failure as the disk's: what an endpoint or a controller refuses is not the caller's
// mistake.
constexpr io::error transport_error(io::error e) noexcept {
  return e == io::error::unsupported || e == io::error::invalid_argument ||
                 e == io::error::message_too_long
             ? io::error::io_failure
             : e;
}

// `whole` with room for only `bytes` more, as a controller fills all the room it is given; and
// uncut() after the transfer. The storage and its owner are the same, so a controller that keeps
// the lease keeps the storage.
inline vtr::lease cut(vtr::lease whole, std::uint32_t bytes) noexcept {
  const std::uint32_t offset = whole.offset(), size = whole.size();
  const auto raw = whole.detach();
  vtr::lease part(raw.storage, offset + size + bytes, raw.release, raw.ctx);
  part.set_region(offset, size);
  return part;
}
inline vtr::lease uncut(vtr::lease part, std::uint32_t capacity) noexcept {
  if (part.empty())
    return part;
  const std::uint32_t offset = part.offset(), size = part.size();
  const auto raw = part.detach();
  vtr::lease whole(raw.storage, capacity, raw.release, raw.ctx);
  whole.set_region(offset, size);
  return whole;
}
} // namespace detail

// --- a command's stages --------------------------------------------------------------------------

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::clear(pipe& p, io::cancel_token stop) {
  const auto address = static_cast<std::uint8_t>(p.endpoint | (p.dir == direction::in ? 0x80 : 0));
  const auto c =
      co_await control(*h_, *timers_, dev_->ep0, clear_halt(address), vtr::lease{}, stop);
  if (!c.status)
    co_return std::unexpected(detail::transport_error(c.status.error()));
  p.toggle = false;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::recover(io::cancel_token stop) {
  const setup_packet reset{request_type::class_ | request_type::to_interface, request_reset, 0,
                           interface_, 0};
  const auto c = co_await control(*h_, *timers_, dev_->ep0, reset, vtr::lease{}, stop);
  io::result<void> r{};
  if (!c.status)
    r = std::unexpected(detail::transport_error(c.status.error()));
  for (pipe* halted : {&in_, &out_})
    if (r)
      r = co_await clear(*halted, stop);
  recovery_ = !r;
  ++(r ? stats_.recoveries : stats_.failed_recoveries);
  co_return r;
}

template <host_controller H, io::timer_service T>
task<bool> disk<H, T>::present(time::duration limit) {
  if (busy_ || dev_ == nullptr)
    co_return false;
  const running now(*this);
  const setup_packet status{request_type::in, usb::request::get_status, 0, 0, 2};
  const auto c = co_await control(*h_, *timers_, dev_->ep0, status, reply_.borrow(), {}, limit);
  co_return c.status || c.status.error() == io::error::unsupported; // a STALL is an answer too
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> disk<H, T>::data_in(const request& q, io::cancel_token stop) {
  const std::uint32_t packet = in_.max_packet;
  std::uint32_t moved = 0;
  bool more = true;
  while (more && moved < q.bytes) {
    const std::uint32_t left = q.bytes - moved;
    const std::uint32_t whole = std::min(left - left % packet, packet * detail::max_packets);
    const bool straight = q.data != nullptr && whole != 0;
    const std::uint32_t asked = straight ? whole : left;
    vtr::lease into;
    std::uint32_t capacity = 0;
    if (straight) {
      capacity = q.data->capacity();
      into = detail::cut(std::move(*q.data), whole);
    } else { // whole packets again: `left` is less than one, or a small answer
      into = detail::packets_for(left, packet, reply_.bytes);
    }
    auto c = co_await submit(*h_, in_, std::move(into), stop);
    if (straight)
      *q.data = detail::uncut(std::move(c.buffer), capacity);
    if (!c.status) {
      if (c.status.error() != io::error::unsupported)
        co_return std::unexpected(detail::transport_error(c.status.error()));
      ++stats_.halts; // the unit ends its data early
      task<io::result<void>> cleared = clear(in_, stop);
      if (auto r = co_await std::move(cleared); !r)
        co_return std::unexpected(r.error());
      break;
    }
    const auto got = static_cast<std::uint32_t>(std::min<std::size_t>(*c.status, asked));
    if (!straight && q.data != nullptr)
      std::memcpy(q.data->append(got).data(), c.buffer.bytes().data(), got);
    else if (!straight)
      std::memcpy(answer_.data(), c.buffer.bytes().data(),
                  std::min<std::size_t>(got, answer_.size()));
    moved += got;
    more = got == asked;
  }
  co_return moved;
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> disk<H, T>::data_out(const request& q, io::cancel_token stop) {
  const std::uint32_t offset = q.data->offset();
  std::uint32_t moved = 0;
  while (moved < q.bytes) {
    const std::uint32_t part =
        std::min(q.bytes - moved, std::uint32_t{out_.max_packet} * detail::max_packets);
    q.data->set_region(offset + moved, part);
    auto c = co_await submit(*h_, out_, std::move(*q.data), stop);
    *q.data = std::move(c.buffer);
    if (!q.data->empty())
      q.data->set_region(offset, q.bytes);
    if (!c.status) {
      if (c.status.error() != io::error::unsupported)
        co_return std::unexpected(detail::transport_error(c.status.error()));
      ++stats_.halts; // the unit takes no more
      task<io::result<void>> cleared = clear(out_, stop);
      if (auto r = co_await std::move(cleared); !r)
        co_return std::unexpected(r.error());
      break;
    }
    moved += part;
  }
  co_return moved;
}

template <host_controller H, io::timer_service T>
task<io::result<command_status>> disk<H, T>::status(io::cancel_token stop) {
  for (bool again = true;; again = false) {
    auto c = co_await submit(*h_, in_,
                             detail::packets_for(status_bytes, in_.max_packet, reply_.bytes), stop);
    if (!c.status) {
      if (c.status.error() != io::error::unsupported || !again)
        co_return std::unexpected(detail::transport_error(c.status.error()));
      ++stats_.halts;
      task<io::result<void>> cleared = clear(in_, stop);
      if (auto r = co_await std::move(cleared); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    if (*c.status == 0 && again) // some devices end their data with an empty packet
      continue;
    if (const auto s = parse_status(c.buffer.bytes()))
      co_return *s;
    ++stats_.bad_status;
    co_return std::unexpected(io::error::io_failure);
  }
}

template <host_controller H, io::timer_service T>
auto disk<H, T>::stages(const request& q, io::cancel_token stop) -> task<io::result<ending>> {
  ++stats_.commands;
  const std::uint32_t tag = ++tag_;
  const auto wrapper = std::span(command_.bytes).template first<command_bytes>();
  encode_command(wrapper, tag, q.bytes, q.dir, q.command);
  vtr::lease block = vtr::lease::borrow(wrapper);
  block.commit(command_bytes);
  const auto sent = co_await submit(*h_, out_, std::move(block), stop);
  if (!sent.status) // a STALL here too is an error of the transport (5.3.1)
    co_return std::unexpected(detail::transport_error(sent.status.error()));
  io::result<std::uint32_t> moved{0u};
  if (q.bytes != 0 && q.dir == direction::in)
    moved = co_await data_in(q, stop);
  else if (q.bytes != 0)
    moved = co_await data_out(q, stop);
  if (!moved)
    co_return std::unexpected(moved.error());
  const auto s = co_await status(stop);
  if (!s)
    co_return std::unexpected(s.error());
  if (!answers(*s, tag, q.bytes)) {
    ++stats_.bad_status;
    co_return std::unexpected(io::error::io_failure);
  }
  co_return ending{s->status == 0, std::min(*moved, q.bytes - s->residue)};
}

template <host_controller H, io::timer_service T>
auto disk<H, T>::exchange(request q, io::cancel_token stop) -> task<io::result<ending>> {
  if (recovery_) {
    task<io::result<void>> recovered = recover(stop);
    if (auto r = co_await std::move(recovered); !r)
      co_return std::unexpected(r.error());
  }
  io::linked_cancel_source limited(stop);
  typename T::deadline limit(*timers_, limited.source(), timers_->now() + q.limit);
  recovery_ = true; // until the command has ended, also for one that ends by a throw
  auto r = co_await stages(q, limited.token());
  if (r) {
    recovery_ = false;
    co_return r;
  }
  if (r.error() == io::error::canceled && stop.requested())
    co_return r;
  if (info_.id.removable) // the unit may have reported another medium in what was lost
    lose_medium();
  if (r.error() == io::error::canceled) {
    ++stats_.timeouts;
    co_return std::unexpected(io::error::timed_out);
  }
  co_return r;
}

template <host_controller H, io::timer_service T>
std::optional<io::error> disk<H, T>::judge() noexcept {
  using scsi::sense_key;
  const auto gone = [this] {
    lose_medium();
    return io::error::not_connected;
  };
  if (sense_->deferred) // of an earlier command: this one goes again
    return std::nullopt;
  switch (sense_->key) {
  case sense_key::not_ready:
    return sense_->code == scsi::code_no_medium ? gone() : io::error::io_failure;
  case sense_key::unit_attention:
    if (sense_->code == scsi::code_medium_changed ||
        (sense_->code == scsi::code_changed &&
         sense_->qualifier == scsi::qualifier_capacity_changed))
      return gone();
    // A card can have been exchanged while the reader had no power, and it need not say so. Before
    // the medium is ready() nothing relies on it: a unit reports its own start then.
    if (sense_->code == scsi::code_reset && ready_ && info_.id.removable)
      return gone();
    return std::nullopt;
  case sense_key::data_protect:
    return io::error::read_only;
  case sense_key::illegal_request:
    return io::error::unsupported;
  default:
    return io::error::io_failure;
  }
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> disk<H, T>::run(request q, io::cancel_token stop) {
  const std::uint32_t before = q.data != nullptr ? q.data->size() : 0;
  sense_.reset();
  // The sense of a failed command may say that the medium changed, and says so once: without
  // it, however that comes, the medium is not known to be the same.
  struct unread_sense {
    disk* of = nullptr;
    unread_sense() = default;
    unread_sense(const unread_sense&) = delete;
    unread_sense& operator=(const unread_sense&) = delete;
    ~unread_sense() {
      if (of != nullptr)
        of->lose_medium();
    }
  } unread;
  std::uint32_t moved = 0;
  // One call for the command and for its sense: each call has the callee's frame in this one.
  for (unsigned tries = 1;;) {
    const bool asks_sense = unread.of != nullptr;
    const auto r = co_await exchange(
        asks_sense ? request{.command = scsi::request_sense(), .bytes = scsi::sense_bytes} : q,
        stop);
    if (!asks_sense) {
      if (!r)
        co_return std::unexpected(r.error());
      if (r->passed)
        co_return r->moved;
      ++stats_.failed;
      moved = r->moved;
      unread.of = this;
      continue;
    }
    if (r && r->passed)
      sense_ = scsi::parse_sense(std::span<const std::byte>(answer_).first(
          std::min<std::size_t>(r->moved, answer_.size())));
    if (!sense_)
      co_return std::unexpected(r ? io::error::io_failure : r.error());
    unread.of = nullptr;
    if (scsi::may_lose_cache(*sense_))
      lose_writes();
    // The command was carried out all the same: a recovered error, or nothing to report.
    if (!sense_->deferred && (sense_->key == scsi::sense_key::recovered_error ||
                              (sense_->key == scsi::sense_key::no_sense && sense_->code == 0)))
      co_return moved;
    if (const auto code = judge())
      co_return std::unexpected(*code);
    if (tries++ == attention_tries)
      co_return std::unexpected(io::error::io_failure);
    ++stats_.attentions;
    if (q.dir == direction::in && q.data != nullptr)
      q.data->trim_back(q.data->size() - before);
  }
}

// --- the disk ------------------------------------------------------------------------------------

template <host_controller H, io::timer_service T>
void disk<H, T>::detach() noexcept {
  VTR_ASSERT(!busy_);
  dev_ = nullptr;
  ready_ = recovery_ = false;
  lose_writes(); // it may have been without power before the next start()
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::start(usb::device& on, storage_function function,
                                         io::cancel_token stop) {
  if (busy_) {
    ++stats_.refused_busy;
    co_return std::unexpected(io::error::no_buffer_space);
  }
  const auto takes = [](const endpoint_descriptor& e) {
    return e.max_packet >= 8 && e.max_packet <= max_bulk_packet &&
           std::has_single_bit(e.max_packet);
  };
  if (!takes(function.in) || !takes(function.out))
    co_return std::unexpected(io::error::invalid_argument);
  detach();
  info_ = {};
  io::result<void> r{};
  {
    // Detaches again what was not brought up, however that ended.
    struct attachment {
      disk* of;
      explicit attachment(disk& d) noexcept : of(&d) {}
      attachment(const attachment&) = delete;
      attachment& operator=(const attachment&) = delete;
      ~attachment() {
        if (of != nullptr)
          of->detach();
      }
    } made(*this);
    dev_ = &on;
    const running now(*this);
    r = co_await bring_up(function, stop);
    if (r)
      made.of = nullptr;
  }
  if (!r)
    co_return r;
  task<io::result<void>> step = find_medium(stop);
  co_return co_await std::move(step);
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::bring_up(storage_function f, io::cancel_token stop) {
  auto c = co_await control(*h_, *timers_, dev_->ep0, set_configuration(f.configuration),
                            vtr::lease{}, stop);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  in_ = endpoint_pipe(dev_->address, f.in, dev_->speed);
  out_ = endpoint_pipe(dev_->address, f.out, dev_->speed);
  interface_ = f.interface;
  const setup_packet units{request_type::in | request_type::class_ | request_type::to_interface,
                           request_max_unit, 0, interface_, 1};
  c = co_await control(*h_, *timers_, dev_->ep0, units, reply_.borrow(), stop);
  if (!c.status && c.status.error() != io::error::unsupported)
    co_return std::unexpected(c.status.error());
  if (c.status && *c.status == 1) // the highest unit's number, at most 15
    if (const auto top = std::to_integer<std::uint8_t>(reply_.bytes[0]); top <= 15)
      info_.units = static_cast<std::uint8_t>(top + 1);
  const auto r = co_await run({.command = scsi::inquiry(), .bytes = scsi::inquiry_bytes}, stop);
  if (!r)
    co_return std::unexpected(r.error());
  const auto id = scsi::parse_inquiry(std::span<const std::byte>(answer_).first(*r));
  if (!id || id->type != 0)
    co_return std::unexpected(io::error::unsupported);
  info_.id = *id;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::become_ready(io::cancel_token stop) {
  const time::instant end = timers_->now() + ready_limit;
  for (;;) {
    const auto r = co_await run({.command = scsi::test_unit_ready()}, stop);
    if (r)
      co_return io::result<void>{};
    const bool waits =
        sense_ &&
        (sense_->key == scsi::sense_key::unit_attention ||
         (sense_->key == scsi::sense_key::not_ready && sense_->code != scsi::code_no_medium));
    if (!waits)
      co_return std::unexpected(r.error());
    if (timers_->now() >= end)
      co_return std::unexpected(io::error::timed_out);
    co_await io::pause_until(*timers_, timers_->now() + ready_poll, stop);
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
  }
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::measure(io::cancel_token stop) {
  const std::span<const std::byte> answer(answer_);
  // One call of run() for all three: each call has the callee's frame in this one.
  request ask{.command = scsi::read_capacity_10(), .bytes = scsi::capacity_10_bytes};
  for (bool large = false;;) {
    const auto r = co_await run(ask, stop);
    if (!r)
      co_return std::unexpected(r.error());
    const auto size = large ? scsi::parse_capacity_16(answer.first(*r))
                            : scsi::parse_capacity_10(answer.first(*r));
    if (!large && size && size->blocks == 0) {
      large = true;
      ask = {.command = scsi::read_capacity_16(), .bytes = scsi::capacity_16_bytes};
      continue;
    }
    if (!size)
      co_return std::unexpected(io::error::io_failure);
    if (!scsi::usable(*size))
      co_return std::unexpected(io::error::unsupported);
    info_.capacity = *size;
    co_return io::result<void>{};
  }
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::read_protection(io::cancel_token stop) {
  const auto r =
      co_await run({.command = scsi::mode_sense(), .bytes = scsi::mode_sense_bytes}, stop);
  if (!r && !sense_) // the unit may refuse the command, but not break the transport
    co_return std::unexpected(r.error());
  info_.write_protected = r && scsi::parse_write_protect(std::span<const std::byte>(answer_).first(
                                   std::min<std::size_t>(*r, answer_.size())));
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::find_medium(io::cancel_token stop) {
  if (dev_ == nullptr)
    co_return std::unexpected(io::error::closed);
  if (busy_) {
    ++stats_.refused_busy;
    co_return std::unexpected(io::error::no_buffer_space);
  }
  const running now(*this);
  ready_ = false;
  // Each step in a frame of its own, taken and given back in turn: Clang may make three that are
  // awaited where they are called a part of this one, all there at once.
  constexpr task<io::result<void>> (disk::* steps[])(io::cancel_token) = {
      &disk::become_ready, &disk::measure, &disk::read_protection};
  for (const auto step : steps) {
    task<io::result<void>> work = (this->*step)(stop);
    if (auto r = co_await std::move(work); !r)
      co_return r;
  }
  ready_ = true;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
io::block_geometry disk<H, T>::geometry() const noexcept {
  io::block_geometry g;
  if (info_.capacity.block_size == 0)
    return g;
  g.block_size = info_.capacity.block_size;
  g.block_count = info_.capacity.blocks;
  g.max_transfer_blocks = max_transfer_bytes / g.block_size;
  g.buffer_alignment = 64;
  g.queue_depth = 1;
  g.read_only = info_.write_protected;
  return g;
}

template <host_controller H, io::timer_service T>
std::optional<io::error> disk<H, T>::refusal() noexcept {
  if (busy_) {
    ++stats_.refused_busy;
    return io::error::no_buffer_space;
  }
  if (!ready_)
    return attached() ? io::error::not_connected : io::error::closed;
  return std::nullopt;
}

template <host_controller H, io::timer_service T>
task<io::completion<std::size_t>> disk<H, T>::read(std::uint64_t lba, std::uint32_t count,
                                                   vtr::lease buffer, io::cancel_token stop) {
  if (stop.requested())
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(buffer)};
  if (const auto no = refusal())
    co_return io::block_failed(*no, std::move(buffer));
  const auto bytes = io::check_block_read(geometry(), lba, count, buffer);
  if (!bytes)
    co_return io::block_failed(bytes.error(), std::move(buffer));
  const std::uint32_t before = buffer.size();
  const running now(*this);
  const auto moved = co_await run({.command = scsi::transfer(false, lba, count),
                                   .bytes = *bytes,
                                   .data = &buffer,
                                   .limit = data_limit},
                                  stop);
  if (!moved || *moved != *bytes) { // a unit that said passed and sent less has failed too
    if (buffer.size() > before)
      buffer.trim_back(buffer.size() - before);
    const auto code = moved ? io::error::io_failure : detail::transport_error(moved.error());
    co_return io::block_failed(code, std::move(buffer));
  }
  stats_.blocks_read += count;
  co_return io::completion<std::size_t>{*bytes, std::move(buffer)};
}

template <host_controller H, io::timer_service T>
task<io::completion<std::size_t>> disk<H, T>::write(std::uint64_t lba, vtr::lease data,
                                                    io::cancel_token stop, io::block_write how) {
  if (stop.requested())
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(data)};
  if (const auto no = refusal())
    co_return io::block_failed(*no, std::move(data));
  const auto count = io::check_block_write(geometry(), lba, data);
  if (!count)
    co_return io::block_failed(count.error(), std::move(data));
  const std::uint32_t bytes = data.size();
  const running now(*this);
  const auto moved = co_await run({.command = scsi::transfer(true, lba, *count),
                                   .dir = direction::out,
                                   .bytes = bytes,
                                   .data = &data,
                                   .limit = data_limit},
                                  stop);
  io::result<void> r{};
  if (!moved)
    r = std::unexpected(detail::transport_error(moved.error()));
  else if (*moved != bytes)
    r = std::unexpected(io::error::io_failure);
  if (r) {
    stats_.blocks_written += *count;
    if (cache_ == cached::nothing)
      cache_ = cached::writes;
  }
  if (r && how == io::block_write::fua)
    r = co_await sync(stop);
  if (!r)
    co_return io::block_failed(r.error(), std::move(data));
  co_return io::completion<std::size_t>{std::size_t{bytes}, std::move(data)};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> disk<H, T>::sync(io::cancel_token stop) {
  const auto r = co_await run({.command = scsi::synchronize_cache(), .limit = data_limit}, stop);
  const bool no_cache = !r && r.error() == io::error::unsupported;
  if (!r && r.error() == io::error::canceled)
    co_return std::unexpected(r.error()); // a loss is still to be told
  const bool lost = cache_ == cached::lost;
  if (r || no_cache || lost)
    cache_ = cached::nothing;
  if (!r && !no_cache)
    co_return std::unexpected(r.error());
  stats_.sync_refused += no_cache;
  if (!lost || no_cache)
    co_return io::result<void>{};
  ++stats_.writes_lost;
  co_return std::unexpected(io::error::io_failure);
}

template <host_controller H, io::timer_service T>
task<io::outcome<void>> disk<H, T>::empty_cache(io::cancel_token stop) {
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  if (const auto no = refusal()) {
    if (!busy_ && cache_ == cached::lost) // this failure tells it
      cache_ = cached::nothing;
    co_return io::block_failed(*no);
  }
  const running now(*this);
  const auto r = co_await sync(stop);
  if (!r)
    co_return io::block_failed(r.error());
  co_return io::outcome<void>{};
}

} // namespace vtr::usb::msc
