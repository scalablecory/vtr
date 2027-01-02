// The bodies of server.hpp's functions: server_connection's loop (its streams' slots, the
// reads, the writes, the stop and the closing GOAWAY). What it does with each event is in
// server_dispatch.hpp, the answers in server_answer.hpp, and serve() in server_serve.hpp.
// Their declarations and contracts are in `../server.hpp`, which includes this file at its
// end; included first, it includes server.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
server_connection<Stream, Timers, Handler, Storage>::server_connection(
    Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
    Handler& handler, const server_config& cfg, server_stats& stats,
    alloc::arena_memory& memory) noexcept
    : s_(&stream), t_(&timers), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&handler),
      cfg_(&cfg), stats_(&stats), pcfg_(cfg.protocol), head_left_(cfg.head_timeout), ctx_(memory) {
  pcfg_.side = role::server;
  if constexpr (tells_streams)
    written_.memory = &memory;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::slots::take(std::uint32_t id) noexcept
    -> stream_ctx* {
  while (used != 0 && begin()[used - 1].id == 0)
    --used; // the empty ones at the end leave the range
  const std::size_t place = ids.first_free(begin(), used);
  if (place == used) {
    if (used == count)
      return nullptr;
    ++used;
  }
  stream_ctx& free = begin()[place];
  free.clear();
  ids.take(begin(), free, id);
  return &free;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::new_ctx(std::uint32_t id) noexcept
    -> stream_ctx* {
  // Those of reset streams whose handlers still run are among the slots that are taken.
  return ctx_.ids.taken() >= c_->stream_limit() ? nullptr : ctx_.take(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::make_one(stream_ctx& c) noexcept {
  try {
    c.object.emplace(*h_);
    return true;
  } catch (...) {
    ++stats_->handler_failures;
    return false;
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::release(std::uint32_t id) noexcept {
  if (stream_ctx* c = ctx(id)) {
    ctx_.free(*c);
    if constexpr (tells_streams)
      stream_done(id);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stream_started(
    std::uint32_t id) noexcept {
  if constexpr (requires { h_->stream_started(id); })
    h_->stream_started(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stream_done(std::uint32_t id) noexcept {
  static_assert(noexcept(h_->response_written(id)), "response_written is noexcept");
  if (out_.size() == 0) { // nothing unflushed: what it wrote is with the stream already
    h_->response_written(id);
    return;
  }
  written_streams& held = written_;
  if (!held.make_room()) { // the memory refused: this one is told a flush early
    h_->response_written(id);
    return;
  }
  held.ids[held.count++] = id;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::written_streams::make_room() noexcept {
  if (count < room)
    return true;
  const std::uint32_t grown = room == 0 ? 8 : room * 2;
  constexpr std::size_t align = alignof(std::uint32_t);
  void* at = memory->take(memory->ctx, grown * sizeof(std::uint32_t), align);
  if (at == nullptr)
    return false;
  auto* table = static_cast<std::uint32_t*>(at);
  for (std::uint32_t i = 0; i < count; ++i)
    table[i] = ids[i];
  if (ids != nullptr)
    memory->give(memory->ctx, ids, room * sizeof(std::uint32_t), align);
  ids = table;
  room = grown;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::told_written() noexcept {
  written_streams& held = written_;
  for (std::uint32_t i = 0; i < held.count; ++i)
    h_->response_written(held.ids[i]);
  held.count = 0;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::needs_room(const event& ev) noexcept {
  // Any may be answered: a handler's head at its END_STREAM, a 413, 431 or 503 before it.
  return ev.kind == event_kind::headers || ev.kind == event_kind::data;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::may_begin() noexcept {
  ++stats_->connections;
  if (!cfg_->valid() || !http::handler_fields_ok(*h_)) {
    ++stats_->invalid_config;
    s_->close();
    return false;
  }
  // Its two buffers. A dry pool is out of memory, answered at once (decision 0124): the
  // connection closes (counted in no_buffer) without waiting for a buffer to come back.
  in_ = conn_pool_->try_acquire();
  out_ = conn_pool_->try_acquire();
  if (in_.empty() || out_.empty() || in_.capacity() < connection::min_full_input ||
      out_.capacity() < response_room + 64) {
    ++stats_->no_buffer;
    s_->close();
    return false;
  }
  note_buffers();
  if constexpr (pulled) {
    // A pulled body holds at most body_buffers buffers: the stream window it is given.
    const std::uint64_t room = std::uint64_t{body_buffers} * in_.capacity();
    if (room < pcfg_.initial_window_size)
      pcfg_.initial_window_size = static_cast<std::uint32_t>(room);
  }
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
template <bool Apart>
vtr::task<void>
server_connection<Stream, Timers, Handler, Storage>::serve_until(io::cancel_token stop) {
  if (!may_begin())
    co_return;
  connection c(pcfg_, storage_.view(), stats_->protocol);
  c_ = &c;
  if constexpr (tasked && !Apart)
    wake_.stop = stop;
  // `refused`: a frame that the loop needs, at any turn; the way out goes past the handlers' end,
  // who point in here. `broken`: a send failed, perhaps inside a frame, so nothing may follow.
  bool stopping = false, goaway = true, refused = false, broken = false;
  try {
    for (;;) {
      // Every complete frame already received, and a frame longer than in_ in pieces once in_
      // is full (read_more moved its start to the front). Nothing while DATA is parked.
      [[maybe_unused]] bool no_room = false; // the next frame opens a stream, and waits for a slot
      for (bool next = !still_parked(); next;) {
        if constexpr (tasked)
          if (wake_.outlived) [[unlikely]]
            (void)hold_for_room();
        const bool full = in_.headroom() == 0 && in_.tailroom() == 0;
        const receive_result r = c.receive(in_.bytes(), full);
        if (head_left_ != cfg_->head_timeout && r.consumed != 0 && !c.amid_head()) [[unlikely]]
          head_left_ = cfg_->head_timeout; // whole; the next one has its own time
        if constexpr (tasked)
          no_room = r.stream_held;
        if (r.ev.kind == event_kind::none) {
          // Nothing complete, or owed answers at a bound (control_due): those are written and
          // flushed below, and the loop then reads on from in_.
          in_.trim_front(static_cast<std::uint32_t>(r.consumed));
          break;
        }
        // A handler's response head is written as soon as it returns (its fields are
        // borrowed until then): make room first. DATA borrowed from in_ stays valid.
        if (needs_room(r.ev) && out_.tailroom() < response_room + 64 && !co_await flush(io::more)) {
          broken = true;
          break;
        }
        next = on_event(r.ev); // false: DATA parked, nothing more until it is stored
        in_.trim_front(static_cast<std::uint32_t>(r.consumed));
        if (c.failed())
          break;
      }
      if (broken)
        break;
      if (next_request_until_ != time::instant{}) [[unlikely]]
        expire_requests(); // the deadlines passed, if any
      // At each turn: a handler may be who requests it, and one that always writes fills each.
      if (stop.requested() && !c.failed()) [[unlikely]] {
        if (!std::exchange(stopping, true))
          c.shutdown(); // GOAWAY of 2^31-1 and a PING; at its ACK the final one; open ones finish
        if (cfg_->cut.requested())
          break;
        if constexpr (streamed)
          stop_streams();
      }
      if constexpr (tasked) {
        wake_.woken = false;
        if constexpr (streamed)
          take_posts(); // what does not fit waits for the flush below
        answer_ended();
      }
      fill_output();
      if (must_write()) { // before every other wait: what is owed can't be forgotten
        const bool again = another_round();
        if (!again || out_.size() >= passed_on)
          broken = !co_await flush(again || left_ ? io::more : io::write);
        if (broken)
          break;
        if constexpr (takes_rounds)
          if (again)
            co_await t_->yield();
        continue; // windows or room may allow more now
      }
      if constexpr (tasked)
        if (wake_.woken)
          continue; // a handler ended, posted or read while the loop was writing
      if (c.failed()) {
        goaway = false; // already written
        break;
      }
      if (stop.requested() && !stopping)
        continue; // requested while the loop was writing
      if (c.going_away() && c.active_streams() == 0) {
        goaway = false;
        break;
      }
      if constexpr (tasked)
        if (no_room) [[unlikely]] {
          if (hold_for_room()) // else a handler's end was answered for above
            co_await wait_room();
          continue;
        }
      if (c.peer_going_away() && c.active_streams() == 0)
        break; // the client opens no more streams: our GOAWAY, then close
      if constexpr (pulled) {
        if (parked_.stream != 0) { // no read until the parked DATA is stored or dropped
          // At `ending` the body goes on arriving; the wait's end sees it (accept_backoff).
          co_await wait_parked(Apart ? wake_.stop : stop);
          continue;
        }
      }

      // What is still to send waits for window: its deadline starts.
      if (cfg_->window_timeout != time::duration{} || stopping) [[unlikely]]
        arm_windows(cfg_->window_timeout != time::duration{} ? cfg_->window_timeout
                                                             : cfg_->write_timeout);

      out_.reset(); // nothing to write: the buffer goes back to the pool while the read waits
      const read_result rr = co_await read_more(stop, stopping);
      // Data, or a request's deadline (request_timeout) passed: the loop goes on.
      if (rr == read_result::data || (rr == read_result::timeout && requests_due())) {
        if (take_output())
          continue;
        goaway = false; // nothing to write it with
        break;
      }
      if (rr == read_result::timeout && !(stopping && c.active_streams() == 0))
        ++stats_->timeouts; // not the bounded wait for a stopping server's PING ACK
      goaway = rr != read_result::eof && rr != read_result::failed;
      break;
    }
  } catch (const vtr::out_of_space&) {
    refused = true;
  } catch (const std::bad_alloc&) {
    refused = true;
  }
  if constexpr (tasked) {
    wake_.reading = nullptr; // a read that was refused its frame left its own
    stop_handlers();         // their responses have nowhere to go
  }
  if (!refused) {
    try {
      co_await finish(goaway && !c.failed(), !broken);
    } catch (const vtr::out_of_space&) {
      refused = true;
    } catch (const std::bad_alloc&) {
      refused = true;
    }
  }
  if (refused) [[unlikely]]
    s_->close(); // at once: from here on nothing needs a frame
  if constexpr (tasked) {
    while (wake_.running != 0)
      co_await handlers_done{this};
  }
  clear_slots();
  c_ = nullptr;
  if (refused) [[unlikely]]
    raise<vtr::out_of_space>(errc::no_buffer_space); // for the caller to count
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::clear_slots() noexcept {
  for (auto& x : ctx_) {
    if constexpr (tasked)
      if (x.run.task)
        x.run.task.destroy(); // ended: its frame holds the response, the arena outlives it
    ctx_.free(x);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::take_output() noexcept {
  out_ = conn_pool_->try_acquire();
  if (out_.empty()) {
    ++stats_->no_buffer;
    return false;
  }
  note_buffers();
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::amid_head() const noexcept {
  // What in_ holds is the start of a frame, whose type is its fourth octet (RFC 9113 4.1).
  const std::span<const std::byte> begun = in_.bytes();
  return c_->amid_head() ||
         (!begun.empty() &&
          (begun.size() < 4 || begun[3] != static_cast<std::byte>(frame_type::data)));
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage>::flush(io::write_level level,
                                                                           bool ends) {
  if (!ends && !must_write())
    co_return true;
  std::uint32_t left = out_.size();
  left_ = false;
  if (left == 0 && !ends)
    level = io::write; // no bytes of its own: it is for those that went before
  if constexpr (streamed) {
    told_.below = told_slots::place::kept;
    if (level != io::more) { // before the write: a flush during it hurries the next one
      if (std::exchange(told_.wire, false)) {
        level = io::flush;
        told_.below = told_slots::place::flushing;
      }
      told_.gathers = told_.hurry = false;
      told_.rounds = 0;
    }
  }
  io::linked_cancel_source src(cfg_->cut);
  typename Timers::deadline dl(*t_, src.source(), t_->now() + cfg_->write_timeout);
  bool sent = true;
  do { // io::write_all writes nothing for no bytes
    const io::write_mode mode = ends ? level | io::end : io::write_mode(level);
    auto c = co_await s_->write(std::move(out_), src.token(), mode);
    out_ = std::move(c.buffer);
    sent = c.status && (left == 0 || *c.status != 0);
    if (!sent)
      break;
    left -= static_cast<std::uint32_t>(*c.status);
    out_.trim_front(static_cast<std::uint32_t>(*c.status));
  } while (left != 0);
  out_.clear();
  owes_ = sent && level == io::more;
  if constexpr (streamed)
    if (sent && level == io::flush) {
      told_.below = told_slots::place::on_the_wire;
      wire_wait::call(told_);
    }
  if constexpr (tells_streams) {
    if (sent)
      told_written();
    else
      written_.count = 0; // the connection ends: nothing more is sent
  }
  co_return sent;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::read_more(io::cancel_token stop,
                                                                    bool stopping)
    -> vtr::task<read_result> {
  // The unread bytes move to the front, so a whole frame always fits.
  if (in_.size() == 0) {
    in_.clear();
  } else if (in_.headroom() > 0) {
    const std::uint32_t n = in_.size();
    std::memmove(in_.storage(), in_.bytes().data(), n);
    in_.set_region(0, n);
  }
  const bool timed = cfg_->head_timeout != time::duration{} && amid_head();
  if (!timed)
    head_left_ = cfg_->head_timeout;
  else if (head_left_ <= time::duration{})
    co_return read_result::timeout; // the last read brought nothing, and used up the time
  // Once stopping, `stop` no longer cancels reads (it already has been requested), but the cut
  // does.
  io::linked_cancel_source src(stopping ? cfg_->cut : stop);
  // Stopping with no stream open, only the PING's ACK after the first GOAWAY is due (RFC
  // 9113 6.8): linger at most, then the final GOAWAY goes without it.
  const time::duration quiet = stopping ? cfg_->linger : cfg_->idle_timeout;
  const time::duration limit = c_->active_streams() == 0 ? quiet : cfg_->read_timeout;
  // No deadline while an awaited handler runs: the peer waits for its answer. A request's
  // deadline (request_timeout) and a head's (head_timeout) bound the read in any case.
  std::optional<typename Timers::deadline> dl;
  bool handlers_running = false;
  if constexpr (tasked) {
    handlers_running = wake_.running != 0;
    wake_.reading = &src.source(); // a handler's end, read or post cancels the read (wake)
  }
  time::instant until = next_request_until_;
  const time::instant begun = timed ? t_->now() : time::instant{};
  if (timed && (until == time::instant{} || begun + head_left_ < until))
    until = begun + head_left_;
  if (!handlers_running) {
    const time::instant idle = t_->now() + limit;
    if (until == time::instant{} || idle < until)
      until = idle;
  }
  if (until != time::instant{})
    dl.emplace(*t_, src.source(), until);
  auto r = co_await s_->read(std::move(in_), src.token());
  if constexpr (tasked)
    wake_.reading = nullptr;
  in_ = std::move(r.buffer);
  bool looks_again = false;
  if (timed) {
    // When the time is used up, more may be there already, for this program may have been busy
    // elsewhere: what is there is read, until a read of a millisecond brings nothing.
    constexpr time::duration last_look = time::milliseconds(1);
    const bool last = head_left_ <= last_look;
    looks_again = !last && until == begun + head_left_;
    head_left_ = head_left_ - (t_->now() - begun);
    if (r.status || !last)
      head_left_ = std::max(head_left_, last_look);
  }
  if (!r.status) {
    if (r.status.error() == io::error::canceled) {
      if (looks_again)
        co_return read_result::data;
      if constexpr (tasked)
        if (wake_.woken)
          co_return read_result::data; // woken by a handler's end: answer it
      const bool ends = stop.requested() && (!stopping || cfg_->cut.requested());
      co_return ends ? read_result::data : read_result::timeout; // the loop sees to it
    }
    co_return read_result::failed;
  }
  co_return *r.status == 0 ? read_result::eof : read_result::data;
}

// GOAWAY (when the connection is still sound and has not sent one), then a graceful close:
// shut down writing once the stream has sent all that it holds (TLS keeps a part of the last
// answers until TCP takes it, and its close drops that; write_timeout at most), drain input
// briefly, close. Without `writes`, nothing more is sent.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<void> server_connection<Stream, Timers, Handler, Storage>::finish(bool goaway,
                                                                            bool writes) {
  for (int i = 0; goaway && i < 2 && !c_->going_away(); ++i)
    c_->shutdown(); // closing now: the final GOAWAY at once, not the first of a server's two
  if (out_.empty())
    out_ = conn_pool_->try_acquire(); // given back while it read; without one, no GOAWAY
  bool ended = false;
  if (writes) {
    if (!out_.empty())
      out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
    ended = co_await flush(io::flush, true);
  }
  if ((ended || s_->shutdown_write()) && !in_.empty()) {
    io::linked_cancel_source src(cfg_->cut);
    typename Timers::deadline dl(*t_, src.source(), t_->now() + cfg_->linger);
    while (!src.token().requested()) {
      in_.clear();
      auto r = co_await s_->read(std::move(in_), src.token());
      in_ = std::move(r.buffer);
      if (!r.status || *r.status == 0 || in_.empty())
        break;
    }
  }
  s_->close();
}

} // namespace vtr::http2
