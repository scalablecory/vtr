#include <vtr/sim/devices.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/sim/detail/arrived.hpp>

namespace vtr::sim {

using vtr::time::duration;
using vtr::time::instant;

void io_backend::complete_now(io::op_id id, std::int64_t result, std::uint32_t flags) {
  if (auto h = table_.complete(id, result, flags))
    h.resume();
}

void io_backend::complete_later(io::op_id id, std::int64_t result, std::uint32_t flags) {
  w_->after(duration::zero(), [this, id, result, flags] { complete_now(id, result, flags); });
}

namespace {
void remove_id(std::deque<io::op_id>& q, io::op_id id) {
  auto it = std::find_if(q.begin(), q.end(), [&](io::op_id x) { return x.pack() == id.pack(); });
  if (it != q.end())
    q.erase(it);
}

// Has the operation in `s` wait in `q`, for a completion or list_waiting.
void wait_in(std::deque<io::op_id>& q, io_backend& b, io_backend::table_type::slot& s) {
  s.payload.since = b.w().now();
  q.push_back(b.table().id_of(s));
}

// endpoint::list_waits for an endpoint whose waiting operations are in `q`.
void list_waiting(const std::deque<io::op_id>& q, io_backend& b, const std::string& what,
                  std::string& out) {
  for (const io::op_id id : q)
    if (const auto* s = b.table().lookup(id))
      append_wait(out, what, s->payload.since);
}
} // namespace

// ---------------------------------------------------------------------------------------
// Streams

void cable::plug_in() {
  wanted_out_ = false;
  // An event, so that it comes after the deliveries of this moment that are held yet to be.
  w_->after(duration::zero(), [this] {
    while (!wanted_out_ && !held_.empty()) {
      const std::function<void()> next = std::move(held_.front());
      held_.pop_front();
      next();
    }
    out_ = wanted_out_;
  });
}

void cable::carry(std::function<void()> delivery) {
  if (out_)
    held_.push_back(std::move(delivery));
  else
    delivery();
}

namespace detail {
struct stream_end;
void serve_readers(stream_end& e);
void serve_writers(stream_end& e);
void end_writers(stream_end& e, io::error why);

// A write that waits for room in the pipe.
struct waiting_write {
  io::op_id id;
  std::vector<std::byte> data;
  std::size_t sent;    // of `data`: more than none only when it is sent whole
  io::write_mode mode; // for when all of it is sent
  bool whole;          // completes when all of it is sent, not when some is
};

struct stream_end final : endpoint {
  explicit stream_end(io_backend& backend) : b(&backend), rx(backend.received_counter()) {}
  io_backend* b;
  stream_end* peer = nullptr;
  stream_config cfg;
  arrived rx;
  std::deque<io::op_id> readers;
  // The one wait() that waits, and how many bytes are not enough for it.
  std::deque<io::op_id> waiter;
  std::size_t beyond = 0;
  bool eof = false;        // peer's FIN delivered
  bool reset = false;      // peer's reset delivered (stream::abort): reads after the data fail
  bool closed = false;     // closed locally
  bool write_shut = false; // shutdown_write called
  instant last_delivery{}; // keeps deliveries to the peer in order
  std::uint64_t tag = 0;
  stream_mode_counts modes;
  // With a cfg.capacity: the bytes written here that the peer is not known to have read, and
  // the writes that wait for room.
  std::size_t in_pipe = 0;
  std::deque<waiting_write> writers;
  // What io::more promised: the bytes written with it since the last write without it, the
  // time of the first, and whether a write since was asked to stop, or told that the peer has
  // gone: either ends the debt.
  std::size_t promised = 0;
  instant promised_since{};
  bool stopped = false;
  std::vector<std::byte> held; // with cfg.holds_more: those bytes, not yet sent (in in_pipe)

  void list_waits(std::string& out) const override {
    if (promised != 0)
      append_wait(out,
                  "what " + std::to_string(promised) + " bytes written with io::more promise" +
                      " on stream " + std::to_string(tag),
                  promised_since);
    list_waiting(readers, *b, "read on stream " + std::to_string(tag), out);
    list_waiting(waiter, *b, "wait on stream " + std::to_string(tag), out);
    for (const waiting_write& w : writers)
      if (const auto* s = b->table().lookup(w.id))
        append_wait(out, "write on stream " + std::to_string(tag), s->payload.since);
  }

