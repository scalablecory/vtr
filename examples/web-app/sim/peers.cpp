// The simulated twin's peers on the segment (twin.hpp): the DHCP server, the mDNS resolver,
// the HTTP and HTTPS clients and the attackers.
#include "twin.hpp"

namespace m1_sim {

// --- the DHCP server ---------------------------------------------------------------------

namespace {
std::size_t dhcp_reply(std::span<std::byte> out, const dhcp::message& req, dhcp::message_type type,
                       io::ipv4_address yi, std::uint32_t lease) {
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, req.xid);
  store_be16(out.data() + 10, req.flags);
  store_be32(out.data() + 16, yi.value);
  std::memcpy(out.data() + 28, req.chaddr.bytes.data(), 6);
  store_be32(out.data() + 236, dhcp::magic_cookie);
  std::size_t i = 240;
  auto opt = [&](std::uint8_t code, std::uint32_t v, std::size_t len) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(len));
    if (len == 1)
      out[i] = std::byte(static_cast<std::uint8_t>(v));
    else
      store_be32(out.data() + i, v);
    i += len;
  };
  opt(53, static_cast<std::uint32_t>(type), 1);
  opt(54, addr(server_octet).value, 4);
  if (type != dhcp::message_type::nak) {
    opt(51, lease, 4);
    opt(1, 0xffffff00u, 4);
    opt(3, addr(server_octet).value, 4);
  }
  out[i++] = std::byte{255};
  return 300;
}
} // namespace

task<void> dhcp_server(net::stack& st, std::uint32_t lease_seconds, dhcp_server_stats& s,
                       io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  const io::ipv4_address offered = addr(50);
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    auto m = dhcp::parse(c.buffer.bytes());
    if (!m || m->op != 1 || !m->type)
      continue;
    lease out = pool.try_acquire();
    io::ipv4_endpoint to{io::ipv4_address::broadcast(), dhcp::client_port};
    std::size_t n = 0;
    switch (*m->type) {
    case dhcp::message_type::discover:
      ++s.discovers;
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::offer, offered, lease_seconds);
      break;
    case dhcp::message_type::request:
      ++s.requests;
      if (!m->ciaddr.is_any()) {
        ++s.renewals;
        to = {m->ciaddr, dhcp::client_port};
      } else if (m->requested && !m->server_id) {
        ++s.reboots;
      }
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::ack, offered, lease_seconds);
      break;
    case dhcp::message_type::release:
      ++s.releases;
      continue;
    default:
      continue;
    }
    out.commit(static_cast<std::uint32_t>(n));
    (void)co_await sock.send_to(std::move(out), to);
  }
}

// --- the mDNS resolver -------------------------------------------------------------------

task<void> resolver(network& n, net::stack& st, app_host& app, shared_state& sh, duration every,
                    io::cancel_token stop) {
  auto sock = st.udp_bind(0);
  fixed_buffer_pool<2048, 4> pool;
  dns::name qn;
  qn.assign("vtr.local");
  std::uint16_t id = 1;
  while (!stop.requested()) {
    bool got = false;
    // Up to three tries, a second apart, as a one-shot querier retries a lost query or
    // answer (RFC 6762 5.1); a failure is then a responder that is not answering.
    for (int attempt = 0; attempt < 3 && !got; ++attempt) {
      auto l = pool.try_acquire();
      dns::writer w(l.spare());
      w.write_header({id, 0, 1, 0, 0, 0});
      w.write_question(qn, dns::type_a, dns::class_in);
      l.commit(static_cast<std::uint32_t>(w.size()));
      (void)co_await sock.send_to(std::move(l), {mdns::group, mdns::port});
      const instant end = n.ex.now() + seconds(1);
      while (!got && n.ex.now() < end) {
        io::cancel_source src;
        exec::executor::deadline dl(n.ex, src, end);
        auto c = co_await sock.receive_from(pool.try_acquire(), src.token());
        if (!c.status)
          break;
        dns::reader r(c.buffer.bytes());
        auto h = r.read_header();
        if (!h || !h->is_response() || h->id != id)
          continue;
        for (unsigned i = 0; i < h->qdcount; ++i) {
          dns::reader::question q;
          r.read_question(q);
        }
        for (unsigned i = 0; i < h->ancount && !got; ++i) {
          dns::reader::record rr;
          if (!r.read_record(rr))
            break;
          if (rr.type == dns::type_a && equal(rr.rname, qn) && rr.rdata.size() == 4) {
            got = true;
            sh.server = io::ipv4_address{load_be32(rr.rdata.data())};
            ++sh.resolved;
            if (sh.server != app.st->interface().address)
              ++sh.wrong_answers;
          }
        }
      }
    }
    if (!got)
      ++sh.resolve_failures;
    else if (co_await browse(n, sock, pool, static_cast<std::uint16_t>(id | 0x8000)))
      ++sh.browsed;
    else
      ++sh.browse_failures;
    ++id;
    if (!co_await n.ex.sleep_for(every, stop))
      co_return;
  }
}

