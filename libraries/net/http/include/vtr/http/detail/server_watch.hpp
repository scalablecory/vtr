// The watch of a connection's peer while a handler runs (http::connection's peer_watch): a read
// behind the request, which finds that the client has gone, and which may then be the next
// request's. Part of server.hpp, which includes it after the class; included first, it includes
// server.hpp.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::watch_peer(peer_watch& w) {
  struct reading_guard {
    bool& reading;
    ~reading_guard() { reading = false; }
  } guard{w.reading};
  peer_loss loss = peer_loss::none;
  for (;;) {
    if (w.quit.requested() || w.in->tailroom() == 0)
      break;
    if (w.reader == nullptr && w.in->size() > w.consumed)
      break; // a pipelined request is already buffered, not a drop
    const body_buffered before =
        w.reader != nullptr ? w.reader->buffered_state() : body_buffered::complete;
    if (w.reader != nullptr && before == body_buffered::more)
      break; // a pipelined request is already buffered, not a drop
    try {
      // A lease of the spare room alone: a failed read leaves `in`, and any body borrowed from
      // it, intact.
      auto c = co_await s_->read(room_->lend(), w.quit.token());
      const std::size_t got = c.buffer.size();
      if (got != 0)
        w.in->commit(got);
      if (!c.status) {
        if (c.status.error() != io::error::canceled)
          loss = peer_loss::failed;
        break;
      }
      if (*c.status == 0) {
        loss = peer_loss::eof;
        break;
      }
      if (got == 0)
        break; // no bytes to add: a stream that broke its contract
      if (w.reader == nullptr || before != body_buffered::incomplete)
        break; // a request without a body, or a complete one: the data is pipelined
    } catch (const vtr::failure&) { // a converted stream's failed read
      loss = peer_loss::failed;
      break;
    }
  }
  if (loss != peer_loss::none) {
    w.lost = loss;
    if (w.dropped != nullptr) // else the handler has ended
      w.dropped->request_cancel();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::take_read(vtr::lease& in, bool stopped) noexcept
    -> read_result
  requires(watches_peer)
{
  peer_watch& w = watch_.peer;
  VTR_ASSERT(w.in == &in && w.task.done() && in.size() >= w.consumed);
  w.task = {};
  w.quit.reset();
  const std::size_t came = in.size() - w.consumed;
  if (came != 0)
    std::memmove(in.bytes().data(), in.bytes().data() + w.consumed, came);
  in.trim_back(static_cast<std::uint32_t>(w.consumed));
  if (came != 0)
    return read_result::data;
  if (w.lost == peer_loss::none)
    return stopped ? read_result::failed : read_result::timeout;
  return w.lost == peer_loss::eof ? read_result::eof : read_result::failed;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::watch_request(vtr::lease& in,
                                                                io::cancel_source& dropped,
                                                                std::size_t consumed,
                                                                body_reader* reader) noexcept
    -> peer_watch& {
  peer_watch& w = watch_.peer;
  VTR_ASSERT(!w.task.valid());
  w.in = &in;
  w.dropped = &dropped;
  w.reader = reader;
  w.consumed = consumed;
  w.lost = peer_loss::none;
  w.reading = false;
  w.start_on_read = false;
  if constexpr (requires { reader->watch_ = &w; })
    if (reader != nullptr)
      reader->watch_ = &w;
  return w;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::start_peer_watch(peer_watch& w) {
  if (w.task.valid() || w.lost != peer_loss::none || w.in == nullptr || w.dropped == nullptr ||
      w.in->tailroom() == 0 || room_->lent()) // (see read_more)
    return;
  w.quit.reset();
  room_->reserve();
  w.task = watch_peer(w);
  w.reading = true;
  w.task.handle().resume(); // runs to its read
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::resume_watch(peer_watch* w) {
  if (w != nullptr && w->start_on_read)
    start_peer_watch(*w);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::pause_watch(peer_watch& w) {
  if (!w.task.valid())
    co_return;
  w.quit.request_cancel();
  // A handler may give up the read that waits here; the watch then ends for nobody.
  const struct given_up {
    vtr::task<void>& watch;
    ~given_up() {
      if (watch.valid() && !watch.done())
        watch.handle().promise().continuation = std::noop_coroutine();
    }
  } guard{w.task};
  co_await finished{w.task};
  w.task = {};
  w.quit.reset();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::start_watch(vtr::lease& in, body_reader& body) {
  watch_.stop.emplace(stop_);
  peer_watch& w = watch_request(in, watch_.stop->source(), 0, &body);
  w.start_on_read = true;
  start_peer_watch(w);
}

} // namespace vtr::http
