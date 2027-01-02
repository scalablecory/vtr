// The stack's sockets: binding and listening, tcp_stream, tcp_listener and connect (split
// from stack.cpp).
#include <vtr/core/out_of_memory.hpp>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;

// --- sockets
// -------------------------------------------------------------------------------------------

udp_socket stack::udp_bind(std::uint16_t port) { return udp_connect({}, port); }

udp_socket stack::udp_connect(io::ipv4_endpoint peer, std::uint16_t port) {
  if (port == 0)
    port = ephemeral_port(peer);
  if (port == 0)
    vtr::raise<vtr::state_conflict>(io::error::address_in_use);
  if (ports_.find(port, [&](port_kind kind, std::uint32_t slot) noexcept {
        return kind == port_kind::udp && udps_[slot].peer == peer;
      }))
    vtr::raise<vtr::state_conflict>(io::error::address_in_use);
  for (std::size_t i = 0; i < udps_.size(); ++i) {
    auto& u = udps_[i];
    if (u.in_use)
      continue;
    u.in_use = true;
    u.port = port;
    u.peer = peer;
    u.dont_fragment = false;
    u.v6 = false;
    u.head = u.count = 0;
    u.has_error = false;
    u.refused = false;
    u.ttl = 0;
    ++u.generation;
    ports_.insert(port, port_kind::udp, static_cast<std::uint32_t>(i));
    return udp_socket(this, {static_cast<std::uint32_t>(i), u.generation});
  }
  // Every slot taken: a configuration limit (stack_limits::udp_sockets), not a wait.
  vtr::raise<vtr::out_of_space>(io::error::no_space);
}

stack::udp_slot* stack::find_udp(std::uint16_t port, io::ipv4_endpoint remote) noexcept {
  // At most one unconnected socket a port (udp_connect refuses a second with the same peer).
  udp_slot* any = nullptr;
  udp_slot* connected = nullptr;
  ports_.find(port, [&](port_kind kind, std::uint32_t slot) noexcept {
    if (kind != port_kind::udp)
      return false;
    udp_slot& u = udps_[slot];
    if (u.peer == remote)
      connected = &u;
    else if (u.peer == io::ipv4_endpoint{})
      any = &u;
    return connected != nullptr;
  });
  return connected != nullptr ? connected : any;
}

std::int32_t stack::listener_on(std::uint16_t port) const noexcept {
  std::int32_t found = -1;
  ports_.find(port, [&](port_kind kind, std::uint32_t slot) noexcept {
    if (kind == port_kind::listener)
      found = static_cast<std::int32_t>(slot);
    return found >= 0;
  });
  return found;
}

stack::udp_slot* stack::udp(handle_id id) noexcept {
  if (!id.valid() || id.index >= udps_.size())
    return nullptr;
  auto& u = udps_[id.index];
  return u.in_use && u.generation == id.generation ? &u : nullptr;
}

tcp_listener stack::tcp_listen(std::uint16_t port) {
  if (listener_on(port) >= 0)
    vtr::raise<vtr::state_conflict>(io::error::address_in_use);
  for (std::size_t i = 0; i < listeners_.size(); ++i) {
    auto& l = listeners_[i];
    if (l.in_use)
      continue;
    l.in_use = true;
    l.port = port;
    l.v6 = false;
    ports_.insert(port, port_kind::listener, static_cast<std::uint32_t>(i));
    return tcp_listener(this, static_cast<std::uint32_t>(i));
  }
  // Every slot taken: a configuration limit (stack_limits::listeners), not a wait.
  vtr::raise<vtr::out_of_space>(io::error::no_space);
}

stack::connect_awaiter stack::tcp_connect(io::ipv4_endpoint to, io::cancel_token t) noexcept {
  return {this, to, t};
}

// --- tcp_stream
// ------------------------------------------------------------------------------------------

tcp_stream& tcp_stream::operator=(tcp_stream&& o) noexcept {
  if (this != &o) {
    close();
    s_ = std::exchange(o.s_, nullptr);
    id_ = std::exchange(o.id_, {});
  }
  return *this;
}

void tcp_stream::close() noexcept {
  if (s_) {
    s_->detach_conn(id_);
    s_ = nullptr;
  }
}