task<bool> browse(network& n, net::udp_socket& sock, buffer_pool& pool, std::uint16_t id,
                  const char* type_name, std::uint16_t want_port) {
  dns::name type, host;
  type.assign(type_name);
  host.assign("vtr.local");
  for (int attempt = 0; attempt < 3; ++attempt) {
    auto l = pool.try_acquire();
    dns::writer w(l.spare());
    w.write_header({id, 0, 1, 0, 0, 0});
    w.write_question(type, dns::type_ptr, dns::class_in);
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await sock.send_to(std::move(l), {mdns::group, mdns::port});
    const instant end = n.ex.now() + seconds(1);
    while (n.ex.now() < end) {
      io::cancel_source src;
      exec::executor::deadline dl(n.ex, src, end);
      auto c = co_await sock.receive_from(pool.try_acquire(), src.token());
      if (!c.status)
        break;
      dns::reader r(c.buffer.bytes());
      auto h = r.read_header();
      if (!h || !h->is_response() || h->id != id)
        continue;
      for (unsigned i = 0; i < h->qdcount; ++i) {
        dns::reader::question q;
        r.read_question(q);
      }
      bool ptr = false, srv = false, a = false;
      for (unsigned i = 0; i < unsigned{h->ancount} + h->nscount + h->arcount; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (rr.type == dns::type_ptr && equal(rr.rname, type))
          ptr = true;
        if (rr.type == dns::type_srv && rr.rdata.size() == 6 + host.size &&
            load_be16(rr.rdata.data() + 4) == want_port &&
            std::memcmp(rr.rdata.data() + 6, host.bytes, host.size) == 0)
          srv = true;
        if (rr.type == dns::type_a && equal(rr.rname, host))
          a = true;
      }
      if (ptr && srv && a)
        co_return true;
    }
  }
  co_return false;
}

// --- HTTP clients ------------------------------------------------------------------------

namespace {
task<outcome> session(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                      std::uint32_t id) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(60));
  auto s = co_await net::legacy::tcp_connect(st, {server, 80}, src.token());
  if (!s)
    co_return s.error() == io::error::no_buffer_space ? outcome::local_busy : outcome::failed;
  char req[96];
  const int len = std::snprintf(
      req, sizeof req, "GET /?c=%u HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n",
      static_cast<unsigned>(id));
  lease l = pool.try_acquire();
  if (l.empty())
    co_return outcome::local_busy;
  std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req, static_cast<std::size_t>(len));
  if (!(co_await io::write_all(*s, std::move(l), src.token())).status)
    co_return outcome::failed;
  char got[512];
  std::size_t have = 0;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire(), src.token());
    if (!c.status)
      co_return outcome::failed;
    if (*c.status == 0)
      break;
    const std::size_t k = std::min<std::size_t>(c.buffer.size(), sizeof got - have);
    std::memcpy(got + have, c.buffer.bytes().data(), k);
    have += k;
  }
  const std::string_view text(got, have);
  if (have == 0)
    co_return outcome::refused; // the server's connection cap closed it unanswered
  if (text.starts_with("HTTP/1.1 503 "))
    co_return outcome::unavailable; // a request arena the server's memory refused
  if (!text.starts_with("HTTP/1.1 200 OK\r\n") || text.find("Hello from vtr!") == text.npos)
    co_return outcome::failed;
  co_return outcome::ok;
}
} // namespace