  // Schedules the peer's EOF after everything already scheduled for it.
  void shut_write() {
    release();
    promised = 0;
    write_shut = true;
    end_writers(*this, io::error::closed);
    stream_end* p = peer;
    deliver([p] {
      p->eof = true;
      serve_readers(*p);
    });
  }

  // Runs `arrival` when what is sent now arrives at the peer.
  template <class F>
  void deliver(F arrival) {
    if (cable* const link = cfg.through; link != nullptr)
      b->w().at(delivery_time(),
                [link, arrival = std::move(arrival)] { link->carry(std::move(arrival)); });
    else
      b->w().at(delivery_time(), std::move(arrival));
  }

  // Takes the bytes of a write: sends them after what is held, or holds them too.
  void put(std::span<const std::byte> data, io::write_mode mode) {
    if (cfg.capacity != 0)
      in_pipe += data.size();
    const bool more_comes = mode.level() == io::more; // an end releases right after this
    if (more_comes && !data.empty()) {
      if (promised == 0)
        promised_since = b->w().now();
      promised += data.size();
      stopped = false;
    }
    if (more_comes && cfg.holds_more) {
      held.insert(held.end(), data.begin(), data.end());
      return;
    }
    release();
    send(data);
  }
  // Sends what is held.
  void release() {
    const std::vector<std::byte> now = std::exchange(held, {});
    send(now);
  }
  // Sends `data`, in pieces as cfg.max_chunk says.
  void send(std::span<const std::byte> data) {
    while (!data.empty()) {
      std::size_t chunk = data.size();
      if (cfg.max_chunk && chunk > cfg.max_chunk)
        chunk = 1 + b->w().random().below(cfg.max_chunk);
      std::vector<std::byte> bytes(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(chunk));
      deliver([to = peer, bytes = std::move(bytes)] {
        if (to->closed) {
          end_writers(*to->peer, io::error::connection_reset);
          return;
        }
        to->rx.append(bytes);
        to->b->w().trace("stream.deliver", to->tag, bytes.size());
        serve_readers(*to);
      });
      data = data.subspan(chunk);
    }
  }

  // `count` bytes left rx: tells the peer that the pipe has room again.
  void has_read(std::size_t count) {
    if (cfg.capacity != 0)
      deliver([to = peer, count] {
        to->in_pipe -= count;
        serve_writers(*to);
      });
  }

  // A write was accepted whole: what its mode asks for.
  void apply(io::write_mode mode) {
    if (mode.ends()) {
      ++modes.ended;
      shut_write(); // after the data: deliveries to the peer stay in order
      return;
    }
    if (mode.level() != io::more)
      promised = 0;
    switch (mode.level()) {
    case io::more:
      ++modes.more;
      break;
    case io::write:
      ++modes.write;
      break;
    case io::flush:
      ++modes.flush;
      break;
    }
  }

