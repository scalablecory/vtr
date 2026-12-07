// mDNS responder (RFC 6762) for one host name's A record, generic over a datagram socket
// bound to port 5353 and joined to 224.0.0.251, and a timer service. Probes the name,
// renames on conflict (name-2, name-3, ...), announces, and answers multicast, QU and
// legacy unicast queries with known-answer suppression and multicast rate limiting. The
// interface address is read through a callback, so it can change (DHCP) and the responder
// re-probes and re-announces.
#pragma once

#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/mdns/dns.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::mdns {

inline constexpr io::ipv4_address group = io::ipv4_address::from_octets(224, 0, 0, 251);
inline constexpr std::uint16_t port = 5353;
inline constexpr std::uint16_t cache_flush = 0x8000, unicast_response = 0x8000;

struct config {
  // Keys the responder's generator for the random initial probe delay (RFC 6762 8.1) and
  // response delays. From the platform entropy source; no default.
  random::key seed;
  const char* hostname = "vtr"; // without ".local"
  std::uint32_t ttl = 120;      // RFC 6762 10: host address records
  time::duration probe_interval = time::milliseconds(250);
  time::duration max_initial_probe_delay = time::milliseconds(250); // RFC 6762 8.1
  unsigned probes = 3;
  time::duration announce_interval = time::seconds(1);
  unsigned announcements = 2;
  time::duration conflict_wait = time::seconds(1);
};

using address_fn = io::ipv4_address (*)(void* ctx) noexcept;

enum class state : std::uint8_t { waiting_address, probing, announcing, serving };

struct responder_stats {
  std::uint64_t received = 0, queries = 0, answered_multicast = 0, answered_unicast = 0,
                legacy_unicast = 0, suppressed = 0, rate_limited = 0, probes = 0, announcements = 0,
                conflicts = 0, malformed = 0;
};

template <io::datagram_socket Socket, io::timer_service Timers>
class responder {
public:
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, void* ctx,
            const config& c) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), addr_fn_(addr), addr_ctx_(ctx), cfg_(c),
        rng_(c.seed) {
    set_label(0);
  }

  [[nodiscard]] const char* hostname() const noexcept { return label_; } // current, without .local
  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] const responder_stats& stats() const noexcept { return stats_; }

  vtr::task<void> run(io::cancel_token stop) {
    time::instant next = timers_->now();
    while (!stop.requested()) {
      const io::ipv4_address a = addr_fn_(addr_ctx_);
      if (a != address_) {
        address_ = a;
        state_ = a.is_any() ? state::waiting_address : state::probing;
        step_ = 0;
        // RFC 6762 8.1: wait a random 0-250 ms before the first probe, so hosts that start
        // together do not probe in lockstep.
        next = timers_->now() +
               time::microseconds(rng_.between(0, cfg_.max_initial_probe_delay.count_us()));
      }
      const time::instant now = timers_->now();
      if (now >= next) {
        next = act(now);
        if (state_ == state::probing || state_ == state::announcing)
          co_await send_pending();
        continue;
      }
      // Wait for a packet, the next action, or a periodic address check.
      const time::instant until = std::min(next, now + time::seconds(1));
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        (void)co_await timers_->sleep_until(until, stop);
        continue;
      }
      auto c = co_await sock_->receive_from(std::move(l), src.token());
      if (!c.status)
        continue;
      ++stats_.received;
      if (c.status->source.address == address_ && c.status->source.port == port &&
          !address_.is_any())
        continue; // our own multicast looped back (a local querier uses another port)
      const bool conflict = co_await handle(c.buffer.bytes(), c.status->source);
      if (conflict) {
        ++stats_.conflicts;
        set_label(++rename_);
        state_ = state::probing;
        step_ = 0;
        next = timers_->now() + cfg_.conflict_wait;
      }
    }
  }