task<void> fetch(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                 std::string_view path, std::string& out) {
  co_await request(n, st, pool, server, "GET", path, out);
}

task<void> request(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                   std::string_view method, std::string_view path, std::string& out) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(30));
  auto s = co_await net::legacy::tcp_connect(st, {server, 80}, src.token());
  if (!s)
    co_return;
  char req[128];
  const int len = std::snprintf(req, sizeof req,
                                "%.*s %.*s HTTP/1.1\r\nHost: vtr.local\r\n"
                                "Connection: close\r\n\r\n",
                                static_cast<int>(method.size()), method.data(),
                                static_cast<int>(path.size()), path.data());
  lease out_buffer = pool.try_acquire();
  std::memcpy(out_buffer.append(static_cast<std::uint32_t>(len)).data(), req,
              static_cast<std::size_t>(len));
  if (!(co_await io::write_all(*s, std::move(out_buffer), src.token())).status)
    co_return;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire(), src.token());
    if (!c.status || *c.status == 0)
      break;
    const auto b = c.buffer.bytes();
    out.append(reinterpret_cast<const char*>(b.data()), b.size());
  }
}

task<void> client(network& n, net::stack& st, buffer_pool& pool, shared_state& sh,
                  const client_cfg& cfg, std::uint32_t id, io::cancel_token stop) {
  random::generator g(random::key{0x636c69656e74, id});
  bool first = true;
  while (!stop.requested()) {
    duration wait = first && n.ex.now() < cfg.burst_until
                        ? milliseconds(g.between(0, 1000))
                        : nanoseconds(g.between(cfg.think_min.ns, cfg.think_max.ns));
    first = false;
    if (!co_await n.ex.sleep_for(wait, stop))
      co_return;
    if (sh.paused || sh.server.is_any())
      continue;
    // A session, retried with backoff when refused or failed (up to five tries).
    for (int attempt = 0;; ++attempt) {
      ++sh.attempts;
      ++sh.active_sessions;
      const outcome o = co_await session(n, st, pool, sh.server, id);
      --sh.active_sessions;
      if (o == outcome::ok) {
        ++sh.ok;
        sh.client_succeeded[id] = true;
        break;
      }
      ++(o == outcome::refused       ? sh.refused
         : o == outcome::local_busy  ? sh.local_busy
         : o == outcome::unavailable ? sh.unavailable
                                     : sh.failed);
      if (attempt == 4 || stop.requested()) {
        ++sh.gave_up;
        break;
      }
      if (!co_await n.ex.sleep_for(milliseconds(g.between(500, 4000) << attempt), stop))
        co_return;
    }
  }
}

#ifdef VTR_WEB_APP_SIM_HTTPS
// --- HTTPS clients -----------------------------------------------------------------------