  instant delivery_time() {
    instant t = std::max(b->w().now() + cfg.latency, last_delivery);
    last_delivery = t;
    return t;
  }
};

void serve_readers(stream_end& e) {
  auto& table = e.b->table();
  while (!e.readers.empty() && (!e.rx.empty() || e.eof || e.reset || e.closed)) {
    io::op_id id = e.readers.front();
    e.readers.pop_front();
    auto* s = table.lookup(id);
    if (!s)
      continue;
    if (e.closed) {
      e.b->complete_now(id, encode(io::error::closed));
      continue;
    }
    if (e.rx.empty() && e.reset) {
      e.b->complete_now(id, encode(io::error::connection_reset));
      continue;
    }
    const std::size_t n = e.rx.read(s->buffer.spare());
    s->buffer.commit(static_cast<std::uint32_t>(n));
    e.b->w().trace("stream.read", e.tag, n);
    e.has_read(n);
    e.b->complete_now(id, static_cast<std::int64_t>(n));
  }
  if (!e.waiter.empty() && settled(&e, e.beyond)) {
    const io::op_id id = e.waiter.front();
    e.waiter.pop_front();
    e.b->complete_now(id, 0);
  }
}

bool settled(const stream_end* e, std::size_t beyond) noexcept {
  return e == nullptr || e->closed || e->rx.size() > beyond || e->eof || e->reset ||
         (e->cfg.capacity != 0 && e->cfg.capacity <= beyond);
}

io::arrival wait_says(stream_end* e, std::size_t beyond) {
  if (e == nullptr || e->closed)
    io::raise_failure(io::error::closed);
  if (!settled(e, beyond))
    return io::arrival::canceled;
  const bool enough = e->rx.size() > beyond;
  if (!enough && !e->eof && !e->reset)
    return io::arrival::full;
  if (e->rx.first().size() <= beyond)
    e->rx.join();
  if (enough)
    return io::arrival::data;
  if (e->reset) // the end that a closing peer sends after its reset is not one
    io::raise_failure(io::error::connection_reset);
  return io::arrival::ended;
}

std::span<const std::byte> first_arrived(const stream_end* e) noexcept {
  return e == nullptr ? std::span<const std::byte>{} : e->rx.first();
}

void consume_arrived(stream_end* e, std::size_t count) noexcept {
  VTR_ASSERT(count <= first_arrived(e).size()); // more was consumed than data() shows
  if (count == 0)
    return;
  e->rx.consume(count);
  e->has_read(count);
}

vtr::lease take_arrived(stream_end* e, std::size_t count) noexcept {
  VTR_ASSERT(count != 0 && count <= first_arrived(e).size()); // more was taken than data() shows
  vtr::lease given = e->rx.take(count);
  e->has_read(count);
  return given;
}

io::result<bool> stream_wait_ops::submit(io_backend& b, table_type::slot& s, const params_type& p) {
  VTR_ASSERT(p.end->waiter.empty() && p.end->readers.empty()); // one reader at a time
  s.payload.object = p.end;
  p.end->beyond = p.beyond;
  wait_in(p.end->waiter, b, s);
  return false;
}

void stream_wait_ops::cancel(io_backend& b, table_type::slot& s) {
  static_cast<stream_end*>(s.payload.object)->waiter.clear();
  b.complete_later(b.table().id_of(s), encode(io::error::canceled));
}

// Sends what waits, as far as there is room. The writers go on in events of their own.
void serve_writers(stream_end& e) {
  while (!e.writers.empty() && e.in_pipe < e.cfg.capacity) {
    waiting_write& w = e.writers.front();
    const std::size_t n = std::min(e.cfg.capacity - e.in_pipe, w.data.size() - w.sent);
    e.put(std::span<const std::byte>(w.data).subspan(w.sent, n), w.mode);
    w.sent += n;
    const bool all = w.sent == w.data.size();
    if (w.whole && !all) {
      e.release(); // the rest waits for the other end, which has to get these for that
      return;
    }
    const io::write_mode mode = w.mode;
    e.b->w().trace("stream.write", e.tag, w.sent);
    e.b->complete_later(w.id, static_cast<std::int64_t>(w.sent));
    e.writers.pop_front();
    if (all)
      e.apply(mode);
  }
  if (!e.writers.empty())
    e.release();
}

// Ends every write that waits, with `why`.
void end_writers(stream_end& e, io::error why) {
  if (why == io::error::connection_reset)
    e.stopped = true;
  for (const waiting_write& w : e.writers)
    e.b->complete_later(w.id, encode(why));
  e.writers.clear();
}

std::pair<stream_end*, stream_end*> make_stream_ends(io_backend& b, stream_config cfg) {
  auto* x = b.make<stream_end>(b);
  auto* y = b.make<stream_end>(b);
  x->peer = y;
  y->peer = x;
  x->cfg = y->cfg = cfg;
  x->tag = b.next_tag();
  y->tag = b.next_tag();
  return {x, y};
}

stream_mode_counts stream_modes(const stream_end* e, bool peer) noexcept {
  if (e == nullptr)
    return {};
  return peer ? e->peer->modes : e->modes;
}

io::result<bool> stream_read_ops::submit(io_backend& b, table_type::slot& s, stream_end* const& e) {
  if (!e)
    return std::unexpected(io::error::closed);
  if (s.buffer.spare().empty() && !e->closed) // decision 0096 R10: nowhere to read into
    return std::unexpected(io::error::invalid_argument);
  if (e->readers.empty() && (!e->rx.empty() || e->eof || e->reset || e->closed)) {
    if (e->closed) {
      s.result = encode(io::error::closed);
      return true;
    }
    if (e->rx.empty() && e->reset) {
      s.result = encode(io::error::connection_reset);
      return true;
    }
    const std::size_t n = e->rx.read(s.buffer.spare());
    s.buffer.commit(static_cast<std::uint32_t>(n));
    s.result = static_cast<std::int64_t>(n);
    b.w().trace("stream.read.inline", e->tag, n);
    e->has_read(n);
    return true;
  }
  s.payload.object = e;
  wait_in(e->readers, b, s);
  return false;
}

void stream_read_ops::cancel(io_backend& b, table_type::slot& s) {
  auto* e = static_cast<stream_end*>(s.payload.object);
  auto id = b.table().id_of(s);
  remove_id(e->readers, id);
  b.complete_later(id, encode(io::error::canceled));
}

stream_read_ops::result_type stream_read_ops::finish(io_backend&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(decode(s.result)), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

io::result<bool> stream_owned_write_ops::submit(io_backend& b, table_type::slot& s,
                                                const params_type& p) {
  return send(b, s, p, false);
}

stream_read_ops::result_type stream_owned_write_ops::finish(io_backend&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(decode(s.result)), std::move(s.buffer)};
  s.buffer.reset(); // sent whole: the stream no longer needs it
  return {static_cast<std::size_t>(s.result), vtr::lease{}};
}

io::result<bool> stream_write_ops::submit(io_backend& b, table_type::slot& s,
                                          const params_type& p) {
  return send(b, s, p, true);
}

io::result<bool> stream_gather_write_ops::submit(io_backend& b, table_type::slot& s,
                                                 const params_type& p) {
  // The ranges, flattened: the simulated stream copies what it delivers anyway.
  const io::gather::table t = io::gather::read(s.buffer);
  std::vector<std::byte> flat;
  for (std::uint32_t i = t.first; i < t.count; ++i)
    flat.insert(flat.end(), t.r[i].data, t.r[i].data + t.r[i].size);
  return send(b, s, p, true, flat);
}

io::result<bool> stream_write_ops::send(io_backend& b, table_type::slot& s, const params_type& p,
                                        bool allow_partial) {
  return send(b, s, p, allow_partial, s.buffer.bytes());
}

io::result<bool> stream_write_ops::send(io_backend& b, table_type::slot& s, const params_type& p,
                                        bool allow_partial, std::span<const std::byte> data) {
  stream_end* self = p.end;
  if (!self || self->closed)
    return std::unexpected(io::error::closed);
  if (self->write_shut) // decision 0096 R10: misuse is a state conflict
    return std::unexpected(io::error::closed);
  // Without the cable nobody has heard that the peer is gone.
  const cable* const link = self->cfg.through;
  if (self->peer->closed && (link == nullptr || link->plugged_in())) {
    self->stopped = true;
    s.result = encode(io::error::connection_reset);
    return true;
  }
  std::size_t n = data.size();
  if (allow_partial && n > 1 && b.w().random().chance(self->cfg.partial_write))
    n = 1 + b.w().random().below(n - 1);
  if (self->cfg.capacity != 0) {
    const std::size_t room =
        self->writers.empty()
            ? self->cfg.capacity - std::min<std::size_t>(self->cfg.capacity, self->in_pipe)
            : 0;
    if (room < n && (room == 0 || !allow_partial)) {
      s.payload = {.object = self, .peer = {}, .since = b.w().now()};
      self->writers.push_back(
          {b.table().id_of(s), {data.begin(), data.end()}, room, p.mode, !allow_partial});
      self->put(data.first(room), p.mode);
      self->release(); // room comes when the other end has read them
      return false;
    }
    n = std::min(n, room);
  }
  self->put(data.first(n), p.mode);
  s.result = static_cast<std::int64_t>(n);
  b.w().trace("stream.write", self->tag, n);
  if (n == data.size()) // a partial write ignores the mode
    self->apply(p.mode);
  return true;
}

void stream_write_ops::cancel(io_backend& b, table_type::slot& s) {
  auto* e = static_cast<stream_end*>(s.payload.object);
  const io::op_id id = b.table().id_of(s);
  std::erase_if(e->writers, [&](const waiting_write& w) { return w.id.pack() == id.pack(); });
  e->stopped = true;
  b.complete_later(id, encode(io::error::canceled));
}

void note_stop(stream_end* e) noexcept {
  if (e != nullptr)
    e->stopped = true;
}

void drop_stream(io_backend* b, stream_end*& e) noexcept {
  if (e != nullptr && e->promised != 0 && !e->stopped && e->writers.empty() &&
      !(e->peer->closed && e->eof) && std::uncaught_exceptions() == 0) {
    char text[256];
    std::snprintf(text, sizeof text,
                  "sim::stream: stream %llu was closed after %zu bytes written with io::more and "
                  "no write without it: end with io::write, io::flush, io::end or "
                  "shutdown_write(); who stops on purpose calls abort()",
                  static_cast<unsigned long long>(e->tag), e->promised);
    vtr::panic(text);
  }
  close_stream(b, e);
}

bool shutdown_stream(stream_end* e) {
  if (!e || e->closed)
    return false;
  if (!e->write_shut)
    e->shut_write();
  return true;
}

void abort_stream(io_backend* b, stream_end*& e) noexcept {
  if (!e)
    return;
  // The reset follows what was already written. The EOF close() schedules comes after it
  // and is never seen: a reset end's reads fail once its data is read. After an EOF that was
  // seen, all had arrived, and the reset takes nothing away: only the peer's writes fail.
  stream_end* p = e->peer;
  e->held.clear();
  e->deliver([p] {
    p->reset = !p->eof;
    serve_readers(*p);
  });
  close_stream(b, e);
}

void close_stream(io_backend* b, stream_end*& e) noexcept {
  if (!e)
    return;
  if (!e->write_shut)
    e->shut_write();
  e->closed = true;
  e->rx.clear();
  if (e->cfg.capacity != 0) // nobody will read what the peer's writes wait to send
    e->deliver([p = e->peer] { end_writers(*p, io::error::connection_reset); });
  // Pending reads on a closed stream finish with error::closed (a converted stream's
  // awaiter throws it as state_conflict). A wait sees it by itself.
  auto readers = std::move(e->readers);
  e->readers.clear();
  for (auto id : readers)
    b->complete_later(id, encode(io::error::closed));
  for (const io::op_id id : std::exchange(e->waiter, {}))
    b->complete_later(id, 0);
  e = nullptr;
}

} // namespace detail

// ---------------------------------------------------------------------------------------
// Datagrams

namespace detail {
struct datagram_end;
struct datagram_net {
  io_backend* b;
  datagram_config cfg;
  std::map<io::ipv4_endpoint, datagram_end*> bound;
  std::uint16_t next_port = 49152;
};
struct queued_datagram {
  std::vector<std::byte> bytes;
  io::ipv4_endpoint from;
};
struct datagram_end final : endpoint {
  datagram_net* n = nullptr;
  io::ipv4_endpoint local{};
  std::deque<queued_datagram> q;
  std::deque<io::op_id> readers;
  bool closed = false;
  // A datagram this socket sent found no socket (datagram_config::refuse_unbound): the
  // next receive completes with connection_refused. Set on that delivery, cleared by the
  // receive that reports it.
  bool refused = false;

