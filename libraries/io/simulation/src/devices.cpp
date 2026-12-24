#include <vtr/sim/devices.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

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

namespace detail {
struct stream_end;
void serve_readers(stream_end& e);

struct stream_end final : endpoint {
  io_backend* b = nullptr;
  stream_end* peer = nullptr;
  stream_config cfg;
  std::deque<std::byte> rx;
  std::deque<io::op_id> readers;
  bool eof = false;        // peer's FIN delivered
  bool reset = false;      // peer's reset delivered (stream::abort): reads after the data fail
  bool closed = false;     // closed locally
  bool write_shut = false; // shutdown_write called
  instant last_delivery{}; // keeps deliveries to the peer in order
  std::uint64_t tag = 0;
  stream_option_counts options;

  void list_waits(std::string& out) const override {
    list_waiting(readers, *b, "read on stream " + std::to_string(tag), out);
  }

  // Schedules the peer's EOF after everything already scheduled for it.
  void shut_write() {
    write_shut = true;
    stream_end* p = peer;
    b->w().at(delivery_time(), [p] {
      p->eof = true;
      serve_readers(*p);
    });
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
    auto spare = s->buffer.spare();
    std::size_t n = std::min(spare.size(), e.rx.size());
    std::copy_n(e.rx.begin(), n, spare.begin());
    e.rx.erase(e.rx.begin(), e.rx.begin() + static_cast<std::ptrdiff_t>(n));
    s->buffer.commit(static_cast<std::uint32_t>(n));
    e.b->w().trace("stream.read", e.tag, n);
    e.b->complete_now(id, static_cast<std::int64_t>(n));
  }
}
std::pair<stream_end*, stream_end*> make_stream_ends(io_backend& b, stream_config cfg) {
  auto* x = b.make<stream_end>();
  auto* y = b.make<stream_end>();
  x->b = y->b = &b;
  x->peer = y;
  y->peer = x;
  x->cfg = y->cfg = cfg;
  x->tag = b.next_tag();
  y->tag = b.next_tag();
  return {x, y};
}

stream_option_counts stream_options(const stream_end* e, bool peer) noexcept {
  if (e == nullptr)
    return {};
  return peer ? e->peer->options : e->options;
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
    auto spare = s.buffer.spare();
    std::size_t n = std::min(spare.size(), e->rx.size());
    std::copy_n(e->rx.begin(), n, spare.begin());
    e->rx.erase(e->rx.begin(), e->rx.begin() + static_cast<std::ptrdiff_t>(n));
    s.buffer.commit(static_cast<std::uint32_t>(n));
    s.result = static_cast<std::int64_t>(n);
    b.w().trace("stream.read.inline", e->tag, n);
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
  if (self->peer->closed) {
    s.result = encode(io::error::connection_reset);
    return true;
  }
  std::size_t n = data.size();
  if (allow_partial && n > 1 && b.w().random().chance(self->cfg.partial_write))
    n = 1 + b.w().random().below(n - 1);
  std::size_t off = 0;
  while (off < n) {
    std::size_t chunk = n - off;
    if (self->cfg.max_chunk && chunk > self->cfg.max_chunk)
      chunk = 1 + b.w().random().below(self->cfg.max_chunk);
    std::vector<std::byte> bytes(data.begin() + static_cast<std::ptrdiff_t>(off),
                                 data.begin() + static_cast<std::ptrdiff_t>(off + chunk));
    detail::stream_end* peer = self->peer;
    b.w().at(self->delivery_time(), [peer, bytes = std::move(bytes)] {
      if (peer->closed)
        return;
      peer->rx.insert(peer->rx.end(), bytes.begin(), bytes.end());
      peer->b->w().trace("stream.deliver", peer->tag, bytes.size());
      detail::serve_readers(*peer);
    });
    off += chunk;
  }
  s.result = static_cast<std::int64_t>(n);
  b.w().trace("stream.write", self->tag, n);
  if (n == data.size()) { // a partial write ignores the option
    switch (p.option) {
    case io::write_option::none:
      ++self->options.none;
      break;
    case io::write_option::flush:
      ++self->options.flush;
      break;
    case io::write_option::flush_and_shutdown_write:
      ++self->options.flush_and_shutdown_write;
      self->shut_write(); // after the data: deliveries to the peer stay in order
      break;
    }
  }
  return true;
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
  // and is never seen: a reset end's reads fail once its data is read.
  stream_end* p = e->peer;
  b->w().at(e->delivery_time(), [p] {
    p->reset = true;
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
  // Pending reads on a closed stream finish with error::closed (a converted stream's
  // awaiter throws it as state_conflict).
  auto readers = std::move(e->readers);
  e->readers.clear();
  for (auto id : readers)
    b->complete_later(id, encode(io::error::closed));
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

io::result<bool> datagram_send_ops::submit(io_backend& b, table_type::slot& s,
                                           const params_type& p) {
  auto* e = p.first;
  if (!e || e->closed)
    return std::unexpected(io::error::closed);
  auto data = s.buffer.bytes();
  auto& w = b.w();
  auto* n = e->n;
  int copies = w.random().chance(n->cfg.loss) ? 0 : (w.random().chance(n->cfg.duplicate) ? 2 : 1);
  for (int i = 0; i < copies; ++i) {
    duration delay = n->cfg.latency;
    if (n->cfg.jitter.ns > 0)
      delay += duration{static_cast<std::int64_t>(
          w.random().below(static_cast<std::uint64_t>(n->cfg.jitter.ns)))};
    queued_datagram d{{data.begin(), data.end()}, e->local};
    io::ipv4_endpoint to = p.second;
    w.after(delay, [n, e, to, d = std::move(d)]() mutable {
      auto it = n->bound.find(to);
      if (it == n->bound.end())
        it = n->bound.find(io::ipv4_endpoint{{}, to.port()});
      if (it == n->bound.end() || it->second->closed) {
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
    return std::unexpected(io::error::no_buffer_space);
  }
  std::vector<std::byte> frame(l.bytes().begin(), l.bytes().end());
  l.reset(); // the simulated device copied the frame; the buffer is free again
  ++p_->stats.tx_frames;
  ++p_->in_flight;
  w.trace("eth.tx", static_cast<std::uint64_t>(p_->mac.bytes[5]), frame.size());
  auto* self = p_;
  w.after(seg->cfg.latency, [self] { --self->in_flight; });
  for (auto* dst : seg->ports) {
    if (dst == p_)
      continue;
    if (w.random().chance(seg->cfg.loss)) {
      w.trace("eth.loss", static_cast<std::uint64_t>(dst->mac.bytes[5]), frame.size());
      continue;
    }
    int copies = w.random().chance(seg->cfg.duplicate) ? 2 : 1;
    for (int i = 0; i < copies; ++i) {
      auto f = frame;
      if (!f.empty() && w.random().chance(seg->cfg.corrupt)) {
        f[w.random().below(f.size())] ^=
            std::byte{static_cast<unsigned char>(1 + w.random().below(255))};
        w.trace("eth.corrupt", dst->mac.bytes[5], f.size());
      }
      duration delay = seg->cfg.latency + p_->egress;
      if (seg->cfg.jitter.ns > 0)
        delay += duration{static_cast<std::int64_t>(
            w.random().below(static_cast<std::uint64_t>(seg->cfg.jitter.ns)))};
      w.after(delay, [dst, f = std::move(f)]() mutable {
        if (dst->rx.size() >= dst->rx_limit) {
          ++dst->stats.rx_queue_drops;
          return;
        }
        ++dst->stats.rx_frames;
        dst->rx.push_back(std::move(f));
        detail::serve(*dst);
      });
    }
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