private:
  // label_ = hostname, or hostname-(n+1) after n conflicts; name_ = label_.local
  void set_label(unsigned n) noexcept {
    std::size_t i = 0;
    for (const char* p = cfg_.hostname; *p && i < 50; ++p)
      label_[i++] = *p;
    if (n > 0) {
      char digits[12];
      int d = 0;
      for (unsigned v = n + 1; v; v /= 10)
        digits[d++] = static_cast<char>('0' + v % 10);
      label_[i++] = '-';
      while (d)
        label_[i++] = digits[--d];
    }
    label_[i] = '\0';
    char full[72];
    std::memcpy(full, label_, i);
    std::memcpy(full + i, ".local", 7);
    name_.assign(full);
  }

  // Advances probing/announcing; returns when to act next.
  time::instant act(time::instant now) noexcept {
    pending_ = pending::none;
    switch (state_) {
    case state::waiting_address:
    case state::serving:
      return time::instant::max();
    case state::probing:
      if (step_ < cfg_.probes) {
        pending_ = pending::probe;
        ++step_;
        return now + cfg_.probe_interval;
      }
      state_ = state::announcing;
      step_ = 0;
      [[fallthrough]];
    case state::announcing:
      if (step_ < cfg_.announcements) {
        pending_ = pending::announce;
        ++step_;
        return now + cfg_.announce_interval;
      }
      state_ = state::serving;
      return time::instant::max();
    }
    return time::instant::max();
  }

  std::span<const std::byte> rdata() const noexcept { return {addr_bytes_, 4}; }
  void refresh_rdata() noexcept { store_be32(addr_bytes_, address_.value); }

  vtr::task<void> send_pending() {
    refresh_rdata();
    if (pending_ == pending::probe) {
      ++stats_.probes;
      co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
        w.write_header({0, 0, 1, 0, 1, 0});
        // QU on the first probe (RFC 6762 8.1).
        w.write_question(
            name_, dns::type_any,
            static_cast<std::uint16_t>(dns::class_in | (step_ == 1 ? unicast_response : 0)));
        w.write_record(name_, dns::type_a, dns::class_in, cfg_.ttl, rdata());
      });
    } else if (pending_ == pending::announce) {
      ++stats_.announcements;
      co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
        w.write_record(name_, dns::type_a, dns::class_in | cache_flush, cfg_.ttl, rdata());
      });
      last_multicast_ = timers_->now();
    }
    pending_ = pending::none;
  }

  template <class Fill>
  vtr::task<void> emit(io::ipv4_endpoint to, Fill&& fill) {
    vtr::lease l = pool_->try_acquire();
    if (l.empty())
      co_return;
    dns::writer w(l.spare());
    fill(w);
    if (!w.ok())
      co_return;
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await sock_->send_to(std::move(l), to);
  }

  // Processes one message; true if it shows a conflict for our name.
  vtr::task<bool> handle(std::span<const std::byte> msg, io::ipv4_endpoint from) {
    dns::reader r(msg);
    auto h = r.read_header();
    if (!h || h->opcode() != 0) {
      ++stats_.malformed;
      co_return false;
    }
    if (h->is_response()) {
      // Anyone else claiming our name with a different address is a conflict.
      for (unsigned i = 0; i < h->qdcount; ++i) {
        dns::reader::question q;
        if (!r.read_question(q))
          co_return false;
      }
      const unsigned records = h->ancount + h->nscount + h->arcount;
      for (unsigned i = 0; i < records; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (rr.type == dns::type_a && equal(rr.rname, name_) &&
            (state_ != state::waiting_address) &&
            !(rr.rdata.size() == 4 && load_be32(rr.rdata.data()) == address_.value))
          co_return true;
      }
      co_return false;
    }
    ++stats_.queries;
    bool want = false, qu = false, any_query = false;
    dns::reader::question match;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      if (!r.read_question(q)) {
        ++stats_.malformed;
        co_return false;
      }
      const auto cls = static_cast<std::uint16_t>(q.qclass & 0x7fff);
      if (equal(q.qname, name_) && (q.type == dns::type_a || q.type == dns::type_any) &&
          (cls == dns::class_in || cls == dns::type_any)) {
        want = true;
        qu |= (q.qclass & unicast_response) != 0;
        any_query |= q.type == dns::type_any;
        match = q;
      }
    }
    // Known answers (and, for probes, the authority section's proposed records).
    bool known = false, rival_probe = false;
    std::uint32_t rival = 0;
    for (unsigned i = 0; i < h->ancount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.type == dns::type_a && equal(rr.rname, name_) && rr.rdata.size() == 4 &&
          load_be32(rr.rdata.data()) == address_.value && rr.ttl >= cfg_.ttl / 2)
        known = true;
    }
    for (unsigned i = 0; i < h->nscount; ++i) {
      dns::reader::record rr;
      if (!r.read_record(rr))
        break;
      if (rr.type == dns::type_a && equal(rr.rname, name_) && rr.rdata.size() == 4) {
        rival_probe = true;
        rival = load_be32(rr.rdata.data());
      }
    }
    if (state_ == state::probing) {
      // Simultaneous probe tie-break (RFC 6762 8.2): the lexicographically later data wins.
      co_return rival_probe&& any_query&& rival > address_.value;
    }
    if (!want || state_ == state::waiting_address)
      co_return false;
    refresh_rdata();
    const bool legacy = from.port != port;
    if (legacy) {
      ++stats_.legacy_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({h->id, dns::flag_qr | dns::flag_aa, 1, 1, 0, 0});
        w.write_question(match.qname, match.type, dns::class_in);
        w.write_record(name_, dns::type_a, dns::class_in, cfg_.ttl < 10 ? cfg_.ttl : 10, rdata());
      });
      co_return false;
    }
    if (known) {
      ++stats_.suppressed;
      co_return false;
    }
    if (qu) {
      ++stats_.answered_unicast;
      co_await emit(from, [&](dns::writer& w) {
        w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
        w.write_record(name_, dns::type_a, dns::class_in | cache_flush, cfg_.ttl, rdata());
      });
      co_return false;
    }
    const time::instant now = timers_->now();
    if (now - last_multicast_ < time::seconds(1) && last_multicast_ != time::instant{}) {
      ++stats_.rate_limited; // RFC 6762 6: at most once per second per record
      co_return false;
    }
    last_multicast_ = now;
    ++stats_.answered_multicast;
    co_await emit(io::ipv4_endpoint{group, port}, [&](dns::writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
      w.write_record(name_, dns::type_a, dns::class_in | cache_flush, cfg_.ttl, rdata());
    });
    co_return false;
  }

  enum class pending : std::uint8_t { none, probe, announce };

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  address_fn addr_fn_;
  void* addr_ctx_;
  config cfg_;
  random::generator rng_;
  char label_[64]{};
  dns::name name_{};
  unsigned rename_ = 0;
  io::ipv4_address address_{};
  std::byte addr_bytes_[4]{};
  state state_ = state::waiting_address;
  unsigned step_ = 0;
  pending pending_ = pending::none;
  time::instant last_multicast_{};
  responder_stats stats_{};
};

} // namespace vtr::mdns