  void list_waits(std::string& out) const override {
    char at[io::ipv4_endpoint::text_max];
    const std::string socket(at, io::format(local, at));
    list_waiting(readers, *n->b, "receive_from on the socket at " + socket, out);
  }
};

std::int64_t fill_datagram(datagram_end&, io_backend::table_type::slot& s, queued_datagram& d) {
  auto spare = s.buffer.spare();
  std::size_t n = std::min(spare.size(), d.bytes.size());
  std::copy_n(d.bytes.begin(), n, spare.begin());
  s.buffer.commit(static_cast<std::uint32_t>(n));
  s.payload.peer = d.from;
  s.flags = d.bytes.size() > spare.size() ? 1u : 0u;
  return static_cast<std::int64_t>(d.bytes.size());
}

void serve(datagram_end& e) {
  auto& b = *e.n->b;
  while (!e.readers.empty() && (e.refused || !e.q.empty())) {
    io::op_id id = e.readers.front();
    e.readers.pop_front();
    auto* s = b.table().lookup(id);
    if (!s)
      continue;
    if (e.refused) { // reported ahead of any queued datagram, as a socket error is
      e.refused = false;
      b.complete_now(id, encode(io::error::connection_refused));
      continue;
    }
    auto d = std::move(e.q.front());
    e.q.pop_front();
    std::int64_t r = fill_datagram(e, *s, d);
    b.complete_now(id, r, s->flags);
  }
}
} // namespace detail

datagram_network::datagram_network(io_backend& b, datagram_config cfg)
    : b_(&b), n_(b.make<detail::datagram_net>(detail::datagram_net{&b, cfg, {}, 49152})) {}

datagram_config& datagram_network::config() noexcept { return n_->cfg; }

namespace detail {

datagram_end* bind_datagram(datagram_network& net, io::ipv4_endpoint ep) {
  auto* n = net.impl();
  if (ep.port() == 0) {
    do
      ep = {ep.address(), n->next_port++};
    while (n->bound.count(ep));
  }
  if (n->bound.count(ep))
    return nullptr;
  auto* e = net.backend().make<datagram_end>();
  e->n = n;
  e->local = ep;
  n->bound[ep] = e;
  return e;
}

io::ipv4_endpoint datagram_local(const datagram_end* e) noexcept {
  return e ? e->local : io::ipv4_endpoint{};
}

void close_datagram(io_backend* b, datagram_end*& e) noexcept {
  if (!e)
    return;
  e->closed = true;
  e->n->bound.erase(e->local);
  auto readers = std::move(e->readers);
  e->readers.clear();
  for (auto id : readers)
    b->complete_later(id, encode(io::error::closed));
  e = nullptr;
}

io::result<bool> datagram_recv_ops::submit(io_backend& b, table_type::slot& s,
                                           datagram_end* const& e) {
  if (!e || e->closed)
    return std::unexpected(io::error::closed);
  s.payload.object = e;
  if (e->readers.empty() && e->refused) {
    e->refused = false;
    s.result = encode(io::error::connection_refused);
    return true;
  }
  if (e->readers.empty() && !e->q.empty()) {
    auto d = std::move(e->q.front());
    e->q.pop_front();
    s.result = fill_datagram(*e, s, d);
    return true;
  }
  wait_in(e->readers, b, s);
  return false;
}

void datagram_recv_ops::cancel(io_backend& b, table_type::slot& s) {
  auto* e = static_cast<datagram_end*>(s.payload.object);
  auto id = b.table().id_of(s);
  remove_id(e->readers, id);
  b.complete_later(id, encode(io::error::canceled));
}

datagram_recv_ops::result_type datagram_recv_ops::finish(io_backend&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(decode(s.result)), std::move(s.buffer)};
  auto* e = static_cast<datagram_end*>(s.payload.object);
  io::datagram_info<> info;
  info.size = s.buffer.size();
  info.source = s.payload.peer;
  info.destination = e ? e->local.address() : io::ipv4_address{};
  info.truncated = s.flags & 1;
  return {info, std::move(s.buffer)};
}

std::size_t take_waiting(datagram_end* e,
                         std::span<io::waiting_datagram<io::ipv4_endpoint>> into) noexcept {
  if (e == nullptr || e->closed)
    return 0;
  std::size_t taken = 0;
  for (; taken < into.size() && !e->q.empty(); ++taken, e->q.pop_front()) {
    const queued_datagram& d = e->q.front();
    auto& out = into[taken];
    out.size = std::min(out.room.size(), d.bytes.size());
    std::copy_n(d.bytes.begin(), out.size, out.room.begin());
    out.source = d.from;
    out.truncated = d.bytes.size() > out.size;
  }
  return taken;
}

static passage passage_of(io::ipv4_endpoint from, io::ipv4_endpoint to,
                          std::span<const std::byte> bytes, int copies) noexcept {
  const auto number = [](io::ipv4_endpoint end) {
    return std::uint64_t{end.address().value} << 16 | end.port();
  };
  return {.from = number(from),
          .to = number(to),
          .bytes = bytes,
          .copies = static_cast<unsigned>(copies)};
}
// How long each copy is on its way: a draw for each when there is a jitter, and else none.
static void draw_delays(rng& random, const datagram_config& weather, passage& out) noexcept {
  for (unsigned i = 0; i < out.copies; ++i) {
    out.late[i] = weather.latency;
    if (weather.jitter.ns > 0)
      out.late[i] += duration{
          static_cast<std::int64_t>(random.below(static_cast<std::uint64_t>(weather.jitter.ns)))};
  }
}

io::result<bool> datagram_send_ops::submit(io_backend& b, table_type::slot& s,
                                           const params_type& p) {
  auto* e = p.first;
  if (!e || e->closed)
    return std::unexpected(io::error::closed);
  auto data = s.buffer.bytes();
  auto& w = b.w();
  auto* n = e->n;
  int copies = w.random().chance(n->cfg.loss) ? 0 : (w.random().chance(n->cfg.duplicate) ? 2 : 1);
  passage seen = passage_of(e->local, p.second, data, copies);
  draw_delays(w.random(), n->cfg, seen);
  const std::uint64_t number = w.passed(seen);
  for (int i = 0; i < copies; ++i) {
    queued_datagram d{{data.begin(), data.end()}, e->local};
    io::ipv4_endpoint to = p.second;
    w.after(seen.late[i], [n, e, to, number, d = std::move(d)]() mutable {
      auto it = n->bound.find(to);
      if (it == n->bound.end())
        it = n->bound.find(io::ipv4_endpoint{{}, to.port()});
      const bool heard = it != n->bound.end() && !it->second->closed;
      n->b->w().landed(number, heard ? landing::taken : landing::nobody);
      if (!heard) {
        if (n->cfg.refuse_unbound && !e->closed) { // the sender's state outlives it
          e->refused = true;
          serve(*e);
        }
        return;
      }
      it->second->q.push_back(std::move(d));
      serve(*it->second);
    });
  }
  w.trace("udp.send", e->local.port(), data.size());
  s.result = static_cast<std::int64_t>(data.size());
  return true;
}

} // namespace detail