void tcp_stream::abort() noexcept {
  if (s_) {
    s_->detach_conn(id_, true);
    s_ = nullptr;
  }
}

void tcp_stream::shutdown_write() {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    vtr::raise<vtr::state_conflict>(io::error::closed);
  c->c.shutdown_write();
  s_->flush_conn(*c);
  s_->after_change(*c);
}

void tcp_stream::set_nodelay(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr) {
    c->c.set_nodelay(on);
    s_->flush_conn(*c); // held data may go now
  }
}
void tcp_stream::set_ttl(std::uint8_t ttl) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->ttl = ttl;
}
void tcp_stream::set_quickack(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->c.set_quickack(on);
}
void tcp_stream::set_keepalive(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr) {
    c->c.set_keepalive(on, s_->now());
    s_->schedule(*c);
    s_->recompute_deadline();
  }
}
void tcp_stream::mark_urgent() noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->c.mark_urgent();
}
std::optional<std::size_t> tcp_stream::urgent_offset() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->c.urgent_offset() : std::nullopt;
}

std::optional<tcp_stream::marks> tcp_stream::send_marks() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (c == nullptr)
    return std::nullopt;
  return marks{.written = c->c.written_mark(),
               .sent = c->c.sent_mark(),
               .acknowledged = c->c.acknowledged_mark(),
               // One that is blocked waits for the card's retry, whatever was promised.
               .held = c->c.held() && c->output != detail::output_list::blocked};
}

namespace {
// What a write on connection `k` waits on now (tcp_stream::send_wait), named by the timer
// armed: window 0 with the persist timer armed waits for the window, until that timer; window
// 0 with neither timer armed waits for the window with no deadline; otherwise (data in flight
// under the retransmission timer, a closed window too) for acknowledgments, until it.
template <class Connection>
tcp_wait send_wait_of(const Connection& k) noexcept {
  const std::uint32_t window = k.send_window();
  const bool probing = window == 0 && k.persist_deadline() != time::instant::max();
  const bool for_window =
      probing || (window == 0 && k.retransmit_deadline() == time::instant::max());
  return {.what = for_window ? tcp_wait::on::peer_window : tcp_wait::on::acknowledgment,
          .queued = k.unsent_or_unacked(),
          .window = window,
          .until = probing ? k.persist_deadline() : k.retransmit_deadline()};
}
} // namespace

std::optional<tcp_wait> tcp_stream::send_wait() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (c == nullptr)
    return std::nullopt;
  return send_wait_of(c->c);
}

tcp_wait tcp_stream::write_awaiter::wait_now() const noexcept {
  auto* c = s_->conn(id_);
  return c != nullptr ? send_wait_of(c->c) : tcp_wait{.what = tcp_wait::on::acknowledgment};
}

io::ipv4_endpoint tcp_stream::peer_endpoint() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->remote : io::ipv4_endpoint{};
}
io::ipv4_endpoint tcp_stream::local_endpoint() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->local : io::ipv4_endpoint{};
}

tcp_stream::read_awaiter::~read_awaiter() {
  // Destroyed while suspended or before resuming: withdraw the sink (bytes already in it
  // go with the lease, as with any read abandoned after it took data).
  if (sink_offered_)
    if (auto* c = s_ ? s_->conn(id_) : nullptr)
      c->c.take_sunk();
  stack::unregister_waiter(w_);
}

bool tcp_stream::read_awaiter::await_ready() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c || l_.tailroom() == 0) // closed, or no room to read into: refused at once
    return true;
  const auto& k = c->c;
  return k.readable_bytes() > 0 || k.eof() || k.error() || k.finished();
}

bool tcp_stream::read_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  auto* c = s_->conn(id_);
  if (!s_->register_waiter(w_, c->reader, h, t_))
    return false;
  c->c.offer_sink(l_.spare()); // in-order data skips the receive ring
  sink_offered_ = true;
  return true;
}