namespace {
// One HTTPS session on a new connection: the handshake (the chain verified against the test
// root for vtr.local), GET /, the response read to the server's close_notify.
task<outcome> tls_session(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                          const tls_client_config& cfg, io::ipv4_address server, std::uint32_t id) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(60));
  auto s = co_await net::legacy::tcp_connect(st, {server, 443}, src.token());
  if (!s)
    co_return s.error() == io::error::no_buffer_space ? outcome::local_busy : outcome::failed;
  using conn_t = tls::client<web_app::tls_provider>;
  conn_t conn(cfg, sl.storage);
  tls::stream_state<conn_t, net::tcp_stream> state(
      conn, std::move(*s), tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain});
  outcome o = outcome::failed;
  bool shaken = false, reset = false;
  try {
    shaken = co_await state.handshake(src.token());
  } catch (const vtr::connection_failure& e) {
    reset = e.code() == io::error::connection_reset;
  } catch (const vtr::failure&) {
    reset = false;
  }
  if (!shaken) {
    // Closed before a word: the server's budget refused the connection.
    if (reset && !state.failure())
      o = outcome::refused;
  } else {
    io::legacy_stream<decltype(state.handle())> hs(state.handle());
    char req[96];
    const int len = std::snprintf(
        req, sizeof req, "GET /?t=%u HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n",
        static_cast<unsigned>(id));
    lease l = pool.try_acquire();
    if (!l.empty()) {
      std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req,
                  static_cast<std::size_t>(len));
      if ((co_await hs.write(std::move(l), src.token(), io::write_option::flush)).status) {
        std::string got;
        for (;;) {
          auto c = co_await hs.read(pool.try_acquire(), src.token());
          if (!c.status || *c.status == 0)
            break;
          const auto b = c.buffer.bytes();
          got.append(reinterpret_cast<const char*>(b.data()), b.size());
        }
        if (got.starts_with("HTTP/1.1 200 OK\r\n") && got.find("Hello from vtr!") != got.npos)
          o = outcome::ok;
      }
    }
  }
  state.close();
  co_await state.quiesce();
  co_return o;
}
} // namespace

task<void> tls_client(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                      const tls_client_config& cfg, shared_state& sh, const client_cfg& ccfg,
                      std::uint32_t id, io::cancel_token stop) {
  random::generator g(random::key{0x746c73636c69, id});
  bool first = true;
  while (!stop.requested()) {
    duration wait = first && n.ex.now() < ccfg.burst_until
                        ? milliseconds(g.between(0, 1000))
                        : nanoseconds(g.between(ccfg.think_min.ns, ccfg.think_max.ns));
    first = false;
    if (!co_await n.ex.sleep_for(wait, stop))
      co_return;
    if (sh.tls_paused || sh.server.is_any())
      continue;
    for (int attempt = 0;; ++attempt) {
      ++sh.tls_attempts;
      const outcome o = co_await tls_session(n, st, pool, sl, cfg, sh.server, id);
      if (o == outcome::ok) {
        ++sh.tls_ok;
        sh.tls_succeeded[id] = true;
        break;
      }
      ++(o == outcome::refused ? sh.tls_refused : sh.tls_failed);
      if (attempt == 4 || stop.requested()) {
        ++sh.tls_gave_up;
        break;
      }
      if (!co_await n.ex.sleep_for(milliseconds(g.between(500, 4000) << attempt), stop))
        co_return;
    }
  }
}

task<void> hog(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
               std::uint16_t port, std::uint64_t* opened, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await net::legacy::tcp_connect(st, {server, port}, stop);
    if (s) {
      ++*opened;
      for (;;) {
        auto c = co_await s->read(pool.try_acquire(), stop);
        if (!c.status || *c.status == 0)
          break;
      }
      s->close();
    }
    if (!co_await n.ex.sleep_for(milliseconds(200), stop))
      co_return;
  }
}
#endif

// --- attackers ---------------------------------------------------------------------------

task<void> slowloris(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                     attack_stats& as, io::cancel_token stop) {
  static constexpr std::string_view head = "GET / HTTP/1.1\r\nHost: vtr.local\r\nX-Slow: ";
  while (!stop.requested()) {
    auto s = co_await net::legacy::tcp_connect(st, {server, 80}, stop);
    if (!s) {
      ++as.slow_failed;
      if (!co_await n.ex.sleep_for(milliseconds(500), stop))
        co_return;
      continue;
    }
    ++as.slow_opened;
    for (std::size_t i = 0;; ++i) {
      lease l = pool.try_acquire();
      if (l.empty())
        break;
      l.append(1)[0] = static_cast<std::byte>(i < head.size() ? head[i] : 'x');
      auto w = co_await s->write(std::move(l), stop);
      if (!w.status || !co_await n.ex.sleep_for(seconds(5), stop))
        break;
      // The server answered (408) or closed: a write after its FIN fails soon.
      if (const auto* c = st.connection_for(*s); !c || c->eof())
        break;
    }
    s->close();
  }
}