// ---------------------------------------------------------------------------------------
// Ethernet

namespace detail {
struct port_impl;
struct segment_impl {
  io_backend* b;
  link_config cfg;
  std::vector<port_impl*> ports;
};
struct port_impl final : endpoint {
  segment_impl* seg = nullptr;
  io::mac_address mac{};
  std::deque<std::vector<std::byte>> rx;
  std::deque<io::op_id> readers;
  std::uint32_t in_flight = 0;
  std::size_t rx_limit = 512;
  duration egress{}; // added to every frame this port sends (an asymmetric path)
  packet_port::stats_t stats;
  bool failed = false; // packet_port::fail() was called: every operation fails, for good

  void list_waits(std::string& out) const override {
    char what[64];
    std::snprintf(what, sizeof what, "receive on the port %02x:%02x:%02x:%02x:%02x:%02x",
                  unsigned{mac.bytes[0]}, unsigned{mac.bytes[1]}, unsigned{mac.bytes[2]},
                  unsigned{mac.bytes[3]}, unsigned{mac.bytes[4]}, unsigned{mac.bytes[5]});
    list_waiting(readers, *seg->b, what, out);
  }
};

std::int64_t fill_frame(io_backend::table_type::slot& s, const std::vector<std::byte>& f) {
  auto spare = s.buffer.spare();
  std::size_t n = std::min(spare.size(), f.size());
  std::copy_n(f.begin(), n, spare.begin());
  s.buffer.commit(static_cast<std::uint32_t>(n));
  return static_cast<std::int64_t>(n);
}

void serve(port_impl& p) {
  auto& b = *p.seg->b;
  while (!p.readers.empty() && !p.rx.empty()) {
    io::op_id id = p.readers.front();
    p.readers.pop_front();
    auto* s = b.table().lookup(id);
    if (!s)
      continue;
    auto f = std::move(p.rx.front());
    p.rx.pop_front();
    b.complete_now(id, fill_frame(*s, f));
  }
}

// As sim::passage has it.
std::uint64_t number_of(const io::mac_address& mac) noexcept {
  std::uint64_t number = 0;
  for (const std::uint8_t byte : mac.bytes)
    number = number << 8 | byte;
  return number;
}
// One that goes to no other port, for `why`.
void refuse(world& w, const port_impl& from, std::span<const std::byte> frame, landing why) {
  io::mac_address to{};
  std::memcpy(to.bytes.data(), frame.data(), std::min(frame.size(), to.bytes.size()));
  (void)w.passed({.frame = true,
                  .from = number_of(from.mac),
                  .to = number_of(to),
                  .bytes = frame,
                  .copies = 0,
                  .refused = why});
}
// Whether a port other than `from` is meant by the frame: a group's address means them all.
bool for_a_port(const port_impl& from, std::span<const std::byte> frame) noexcept {
  const auto meant = [&](const port_impl* one) {
    return one != &from && std::memcmp(one->mac.bytes.data(), frame.data(), 6) == 0;
  };
  return frame.size() < 6 || (frame[0] & std::byte{1}) != std::byte{0} ||
         std::ranges::any_of(from.seg->ports, meant);
}
} // namespace detail