io::completion<std::size_t> tcp_stream::read_awaiter::await_resume() {
  // The completion with every code, then the step that throws the failures (concepts.hpp's
  // byte_stream: decision 0096), the lease released first.
  return io::raise_failures([&]() noexcept -> io::completion<std::size_t> {
    auto* c = s_ ? s_->conn(id_) : nullptr;
    // Bytes delivered straight into the lease come first: the ring was empty then. Those of
    // a completed delivery outlive the connection and its handle.
    std::size_t n = w_.received;
    if (n == 0) {
      if (!c || w_.closed)
        return {std::unexpected(io::error::closed), std::move(l_)};
      if (l_.tailroom() == 0) // a read of 0 bytes would look like the end of the stream
        return {std::unexpected(io::error::invalid_argument), std::move(l_)};
      if (sink_offered_)
        n = c->c.take_sunk();
    }
    sink_offered_ = false;
    l_.commit(static_cast<std::uint32_t>(n));
    if (c) {
      // Then the ring's, which may have come after the wake. A detached connection has none:
      // a close or abort with unread bytes clears it, and later data resets.
      const std::size_t more = c->c.read(l_.spare());
      l_.commit(static_cast<std::uint32_t>(more));
      n += more;
      if (n > 0)
        s_->flush_conn(*c); // window update
    }
    if (n > 0)
      return {n, std::move(l_)};
    auto& k = c->c; // n is 0 only with a connection
    if (w_.canceled)
      return {std::unexpected(io::error::canceled), std::move(l_)};
    if (k.eof())
      return {std::size_t{0}, std::move(l_)};
    if (auto e = k.error())
      return {std::unexpected(*e), std::move(l_)};
    return {std::unexpected(io::error::closed), std::move(l_)};
  }());
}

tcp_stream::write_awaiter::~write_awaiter() { stack::unregister_waiter(w_); }

bool tcp_stream::write_awaiter::await_ready() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return true;
  const auto& k = c->c;
  if (l_.size() == 0) // needs no room (a flush or shutdown alone)
    return true;
  return (owned_ ? k.owned_room(l_.size()) : k.writable_bytes() > 0) || k.error() || !k.can_write();
}

bool tcp_stream::write_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  auto* c = s_->conn(id_);
  c->writer_owned = owned_;
  c->write_op = this;
  return s_->register_waiter(w_, c->writer, h, t_);
}

std::size_t stack::write_now(conn_slot& c, vtr::lease& l, bool owned, io::write_mode o,
                             bool gather) noexcept {
  constexpr bool more = true; // for the connection: send_written decides what a tail waits for
  auto& k = c.c;
  // The send ring comes with the first byte that is copied; after_change gives it back.
  const auto copy = [&](std::span<const std::byte> bytes) noexcept {
    if (!bytes.empty() && k.needs_send_ring()) {
      vtr::lease ring = tcp_pools_.tx->try_acquire();
      if (!ring)
        out_of_memory("tcp send buffer", cfg_.tcp_tx_buffer);
      c.tx_buffer.take(std::move(ring));
      k.lend_send_ring(c.tx_buffer.storage);
    }
    return k.write(bytes, more);
  };
  std::size_t n = 0;
  bool whole = true; // a flush or an end applies only once the whole region is taken
  if (gather) {
    const io::gather::table t = io::gather::read(l);
    for (std::uint32_t i = t.first; i < t.count && whole; ++i) {
      const std::size_t m = copy({t.r[i].data, t.r[i].size});
      n += m;
      whole = m == t.r[i].size;
    }
  } else if (owned && l.size() > 0 && k.copies_owned(l.size())) {
    n = copy(l.bytes()); // all of it: owned_room() saw the ring's room
    l.reset();           // copied: the buffer goes back now, as an owned write returns none
  } else if (owned && l.size() > 0) {
    n = l.size();
    std::uint16_t token = 0;
    while (!c.lent[token].empty()) // a free entry exists: the buffer has a free range
      ++token;
    c.lent[token] = std::move(l);
    (void)k.write_external(c.lent[token].bytes(), token, more);
  } else {
    n = copy(l.bytes());
    whole = n == l.size();
  }
  send_written(c, o, whole);
  return n;
}

void stack::send_written(conn_slot& c, io::write_mode mode, bool whole) noexcept {
  tcp::connection& connection = c.c;
  const bool ends = whole && mode.ends();
  if (ends)
    connection.shutdown_write(); // before the output: the FIN can ride on the last segment
  else if (whole && mode.level() == io::flush)
    connection.push();
  if (ends || connection.data_due()) // else no frame is taken, which there may be none of
    flush_conn(c);
  // An ending write of which only a part was taken promises nothing: the rest may never come.
  if (mode.level() == io::more && !mode.ends())
    return;
  if (!connection.held()) {
    connection.release(); // what a window keeps back doesn't wait for more either
  } else if (c.output == detail::output_list::none) { // a blocked one's retry sends all
    c.output = detail::output_list::turn;
    lists_->turn.push_back(c);
  }
}

