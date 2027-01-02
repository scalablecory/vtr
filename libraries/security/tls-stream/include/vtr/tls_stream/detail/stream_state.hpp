// The bodies of tls::stream_state (vtr/tls_stream/stream.hpp, whose file comment is the
// contract): the operations, each keeping its failures as codes until its awaiter raises
// them; record input (advance, fill_input); and the pump, the one sender.
#pragma once

namespace vtr::tls {

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::raise_failure(io::error code) const -> void {
  if (alert_ && code == to_errc(*alert_))
    raise_alert(*alert_);
  io::raise_failure(code);
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::handshake(io::cancel_token token) -> handshake_type {
  return handshake_type(*this, run_handshake(token), token);
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::write(vtr::lease buffer, io::cancel_token token,
                                                    io::write_mode mode) -> op_type {
  return op_type(*this, run_write(std::move(buffer), token, mode), token);
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::run_handshake(io::cancel_token token)
    -> vtr::task<io::outcome<void>> {
  if (handshake_done_ || started_)
    co_return std::unexpected(io::error::invalid_argument);
  started_ = true;
  if constexpr (requires(Conn& c, std::span<std::byte> o) {
                  { c.start(o) } -> std::same_as<result<std::size_t>>;
                }) {
    auto n = conn_->start(q_.subspan(q_len_));
    if (!n) {
      alert_ = n.error();
      co_return std::unexpected(to_errc(n.error()));
    }
    queued(*n);
    ensure_pump();
  }
  while (!conn_->connected()) {
    if (in_error_) // lose_output(): the peer waits for what was never sent
      co_return std::unexpected(*in_error_);
    switch (advance()) {
    case next::progressed:
    case next::data:
      continue;
    case next::need_room:
      if (!token.requested())
        co_await wait_for_pump(token, reader_wait_);
      if (token.requested())
        co_return std::unexpected(io::error::canceled);
      continue;
    case next::need_input:
      if constexpr (receives) {
        const io::outcome<detail::below> r = co_await wait_below(token);
        if (!r || *r == detail::below::canceled)
          co_return std::unexpected(r ? io::error::canceled : r.error());
        if (*r == detail::below::nothing_more)
          in_error_ = io::error::connection_reset;
      } else {
        if (auto r = co_await fill_input(token); !r)
          co_return std::unexpected(r.error());
      }
      continue;
    case next::closed:
      co_return std::unexpected(io::error::connection_reset);
    case next::failed:
      // The alert goes out before the caller closes; a cancellation meanwhile cancels
      // the transport write (the pump then stops).
      while (pump_running_)
        co_await wait_for_pump(token, drain_wait_);
      co_return std::unexpected(*in_error_);
    }
  }
  handshake_done_ = true;
  co_return io::outcome<void>{};
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::quiesce() -> vtr::task<void> {
  while (pump_running_) {
    detail::slot_wait w{&drain_wait_};
    co_await w;
  }
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::run_read(vtr::lease buffer, io::cancel_token token)
    -> vtr::task<io::completion<std::size_t>> {
  using done = io::completion<std::size_t>;
  if (closed_)
    co_return done{std::unexpected(io::error::closed), std::move(buffer)};
  if (!handshake_done_)
    co_return done{std::unexpected(io::error::not_connected), std::move(buffer)};
  if (buffer.tailroom() == 0)
    co_return done{std::unexpected(io::error::invalid_argument), std::move(buffer)};
  for (;;) {
    if (pend_len_ != 0) {
      const auto n =
          static_cast<std::uint32_t>(std::min<std::size_t>(pend_len_, buffer.tailroom()));
      std::memcpy(buffer.append(n).data(), in_.data() + pend_off_, n);
      pend_off_ += n;
      pend_len_ -= n;
      if (pend_len_ == 0)
        drop_input(std::exchange(held_, 0));
      co_return done{n, std::move(buffer)};
    }
    if (peer_closed_)
      co_return done{std::size_t{0}, std::move(buffer)};
    if (in_error_)
      co_return done{std::unexpected(*in_error_), std::move(buffer)};
    const next found = advance();
    if (found != next::need_input && found != next::need_room)
      continue; // handled at the top
    // While it waits for room in `out`, it reads on, where that is possible (fill_input).
    const bool for_room = found == next::need_room;
    const bool nothing_to_read = in_ended_ || in_failed_ || reading_ || in_len_ == in_.size();
    if (for_room && (nothing_to_read || token.requested())) {
      if (!token.requested())
        co_await wait_for_pump(token, reader_wait_);
      if (token.requested())
        co_return done{std::unexpected(io::error::canceled), std::move(buffer)};
      continue;
    }
    if (auto r = co_await fill_input(token, for_room); !r) {
      if (in_error_)
        continue; // the stream's own end (truncation)
      co_return done{std::unexpected(r.error()), std::move(buffer)};
    }
  }
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
bool stream_state<Conn, Inner, Frames, Hook>::is_over(std::size_t beyond,
                                                      const io::cancel_token& stop,
                                                      io::outcome<io::arrival>& said) noexcept {
  for (;;) {
    if (const auto why = usable()) {
      said = std::unexpected(*why);
      return true;
    }
    if (received_.text().size() > beyond) {
      said = io::arrival::data;
      return true;
    }
    if (peer_closed_) {
      said = io::arrival::ended;
      return true;
    }
    if (in_error_) {
      said = std::unexpected(*in_error_);
      return true;
    }
    if (beyond >= most_unread) {
      said = io::arrival::full;
      return true;
    }
    const next found = advance();
    if (found != next::need_input && found != next::need_room)
      continue; // handled at the top
    received_.for_room = found == next::need_room;
    if (!stop.requested())
      return false;
    said = io::arrival::canceled;
    return true;
  }
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::run_wait(std::size_t beyond, io::cancel_token stop,
                                                       io::outcome<io::arrival>& said)
    -> vtr::task<void> {
  bool nothing_below = false; // that a wait for room could look at
  do {
    // While it waits for room in `out`, it waits for the transport too, where that is possible:
    // a cancellation can end this, and the output goes on.
    const bool for_room = received_.for_room;
    if (for_room && nothing_below) {
      co_await wait_for_pump(stop, reader_wait_);
      nothing_below = false;
      continue;
    }
    const io::outcome<detail::below> r = co_await wait_below(stop, for_room);
    nothing_below = !r || *r == detail::below::nothing_more;
    if (for_room || closed_)
      continue;
    if (!r) {
      said = std::unexpected(r.error());
      co_return;
    }
    if (nothing_below) {
      in_error_ = io::error::connection_reset; // no close_notify: truncated (6.1)
      if (!received_.record().empty())
        received_.dropped(); // its rest never comes
    }
  } while (!is_over(beyond, stop, said));
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::run_write(vtr::lease buffer, io::cancel_token token,
                                                        io::write_mode mode)
    -> vtr::task<io::completion<std::size_t>> {
  using done_type = io::completion<std::size_t>;
  if (closed_ || write_shut_)
    co_return done_type{std::unexpected(io::error::closed), std::move(buffer)};
  if (!handshake_done_)
    co_return done_type{std::unexpected(io::error::not_connected), std::move(buffer)};
  if (out_error_)
    co_return done_type{std::unexpected(*out_error_), std::move(buffer)};
  if (token.requested()) // before it began: nothing is taken, and the output goes on
    co_return done_type{std::unexpected(io::error::canceled), std::move(buffer)};
  const auto data = buffer.bytes();
  const bool more = mode.level() == io::more && !mode.ends();
  std::size_t done = 0;
  for (;;) {
    const std::size_t k = std::min(data.size() - done, plain_.size() - plain_len_);
    if (k != 0) // a flush of no bytes may come with a lease without memory
      std::memcpy(plain_.data() + plain_len_, data.data() + done, k);
    plain_len_ += k;
    done += k;
    if (k != 0 || data.empty()) { // canceled before it took a byte, it changes nothing
      promised_ = more ? promised_ + k : 0;
      more_follows_ = more;
    }
    if (done == data.size())
      break;
    ensure_pump(); // `plain` is full: wait for the pump to seal it
    if (out_error_ || token.requested())
      break;
    if (pump_running_)
      co_await wait_for_pump(token, writer_wait_);
    if (out_error_ || token.requested())
      break;
  }
  if (out_error_)
    co_return done_type{std::unexpected(*out_error_), std::move(buffer)};
  if (done < data.size()) // canceled while waiting for room
    co_return done ? done_type{done, std::move(buffer)}
                   : done_type{std::unexpected(io::error::canceled), std::move(buffer)};
  if (mode.level() == io::flush)
    flush_wanted_ = true;
  if (mode.ends())
    write_shut_ = shutdown_wanted_ = true;
  ensure_pump();
  if (mode.level() == io::flush || mode.ends()) {
    while (pump_running_ && !out_error_ && !token.requested())
      co_await wait_for_pump(token, writer_wait_);
    if (out_error_)
      co_return done_type{std::unexpected(*out_error_), std::move(buffer)};
    if (pump_running_) // canceled; the bytes are queued, the shutdown asked for
      co_return done_type{std::unexpected(io::error::canceled), std::move(buffer)};
  }
  co_return done_type{done, std::move(buffer)};
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::shutdown_write() -> void {
  if (closed_)
    raise_failure(io::error::closed);
  if (!handshake_done_)
    raise_failure(io::error::not_connected);
  if (out_error_)
    raise_failure(*out_error_);
  promised_ = 0;
  write_shut_ = shutdown_wanted_ = true;
  ensure_pump();
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::close() noexcept -> void {
  if (closed_)
    return;
  closed_ = true;
  if constexpr (receives) {
    received_.clear();
    io::drop_received(inner_); // or a reset takes our last alert along
  }
  inner_.close();
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
void stream_state<Conn, Inner, Frames, Hook>::abort() noexcept
  requires io::abortable_stream<Inner>
{
  if (closed_)
    return;
  closed_ = true;
  if constexpr (receives)
    received_.clear();
  inner_.abort();
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
bool stream_state<Conn, Inner, Frames, Hook>::update_key(bool ask_peer)
  requires requires(Conn& c, std::span<std::byte> o) { c.update_key(true, o); }
{
  if (closed_ || write_shut_)
    raise_failure(io::error::closed);
  if (!handshake_done_)
    raise_failure(io::error::not_connected);
  if (out_error_)
    raise_failure(*out_error_);
  if (q_.size() - q_len_ < 2 * reserve)
    return false;
  auto n = conn_->update_key(ask_peer, q_.subspan(q_len_, q_.size() - q_len_ - reserve));
  if (!n)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  queued(*n);
  ensure_pump();
  return true;
}

// The callback may not resume anything: the transport completes the canceled write from its
// poll. A token canceled already cancels it at once.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::pump_wait::await_suspend(
    std::coroutine_handle<> waiter) noexcept -> void {
  if (token.requested())
    state.pump_cancel_.request_cancel();
  else
    (void)token.register_callback(*this, [](io::cancel_registration* r) noexcept {
      static_cast<pump_wait*>(r)->state.pump_cancel_.request_cancel();
    });
  place.await_suspend(waiter);
}

// Processes what has come: at most one record.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::advance() noexcept -> next {
  // During the handshake a flight must fit `out` whole: wait for it to empty first.
  // After it, keep room for what a record may make us answer.
  if ((!handshake_done_ && q_len_ != 0) || q_.size() - q_len_ < reserve) {
    ensure_pump();
    if (pump_running_)
      return next::need_room;
    if (out_error_) {
      in_error_ = *out_error_;
      return next::failed;
    }
  }
  std::span<std::byte> in = in_.first(in_len_);
  if constexpr (receives) {
    if (!received_.gather(inner_))
      return next::need_input;
    if constexpr (rooms_hook<Hook>)
      if (in_.size() < max_record) // it rests, and a record is whole now
        wake();
    in = received_.record();
  }
  const step st = conn_->receive(in, q_.subspan(q_len_));
  if constexpr (rooms_hook<Hook>)
    if (conn_->mid_message())
      hook_.used_messages();
  if (st.written != 0) {
    queued(st.written);
    ensure_pump();
  }
  switch (st.what) {
  case event::data: {
    if constexpr (receives) {
      received_.opened(st.data);
      return next::data;
    }
    const auto at = static_cast<std::size_t>(st.data.data() - in_.data());
    VTR_ASSERT(at + st.data.size() <= in_len_); // opened in place
    pend_off_ = at;
    pend_len_ = st.data.size();
    held_ = st.consumed; // dropped once the data has been read
    return next::data;
  }
  case event::peer_closed:
    peer_closed_ = true;
    drop_input(st.consumed);
    return next::closed;
  case event::failed:
    alert_ = st.error;
    alert_from_peer_ = st.from_peer;
    in_error_ = to_errc(st.error);
    // Writes fail from now on; our alert (if written) still goes out after what was
    // queued before it, and then nothing more (6.2).
    if (!out_error_)
      out_error_ = *in_error_;
    drop_input(st.consumed);
    if (!st.from_peer && st.written != 0) {
      alert_pending_ = true;
      ensure_pump();
    }
    return next::failed;
  default:
    break;
  }
  drop_input(st.consumed);
  if (st.what == event::none && st.consumed == 0 && st.written == 0)
    return next::need_input;
  return next::progressed;
}

// A read that waits for room in `out` needs something that a cancellation can end: a token's
// callback can't resume it, and ending the pump's write would cut what was written. So it
// reads the transport, until there may be room (the pump cancels room_wait_), something came
// or `token` is canceled. What comes waits in `in`, and an end is told once that has been read.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::fill_input(io::cancel_token token, bool for_room)
    -> vtr::task<io::outcome<void>> {
  if (in_len_ == in_.size()) { // cannot happen: a record fits; the connection refuses more
    in_error_ = io::error::message_too_long;
    co_return std::unexpected(io::error::message_too_long);
  }
  if (reading_) { // a transport read was abandoned and may still write into `in`
    in_error_ = io::error::io_failure;
    co_return std::unexpected(io::error::io_failure);
  }
  if (!for_room && in_failed_)
    co_return std::unexpected(*std::exchange(in_failed_, std::nullopt));
  struct room_guard {
    std::optional<io::linked_cancel_source>& wait;
    ~room_guard() { wait.reset(); } // also when the read is abandoned
  } guard{room_wait_};
  if (for_room) {
    token = room_wait_.emplace(token).token();
  } else if constexpr (read_wait_hook<Hook>) { // decision 0244 amendment A4
    hook_.reading(read_wait_now());
  }
  if (!in_ended_) {
    reading_ = true;
    auto c = co_await transport_read(rest_of_in(), token);
    reading_ = false;
    if (!c.status) {
      if (!for_room)
        co_return std::unexpected(c.status.error());
      if (c.status.error() != io::error::canceled) // by whom, the caller sees
        in_failed_ = c.status.error();
      co_return io::outcome<void>{};
    }
    in_len_ += *c.status;
    in_ended_ = *c.status == 0;
    if constexpr (rooms_hook<Hook>) {
      if (in_.size() < max_record && !in_ended_) // it rests, and no read has `in` now
        wake();
      hook_.used_in(in_len_);
    }
  }
  if (in_ended_ && !for_room) {
    in_error_ = io::error::connection_reset; // no close_notify: truncated (6.1)
    co_return std::unexpected(io::error::connection_reset);
  }
  co_return io::outcome<void>{};
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::drop_input(std::size_t count) noexcept -> void {
  if constexpr (receives) {
    if (count != 0 || in_error_) // (a header that is refused is not consumed)
      received_.dropped();
    return;
  }
  if (count == 0)
    return;
  std::memmove(in_.data(), in_.data() + count, in_len_ - count);
  in_len_ -= count;
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
void stream_state<Conn, Inner, Frames, Hook>::rest() noexcept
  requires rooms_hook<Hook>
{
  if (!can_rest() || reading_ || in_.size() < max_record || !conn_->move_messages({}))
    return;
  const stream_buffers small = hook_.give_back();
  VTR_ASSERT(small.in.size() >= record_header_size && small.out.size() >= min_out &&
             !small.plain.empty() && small.owner == owner_);
  in_ = small.in;
  q_ = small.out;
  plain_ = small.plain;
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
void stream_state<Conn, Inner, Frames, Hook>::wake() noexcept
  requires rooms_hook<Hook>
{
  const stream_rooms large = hook_.take();
  std::memcpy(large.buffers.in.data(), in_.data(), in_len_);
  in_ = large.buffers.in;
  widen_output();
  (void)conn_->move_messages(large.messages); // (it holds no part of one, or it hadn't rested)
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
void stream_state<Conn, Inner, Frames, Hook>::widen_output() noexcept
  requires rooms_hook<Hook>
{
  if (in_.size() < max_record || q_.size() >= max_record || q_len_ != 0)
    return;
  const stream_buffers large = hook_.take().buffers;
  std::memcpy(large.plain.data(), plain_.data(), plain_len_);
  q_ = large.out;
  plain_ = large.plain;
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::read_wait_now() const noexcept -> read_wait {
  read_wait wait{.what = read_wait::on::next_record, .have = in_len_, .need = 0};
  if constexpr (receives) {
    wait.have = received_.record().size();
    wait.need = received_.record_needs();
  } else if (in_len_ >= record_header_size) // the record's length, in its header (RFC 8446 5.1)
    wait.need = record_header_size + ((std::to_integer<std::size_t>(in_[3]) << 8) |
                                      std::to_integer<std::size_t>(in_[4]));
  if (!conn_->connected())
    wait.what = read_wait::on::peer_flight;
  else if (wait.have != 0)
    wait.what = read_wait::on::record_rest;
  return wait;
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::transport_shutdown() noexcept -> void {
  try {
    inner_.shutdown_write();
  } catch (const vtr::failure&) { // NOLINT(bugprone-empty-catch): the file comment says why
  }
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::ensure_pump() noexcept -> void {
  if (pump_running_ || closed_)
    return;
  if (out_error_ && !alert_pending_)
    return;
  if (q_len_ == 0 && !sealing() && !owes_level() && !(shutdown_wanted_ && !transport_shut_))
    return;
  pump_running_ = true;
  bool started = false;
  try {
    started = vtr::start_detached(pump());
  } catch (const vtr::failure&) { // NOLINT(bugprone-empty-catch): its frame was refused
  }
  if (!started) [[unlikely]]
    lose_output();
}

// No memory for the pump: what is queued is never sent, so both directions end. Nobody waits
// for the pump, which did not run. The transport's output ends too: it may hold bytes that came
// with io::more, and the peer learns from the missing close_notify that its input was cut off.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::lose_output() noexcept -> void {
  pump_running_ = alert_pending_ = false;
  q_len_ = plain_len_ = promised_ = due_ = 0;
  if (!out_error_)
    out_error_ = io::error::no_space;
  if (!in_error_)
    in_error_ = out_error_;
  transport_shutdown();
}

// Seals held plaintext into `out` (leaving `reserve`), then close_notify when asked
// and everything before it is sealed.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::fill_queue() noexcept -> void {
  if (alert_pending_)
    return; // failed: only the alert already queued goes out
  if (sealing() && q_.size() - q_len_ > reserve) {
    const bool due = plain_len_ > promised_; // what waits for nothing is the first to go
    auto w =
        conn_->write(plain_.first(plain_len_), q_.subspan(q_len_, q_.size() - q_len_ - reserve));
    if (!w) {
      out_error_ = io::error::connection_aborted;
      return;
    }
    q_len_ += w->written;
    marks_out();
    if (due)
      due_ = q_len_;
    std::memmove(plain_.data(), plain_.data() + w->consumed, plain_len_ - w->consumed);
    plain_len_ -= w->consumed;
    promised_ = std::min(promised_, plain_len_);
    if constexpr (hooked)
      hook_.sealed(w->consumed, q_len_);
  }
  if (plain_len_ == 0 && shutdown_wanted_ && !close_queued_) {
    close_queued_ = true;
    if (auto n = conn_->close(q_.subspan(q_len_)))
      queued(*n);
  }
}

// io::more while the next record of the pump's has bytes that wait for nothing, for it then
// brings the level that these need. Else what the bytes ask for: a promise alone stays one.
template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::level_below() const noexcept -> io::write_mode {
  if (alert_pending_)
    return io::write;
  if (plain_len_ > promised_ || (shutdown_wanted_ && !close_queued_))
    return io::more;
  const io::write_level level = flush_wanted_ ? io::flush : io::write;
  if (shutdown_wanted_)
    return level | io::end;
  return flush_wanted_ || due_ != 0 || !more_follows_ ? level : io::more;
}

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
auto stream_state<Conn, Inner, Frames, Hook>::pump() -> vtr::task<void> {
  for (;;) {
    if (pump_cancel_.requested() && !out_error_)
      out_error_ = io::error::canceled;
    if (out_error_ && !alert_pending_)
      break;
    const std::size_t before = plain_len_;
    fill_queue();
    if (plain_len_ < before)
      detail::wake(writer_wait_); // room in `plain`
    if (out_error_ && !alert_pending_)
      break;
    if (q_len_ == 0 && !owes_level())
      break;
    const io::write_mode o = level_below();
    vtr::lease out = vtr::lease::borrow(q_.first(q_len_));
    out.set_region(0, static_cast<std::uint32_t>(q_len_));
    auto c = co_await transport_write(std::move(out), pump_cancel_.token(), o);
    if (!c.status) {
      if (!out_error_)
        out_error_ = c.status.error();
      alert_pending_ = false;
      break;
    }
    const std::size_t n = *c.status;
    std::memmove(q_.data(), q_.data() + n, q_len_ - n);
    q_len_ -= n;
    due_ -= std::min(due_, n);
    if constexpr (hooked) {
      if (n != 0)
        hook_.written(n);
    }
    if (o == io::more)
      transport_waits_ = true;
    if (q_len_ == 0) { // the mode took effect: the transport has the whole region
      if (o != io::more)
        transport_waits_ = false;
      if (o.level() == io::flush)
        flush_wanted_ = false;
      if (o.ends())
        transport_shut_ = true;
    }
    if (q_len_ == 0 && alert_pending_) {
      alert_pending_ = false; // the alert is out; nothing more is sent (6.2)
      break;
    }
    if constexpr (rooms_hook<Hook>)
      widen_output();
    if (room_wait_) // room in `out`
      room_wait_->source().request_cancel();
    detail::wake(reader_wait_);
    detail::wake(writer_wait_);
  }
  if (out_error_) {
    q_len_ = plain_len_ = promised_ = due_ = 0;
  } else if (shutdown_wanted_ && !transport_shut_) {
    // close_notify could not be made (the connection had closed its side already):
    // the transport's shutdown still follows.
    transport_shut_ = true;
    if (!closed_)
      transport_shutdown();
  }
  pump_running_ = false;
  if constexpr (rooms_hook<Hook>)
    widen_output();
  if (room_wait_)
    room_wait_->source().request_cancel();
  // Nothing of the state is touched after the first resume: a woken coroutine may end
  // the state's life (quiesce()).
  auto w = std::exchange(writer_wait_, {});
  auto r = std::exchange(reader_wait_, {});
  auto d = std::exchange(drain_wait_, {});
  if (w)
    w.resume();
  if (r)
    r.resume();
  if (d)
    d.resume();
}

} // namespace vtr::tls