ethernet_segment::ethernet_segment(io_backend& b, link_config cfg)
    : b_(&b), s_(b.make<detail::segment_impl>(detail::segment_impl{&b, cfg, {}})) {}

link_config& ethernet_segment::config() noexcept { return s_->cfg; }

packet_port::packet_port(ethernet_segment& seg, io::mac_address mac)
    : b_(&seg.backend()), p_(seg.backend().make<detail::port_impl>()), mac_(mac) {
  p_->seg = seg.impl();
  p_->mac = mac;
  seg.impl()->ports.push_back(p_);
}

const packet_port::stats_t& packet_port::stats() const noexcept { return p_->stats; }
std::size_t packet_port::tx_places() const noexcept { return p_->seg->cfg.tx_queue; }
std::size_t packet_port::tx_in_flight() const noexcept { return p_->in_flight; }
bool packet_port::has_room(std::size_t frames) const noexcept {
  return p_->failed || p_->in_flight + frames <= p_->seg->cfg.tx_queue;
}

void packet_port::set_egress_delay(duration d) noexcept { p_->egress = d; }

io::slot_awaiter<packet_port::recv_ops> packet_port::receive(vtr::lease l, io::cancel_token t) {
  return {*b_, std::move(l), p_, t};
}

void packet_port::fail() noexcept {
  p_->failed = true;
  auto readers = std::move(p_->readers);
  p_->readers.clear();
  for (auto id : readers)
    b_->complete_later(id, encode(io::error::io_failure));
}