io::completion<std::size_t> tcp_stream::write_awaiter::await_resume() {
  // As the read's: every code, then the step that throws the failures.
  return io::raise_failures([&]() noexcept -> io::completion<std::size_t> {
    // Written by the stack when room appeared; the connection may have failed since, but
    // the bytes are in its send buffer, as with any write that completed before a failure.
    if (done_)
      return {written_, std::move(l_)};
    auto* c = s_ ? s_->conn(id_) : nullptr;
    if (!c || closed_)
      return {std::unexpected(io::error::closed), std::move(l_)};
    auto& k = c->c;
    if (auto e = k.error())
      return {std::unexpected(*e), std::move(l_)};
    if (!k.can_write()) // shut down (decision 0096 R10: a write after it is misuse), or closed
      return {std::unexpected(io::error::closed), std::move(l_)};
    if (t_.requested()) // also before it began: nothing is sent, whatever room there is
      return {std::unexpected(io::error::canceled), std::move(l_)};
    if (l_.size() == 0 || (owned_ ? k.owned_room(l_.size()) : k.writable_bytes() > 0)) {
      const std::size_t n = s_->write_now(*c, l_, owned_, opt_, gather_);
      if (opt_.ends())
        s_->after_change(*c); // as shutdown_write() does
      if (owned_)
        l_.reset(); // sent whole (or empty): an owned write returns no lease
      return {n, std::move(l_)};
    }
    // Without room, the waiter was only ever woken by cancellation: the stack writes for a
    // waiter when room appears.
    return {std::unexpected(io::error::canceled), std::move(l_)};
  }());
}

// --- tcp_listener
// -----------------------------------------------------------------------------------------

io::ipv4_endpoint tcp_listener::local_endpoint() const noexcept {
  return s_ ? io::ipv4_endpoint{s_->cfg_.ip.address, s_->listeners_[index_].port}
            : io::ipv4_endpoint{};
}

void tcp_listener::close() noexcept {
  if (!s_)
    return;
  auto& l = s_->listeners_[index_];
  s_->wake(l.acceptor);
  // Connections not yet accepted are reset, and so are the half-open ones: completing later,
  // they would belong to no one and never be reclaimed. Every connection of the listener's is
  // one of the two (stack::classify's waiting and half-open kinds), so the walk takes the two
  // lists, not the table.
  const auto reset = [this](stack::conn_slot& c) noexcept {
    s_->unlist(c); // out of its list before it forgets the listener
    c.listener = -1;
    c.c.abort();
    s_->flush_conn(c);
    s_->after_change(c);
  };
  while (stack::conn_slot* c = l.waiting.front())
    reset(*c);
  for (stack::conn_slot* c = s_->lists_ != nullptr ? s_->lists_->half_open.front() : nullptr;
       c != nullptr;) {
    stack::conn_slot* next = decltype(s_->lists_->half_open)::next(*c);
    if (c->listener == static_cast<std::int32_t>(index_))
      reset(*c);
    c = next;
  }
  s_->ports_.erase(l.port, port_kind::listener, index_);
  l.in_use = false;
  s_ = nullptr;
}

tcp_listener::accept_awaiter::~accept_awaiter() { stack::unregister_waiter(w_); }

bool tcp_listener::accept_awaiter::await_ready() noexcept {
  return !s_ || !s_->listeners_[index_].in_use || !s_->listeners_[index_].waiting.empty();
}

bool tcp_listener::accept_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->listeners_[index_].acceptor, h, t_);
}

// Every code accept_awaiter::await_resume can meet is one of io::is_accept_outcome's values,
// so nothing here throws; the step stays, so a code added later throws as concepts.hpp says.
io::outcome<tcp_stream> tcp_listener::accept_awaiter::await_resume() {
  return io::raise_failures(accepted(), &io::is_accept_outcome);
}