namespace {
std::vector<std::byte> raw_ipv4(io::mac_address dst_mac, io::mac_address src_mac,
                                io::ipv4_address src, io::ipv4_address dst, std::uint8_t proto,
                                std::span<const std::byte> payload) {
  std::vector<std::byte> f(14 + 20 + payload.size());
  ethernet::write(f, {dst_mac, src_mac, ethernet::type_ipv4});
  auto ipb = std::span(f).subspan(14);
  ipb[0] = std::byte{0x45};
  store_be16(ipb.data() + 2, static_cast<std::uint16_t>(20 + payload.size()));
  ipb[8] = std::byte{64};
  ipb[9] = std::byte{proto};
  store_be32(ipb.data() + 12, src.value);
  store_be32(ipb.data() + 16, dst.value);
  store_be16(ipb.data() + 10, ip::checksum(ipb.first(20)));
  std::memcpy(ipb.data() + 20, payload.data(), payload.size());
  return f;
}
} // namespace

task<void> flood(network& n, sim::packet_port& port, buffer_pool& pool, io::ipv4_address server,
                 io::mac_address server_mac, attack_stats& as, io::cancel_token stop) {
  random::generator g(random::key{0x666c6f6f64, 1});
  const io::mac_address mdns_mac{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}};
  dns::name qn;
  qn.assign("vtr.local");
  auto send = [&](std::span<const std::byte> f) {
    lease l = pool.try_acquire();
    if (l.empty())
      return;
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)send_frame(port, std::move(l), as.port);
  };
  for (std::uint32_t tick = 0; !stop.requested(); ++tick) {
    // Spoofed sources in .150 to .249, which nobody answers ARP for.
    const auto spoofed = addr(static_cast<std::uint8_t>(150 + g.between(0, 99)));
    tcp::segment syn;
    syn.source_port = static_cast<std::uint16_t>(g.between(1024, 65535));
    syn.destination_port = 80;
    syn.sequence = tcp::seq{static_cast<std::uint32_t>(g.next())};
    syn.flags = tcp::flag::syn;
    syn.window = 65535;
    syn.mss = 1460;
    std::vector<std::byte> seg(tcp::header_length(syn));
    tcp::write(seg, syn, spoofed, server);
    send(raw_ipv4(server_mac, port.mac(), spoofed, server, ip::proto::tcp, seg));
    ++as.syns;
    if (tick % 2 == 0) {
      std::byte q[64];
      dns::writer w(q);
      w.write_header({static_cast<std::uint16_t>(tick), 0, 1, 0, 0, 0});
      w.write_question(qn, dns::type_a, dns::class_in);
      std::vector<std::byte> u(udp::header_size + w.size());
      std::memcpy(u.data() + udp::header_size, q, w.size());
      udp::finish(u, static_cast<std::uint16_t>(tick % 4 ? 5353 : 40000 + tick % 1000), mdns::port,
                  addr(99), mdns::group);
      send(raw_ipv4(mdns_mac, port.mac(), addr(99), mdns::group, ip::proto::udp, u));
      ++as.queries;
      std::vector<std::byte> echo(8 + 1000);
      echo[0] = std::byte{8};
      store_be16(echo.data() + 6, static_cast<std::uint16_t>(tick));
      store_be16(echo.data() + 2, ip::checksum(echo));
      send(raw_ipv4(server_mac, port.mac(), addr(99), server, ip::proto::icmp, echo));
      ++as.pings;
    }
    if (!co_await n.ex.sleep_for(milliseconds(5), stop))
      co_return;
  }
}

task<void> drain(network& n, sim::packet_port& port, buffer_pool& pool, attack_stats& as,
                 io::cancel_token stop) {
  while (!stop.requested()) {
    auto r = co_await receive_frame(port, pool.try_acquire(), stop, as.port);
    if (r.status)
      continue;
    if (ends_receive_loop(r.status.error()))
      co_return;
    (void)co_await io::pause_until(n.ex, n.ex.now() + port_retry, stop);
  }
}
} // namespace m1_sim