io::outcome<void> packet_port::try_transmit(vtr::lease l) {
  auto* seg = p_->seg;
  auto& w = b_->w();
  if (p_->failed)
    vtr::raise<vtr::io_failure>(io::error::io_failure);
  if (!io::frame_fits(capabilities().mtu, l.bytes()))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  if (p_->in_flight >= seg->cfg.tx_queue) {
    ++p_->stats.tx_dropped;
    detail::refuse(w, *p_, l.bytes(), landing::queue_full);
    return std::unexpected(io::error::no_buffer_space);
  }
  std::vector<std::byte> frame(l.bytes().begin(), l.bytes().end());
  l.reset(); // the simulated device copied the frame; the buffer is free again
  ++p_->stats.tx_frames;
  ++p_->in_flight;
  w.trace("eth.tx", static_cast<std::uint64_t>(p_->mac.bytes[5]), frame.size());
  auto* self = p_;
  w.after(seg->cfg.latency, [self] { --self->in_flight; });
  if (w.watched() && !detail::for_a_port(*p_, frame))
    detail::refuse(w, *p_, frame, landing::nobody);
  for (auto* dst : seg->ports) {
    if (dst == p_)
      continue;
    passage seen{.frame = true,
                 .from = detail::number_of(p_->mac),
                 .to = detail::number_of(dst->mac),
                 .bytes = frame};
    if (w.random().chance(seg->cfg.loss)) {
      w.trace("eth.loss", static_cast<std::uint64_t>(dst->mac.bytes[5]), frame.size());
      seen.copies = 0;
      w.passed(seen);
      continue;
    }
    int copies = w.random().chance(seg->cfg.duplicate) ? 2 : 1;
    seen.copies = static_cast<unsigned>(copies);
    std::vector<std::byte> arriving[2];
    for (int i = 0; i < copies; ++i) {
      auto& f = arriving[i] = frame;
      if (!f.empty() && w.random().chance(seg->cfg.corrupt)) {
        f[w.random().below(f.size())] ^=
            std::byte{static_cast<unsigned char>(1 + w.random().below(255))};
        w.trace("eth.corrupt", dst->mac.bytes[5], f.size());
        seen.damaged = true;
      }
      seen.late[i] = seg->cfg.latency + p_->egress;
      if (seg->cfg.jitter.ns > 0)
        seen.late[i] += duration{static_cast<std::int64_t>(
            w.random().below(static_cast<std::uint64_t>(seg->cfg.jitter.ns)))};
    }
    const std::uint64_t number = w.passed(seen);
    for (int i = 0; i < copies; ++i)
      w.after(seen.late[i], [dst, number, f = std::move(arriving[i])]() mutable {
        const bool full = dst->rx.size() >= dst->rx_limit;
        dst->seg->b->w().landed(number, full ? landing::queue_full : landing::taken);
        if (full) {
          ++dst->stats.rx_queue_drops;
          return;
        }
        ++dst->stats.rx_frames;
        dst->rx.push_back(std::move(f));
        detail::serve(*dst);
      });
  }
  return {};
}

io::result<bool> packet_port::recv_ops::submit(io_backend& b, table_type::slot& s,
                                               detail::port_impl* const& p) {
  if (p->failed)
    return std::unexpected(io::error::io_failure);
  s.payload.object = p;
  if (p->readers.empty() && !p->rx.empty()) {
    auto f = std::move(p->rx.front());
    p->rx.pop_front();
    s.result = detail::fill_frame(s, f);
    return true;
  }
  wait_in(p->readers, b, s);
  return false;
}

void packet_port::recv_ops::cancel(io_backend& b, table_type::slot& s) {
  auto* p = static_cast<detail::port_impl*>(s.payload.object);
  auto id = b.table().id_of(s);
  remove_id(p->readers, id);
  b.complete_later(id, encode(io::error::canceled));
}

packet_port::recv_ops::result_type packet_port::recv_ops::finish(io_backend&, table_type::slot& s) {
  if (s.result < 0)
    return {std::unexpected(decode(s.result)), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

} // namespace vtr::sim