io::outcome<tcp_stream> tcp_listener::accept_awaiter::accepted() noexcept {
  if (!s_ || !s_->listeners_[index_].in_use)
    return std::unexpected(io::error::closed);
  // The first that completed. One that ended meanwhile is not there: after_change released it.
  if (stack::conn_slot* c = s_->listeners_[index_].waiting.front()) {
    s_->unlist(*c); // out of the listener's list before it forgets the listener
    c->attached = true;
    c->listener = -1; // owned by the application from now on
    s_->classify(*c);
    return tcp_stream(s_, {c->index, s_->conns_.generation(c->index)});
  }
  // Woken, but every waiting connection was reset before it could be accepted: that is
  // ECONNABORTED (try again), not a cancellation. Reporting canceled here made accept loops
  // that stop on cancellation (http::serve) stop for good.
  if (w_.canceled || t_.requested())
    return std::unexpected(io::error::canceled);
  return std::unexpected(io::error::connection_aborted);
}

// --- connect
// -----------------------------------------------------------------------------------------------

stack::connect_awaiter::~connect_awaiter() {
  stack::unregister_waiter(w_);
  // Abandoned or failed before completion: drop the half-open connection.
  if (auto* c = s_->conn(id_); c && c->connecting) {
    c->connecting = false;
    if (!c->attached) {
      c->c.abort();
      s_->flush_conn(*c);
      s_->after_change(*c);
    }
  }
}

bool stack::connect_awaiter::await_ready() noexcept {
  if (!s_->cfg_.ip.configured()) {
    early_ = io::error::network_unreachable;
    return true;
  }
  // RFC 9293 MUST-46: no connection to a broadcast or multicast address.
  const io::ipv4_address a = to_.address();
  if (a.is_any() || a.is_broadcast() || a.is_multicast() || a == s_->cfg_.ip.subnet_broadcast() ||
      to_.port() == 0) {
    early_ = io::error::invalid_argument;
    return true;
  }
  if (s_->next_hop(a).is_any()) { // beyond the subnet, with no gateway or route: as a send
    early_ = io::error::network_unreachable;
    return true;
  }
  auto idx = s_->alloc_conn(stack::no_listener, to_.address());
  const std::uint16_t port = s_->ephemeral_port(to_, &stack::tcp_taken, &to_);
  if (!idx || port == 0) {
    if (idx)
      s_->release_conn(s_->conns_[*idx]);
    early_ = io::error::no_buffer_space;
    return true;
  }
  auto& c = s_->conns_[*idx];
  id_ = {*idx, s_->conns_.generation(*idx)};
  c.local = {s_->cfg_.ip.address, port};
  c.remote = to_;
  s_->index_insert(c);
  c.connecting = true;
  c.c.set_path_mtu(s_->path_mtu(c.remote.address()));
  c.c.open_active(s_->make_isn(c.local, c.remote), s_->now(),
                  s_->make_ts_offset(c.local, c.remote));
  started_ = true;
  s_->flush_conn(c);
  return c.c.established_once() || c.c.finished();
}

bool stack::connect_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->conn(id_)->connector, h, t_);
}

tcp_wait stack::connect_awaiter::wait_now() const noexcept {
  auto* c = s_->conn(id_);
  return {.what = tcp_wait::on::syn_ack,
          .until = c != nullptr ? c->c.retransmit_deadline() : time::instant::max()};
}

io::outcome<tcp_stream> stack::connect_awaiter::await_resume() {
  // The outcome with every code, then the step that throws the failures (decision 0096).
  return io::raise_failures([&]() noexcept -> io::outcome<tcp_stream> {
    if (!started_)
      return std::unexpected(early_);
    auto* c = s_->conn(id_);
    if (!c)
      return std::unexpected(io::error::connection_aborted);
    c->connecting = false;
    if (c->c.established_once() && !c->c.error()) {
      c->attached = true;
      s_->classify(*c); // a simultaneous open's SYN-RECEIVED was a half-open one
      return tcp_stream(s_, id_);
    }
    if (!c->c.finished())
      c->c.abort();
    s_->flush_conn(*c);
    s_->after_change(*c);
    if (w_.canceled)
      return std::unexpected(io::error::canceled);
    return std::unexpected(c->c.error().value_or(io::error::connection_refused));
  }());
}

} // namespace vtr::net
