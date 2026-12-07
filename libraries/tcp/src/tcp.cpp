#include <vtr/ip/ipv4.hpp>
#include <vtr/tcp/tcp.hpp>

#include <cstring>

namespace vtr::tcp {

const char* to_string(state s) noexcept {
  switch (s) {
  case state::closed:
    return "CLOSED";
  case state::syn_sent:
    return "SYN-SENT";
  case state::syn_received:
    return "SYN-RECEIVED";
  case state::established:
    return "ESTABLISHED";
  case state::fin_wait_1:
    return "FIN-WAIT-1";
  case state::fin_wait_2:
    return "FIN-WAIT-2";
  case state::close_wait:
    return "CLOSE-WAIT";
  case state::closing:
    return "CLOSING";
  case state::last_ack:
    return "LAST-ACK";
  case state::time_wait:
    return "TIME-WAIT";
  }
  return "?";
}

// --- codec ------------------------------------------------------------------------------------

std::optional<segment> parse(std::span<const std::byte> d, io::ipv4_address src,
                             io::ipv4_address dst, bool verify_checksum) noexcept {
  if (d.size() < header_size)
    return std::nullopt;
  const std::size_t off = (std::to_integer<std::size_t>(d[12]) >> 4) * 4;
  if (off < header_size || off > d.size())
    return std::nullopt;
  if (verify_checksum) {
    auto sum =
        ip::pseudo_header_sum(src, dst, ip::proto::tcp, static_cast<std::uint16_t>(d.size()));
    if (ip::checksum_fold(ip::checksum_add(sum, d)) != 0)
      return std::nullopt;
  }
  segment s;
  s.source_port = load_be16(d.data());
  s.destination_port = load_be16(d.data() + 2);
  s.sequence = {load_be32(d.data() + 4)};
  s.acknowledgment = {load_be32(d.data() + 8)};
  s.flags = std::to_integer<std::uint8_t>(d[13]) & 0x3f;
  s.window = load_be16(d.data() + 14);
  // Options: only MSS is interpreted; malformed options end parsing.
  for (std::size_t i = header_size; i < off;) {
    const auto kind = std::to_integer<std::uint8_t>(d[i]);
    if (kind == 0)
      break;
    if (kind == 1) {
      ++i;
      continue;
    }
    if (i + 1 >= off)
      break;
    const auto len = std::to_integer<std::uint8_t>(d[i + 1]);
    if (len < 2 || i + len > off)
      break;
    if (kind == 2 && len == 4)
      s.mss = load_be16(d.data() + i + 2);
    i += len;
  }
  s.payload = d.subspan(off);
  return s;
}

void write(std::span<std::byte> out, const segment& s, io::ipv4_address src,
           io::ipv4_address dst) noexcept {
  const bool mss = s.mss != 0;
  const std::size_t hl = header_length(mss);
  store_be16(out.data(), s.source_port);
  store_be16(out.data() + 2, s.destination_port);
  store_be32(out.data() + 4, s.sequence.v);
  store_be32(out.data() + 8, s.acknowledgment.v);
  out[12] = std::byte(static_cast<std::uint8_t>((hl / 4) << 4));
  out[13] = std::byte{s.flags};
  store_be16(out.data() + 14, s.window);
  store_be16(out.data() + 16, 0);
  store_be16(out.data() + 18, 0);
  if (mss) {
    out[20] = std::byte{2};
    out[21] = std::byte{4};
    store_be16(out.data() + 22, s.mss);
  }
  auto sum =
      ip::pseudo_header_sum(src, dst, ip::proto::tcp, static_cast<std::uint16_t>(out.size()));
  store_be16(out.data() + 16, ip::checksum_fold(ip::checksum_add(sum, out)));
}

// --- byte ring --------------------------------------------------------------------------------

std::size_t byte_ring::push(std::span<const std::byte> d) noexcept {
  std::size_t n = write_at(size_, d);
  size_ += n;
  return n;
}

std::size_t byte_ring::write_at(std::size_t off, std::span<const std::byte> d) noexcept {
  if (off >= buf_.size())
    return 0;
  std::size_t n = std::min(d.size(), buf_.size() - off);
  std::size_t pos = (head_ + off) % buf_.size();
  std::size_t first = std::min(n, buf_.size() - pos);
  std::memcpy(buf_.data() + pos, d.data(), first);
  std::memcpy(buf_.data(), d.data() + first, n - first);
  return n;
}

std::size_t byte_ring::peek(std::size_t off, std::span<std::byte> out) const noexcept {
  if (off >= size_)
    return 0;
  std::size_t n = std::min(out.size(), size_ - off);
  std::size_t pos = (head_ + off) % buf_.size();
  std::size_t first = std::min(n, buf_.size() - pos);
  std::memcpy(out.data(), buf_.data() + pos, first);
  std::memcpy(out.data() + first, buf_.data(), n - first);
  return n;
}

void byte_ring::consume(std::size_t n) noexcept {
  n = std::min(n, size_);
  if (buf_.empty())
    return;
  head_ = (head_ + n) % buf_.size();
  size_ -= n;
  // The head is never reset when empty: out-of-order bytes may already sit past it.
}

// --- connection -------------------------------------------------------------------------------

void connection::reset(std::span<std::byte> rx, std::span<std::byte> tx,
                       const config& cfg) noexcept {
  this->~connection();
  new (this) connection();
  cfg_ = cfg;
  rx_ = byte_ring(rx);
  tx_ = byte_ring(tx);
  rto_ = cfg.rto_initial;
}

void connection::open_active(seq iss, time::instant now) noexcept {
  (void)now;
  iss_ = iss;
  snd_una_ = snd_nxt_ = snd_max_ = iss;
  data_seq_ = iss + 1;
  cc_.init(mss_);
  state_ = state::syn_sent;
}

void connection::open_passive(const segment& syn, seq iss, time::instant now) noexcept {
  (void)now;
  iss_ = iss;
  snd_una_ = snd_nxt_ = snd_max_ = iss;
  data_seq_ = iss + 1;
  irs_ = syn.sequence;
  rcv_nxt_ = syn.sequence + 1;
  if (syn.mss)
    mss_ = std::min(syn.mss, cfg_.mss);
  snd_wnd_ = syn.window;
  snd_wl1_ = syn.sequence;
  snd_wl2_ = iss;
  cc_.init(mss_);
  state_ = state::syn_received;
}

std::uint16_t connection::receive_window() const noexcept {
  return static_cast<std::uint16_t>(std::min<std::size_t>(rx_.free(), 65535));
}

bool connection::can_write() const noexcept {
  if (fin_queued_ || error_)
    return false;
  return state_ == state::established || state_ == state::close_wait || state_ == state::syn_sent ||
         state_ == state::syn_received;
}

bool connection::acceptable(const segment& s) const noexcept {
  const std::uint32_t len = s.length();
  const std::uint32_t wnd = receive_window();
  if (len == 0)
    return wnd == 0 ? s.sequence == rcv_nxt_ : in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd);
  if (wnd == 0)
    return false;
  return in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd) ||
         in_range(s.sequence + (len - 1), rcv_nxt_, rcv_nxt_ + wnd);
}

void connection::enter_closed(std::optional<io::error> e) noexcept {
  state_ = state::closed;
  if (e && !error_)
    error_ = e;
  rto_deadline_ = persist_deadline_ = time_wait_deadline_ = time::instant::max();
}

void connection::enter_time_wait(time::instant now) noexcept {
  state_ = state::time_wait;
  rto_deadline_ = persist_deadline_ = time::instant::max();
  time_wait_deadline_ = now + cfg_.time_wait;
}

void connection::arm_rto(time::instant now) noexcept {
  if (rto_deadline_ == time::instant::max())
    rto_deadline_ = now + rto_;
}

void connection::on_segment(const segment& s, time::instant now) noexcept {
  ++stats_.segments_in;
  if (state_ == state::closed)
    return;

  if (state_ == state::syn_sent) {
    const bool ack_ok = s.has(flag::ack) && s.acknowledgment > iss_ && s.acknowledgment <= snd_max_;
    if (s.has(flag::ack) && !ack_ok)
      return;
    if (s.has(flag::rst)) {
      if (ack_ok)
        enter_closed(io::error::connection_refused);
      return;
    }
    if (!s.has(flag::syn))
      return;
    irs_ = s.sequence;
    rcv_nxt_ = s.sequence + 1;
    if (s.mss)
      mss_ = std::min(s.mss, cfg_.mss);
    cc_.init(mss_);
    if (ack_ok) {
      snd_una_ = s.acknowledgment;
      if (snd_nxt_ < snd_una_)
        snd_nxt_ = snd_una_;
      snd_wnd_ = s.window;
      snd_wl1_ = s.sequence;
      snd_wl2_ = s.acknowledgment;
      rto_deadline_ = time::instant::max();
      retries_ = 0;
      if (rtt_active_) {
        rtt_active_ = false;
        srtt_ = now - rtt_start_;
        rttvar_ = time::duration{srtt_.ns / 2};
        have_rtt_ = true;
        rto_ = std::clamp(srtt_ + std::max(time::milliseconds(1), time::duration{4 * rttvar_.ns}),
                          cfg_.rto_min, cfg_.rto_max);
      }
      state_ = state::established;
      established_once_ = true;
      if (fin_queued_)
        state_ = state::fin_wait_1;
    } else {
      state_ = state::syn_received; // simultaneous open: resend SYN as SYN-ACK
      snd_nxt_ = iss_;
    }
    ack_now_ = true;
    return;
  }

  // Synchronized states (and SYN-RECEIVED).
  bool ok = acceptable(s);
  const bool zero_window_ack_only = !ok && receive_window() == 0 && s.sequence == rcv_nxt_;
  if (!ok && !zero_window_ack_only) {
    if (!s.has(flag::rst)) {
      ack_now_ = true;
      if (state_ == state::time_wait && s.has(flag::fin))
        time_wait_deadline_ = now + cfg_.time_wait;
    }
    return;
  }
  if (s.has(flag::rst)) {
    if (s.sequence == rcv_nxt_) {
      enter_closed(state_ == state::syn_received && !established_once_
                       ? io::error::connection_refused
                       : io::error::connection_reset);
    } else {
      ++stats_.challenge_acks;
      ack_now_ = true; // RFC 5961 3.2
    }
    return;
  }
  if (s.has(flag::syn)) {
    if (state_ == state::syn_received && s.sequence + 1 == rcv_nxt_) {
      snd_nxt_ = iss_; // retransmitted SYN: resend SYN-ACK
      return;
    }
    ++stats_.challenge_acks;
    ack_now_ = true; // RFC 5961 4.2
    return;
  }
  if (!s.has(flag::ack))
    return;
  process_ack(s, now);
  if (state_ == state::closed || state_ == state::syn_received)
    return;
  if (zero_window_ack_only)
    return;
  process_data(s);
  if (state_ == state::time_wait && s.has(flag::fin)) {
    ack_now_ = true;
    time_wait_deadline_ = now + cfg_.time_wait;
  }
  if (fin_received_ && state_ != state::time_wait && state_ != state::close_wait &&
      state_ != state::last_ack && state_ != state::closing) {
    // FIN accepted during this segment: move along.
    if (state_ == state::established)
      state_ = state::close_wait;
    else if (state_ == state::fin_wait_1)
      state_ = state::closing;
    else if (state_ == state::fin_wait_2)
      enter_time_wait(now);
  }
}

void connection::process_ack(const segment& s, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  if (state_ == state::syn_received) {
    if (!(snd_una_ < a && a <= snd_max_)) {
      rst_now_ = false; // RFC 9293 would send a reset; the peer will retransmit its ACK
      return;
    }
    state_ = state::established;
    established_once_ = true;
    if (fin_queued_)
      state_ = state::fin_wait_1;
  }
  if (a > snd_max_) {
    ack_now_ = true;
    return;
  }
  const bool window_changed = s.window != snd_wnd_;
  if (a > snd_una_) {
    const std::uint32_t acked = static_cast<std::uint32_t>(a - snd_una_);
    // Data bytes acknowledged.
    seq data_ack = a > data_end() ? data_end() : a;
    if (data_ack > data_seq_) {
      const auto n = static_cast<std::uint32_t>(data_ack - data_seq_);
      tx_.consume(n);
      data_seq_ += n;
    }
    snd_una_ = a;
    if (snd_nxt_ < snd_una_)
      snd_nxt_ = snd_una_;
    if (rtt_active_ && a > rtt_seq_) {
      rtt_active_ = false;
      const time::duration r = now - rtt_start_;
      if (!have_rtt_) {
        srtt_ = r;
        rttvar_ = time::duration{r.ns / 2};
        have_rtt_ = true;
      } else {
        const std::int64_t diff = srtt_.ns > r.ns ? srtt_.ns - r.ns : r.ns - srtt_.ns;
        rttvar_ = time::duration{(3 * rttvar_.ns + diff) / 4};
        srtt_ = time::duration{(7 * srtt_.ns + r.ns) / 8};
      }
      rto_ = std::clamp(srtt_ + std::max(time::milliseconds(1), time::duration{4 * rttvar_.ns}),
                        cfg_.rto_min, cfg_.rto_max);
      stats_.srtt = srtt_;
      stats_.rto = rto_;
    }
    retries_ = 0;
    rto_deadline_ = flight() == 0 ? time::instant::max() : now + rto_;
    if (in_recovery_) {
      if (a >= recover_) {
        in_recovery_ = false;
        cc_.on_recovery_exit();
      } else {
        retransmit_one_ = true; // NewReno partial ACK (RFC 6582)
      }
    } else {
      cc_.on_ack(acked, mss_);
    }
    dup_acks_ = 0;
  } else if (a == snd_una_ && s.payload.empty() && !s.has(flag::syn) && !s.has(flag::fin) &&
             !window_changed && flight() > 0) {
    ++stats_.dup_acks;
    ++dup_acks_;
    if (dup_acks_ == 3 && !in_recovery_) {
      cc_.on_triple_dup_ack(flight(), mss_);
      in_recovery_ = true;
      recover_ = snd_max_;
      retransmit_one_ = true;
      ++stats_.fast_retransmits;
    } else if (dup_acks_ > 3 && in_recovery_) {
      cc_.on_dup_ack_in_recovery(mss_);
    }
  }
  // Window update (RFC 9293 3.10.7.4).
  if (snd_wl1_ < s.sequence || (snd_wl1_ == s.sequence && snd_wl2_ <= a)) {
    snd_wnd_ = s.window;
    snd_wl1_ = s.sequence;
    snd_wl2_ = a;
    if (snd_wnd_ > 0) {
      persist_deadline_ = time::instant::max();
      persist_backoff_ = 0;
    }
  }
  // FIN acknowledged?
  const bool fin_acked = fin_sent_ && snd_una_ == data_end() + 1;
  if (fin_acked) {
    if (state_ == state::fin_wait_1)
      state_ = state::fin_wait_2;
    else if (state_ == state::closing)
      enter_time_wait(now);
    else if (state_ == state::last_ack)
      enter_closed(std::nullopt);
  }
}

void connection::process_data(const segment& s) noexcept {
  if (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2)
    return;
  std::span<const std::byte> p = s.payload;
  seq sq = s.sequence;
  const seq fin_seq = s.sequence + static_cast<std::uint32_t>(s.payload.size());
  if (!p.empty()) {
    ack_now_ = true;
    if (sq < rcv_nxt_) {
      const auto skip = static_cast<std::uint32_t>(rcv_nxt_ - sq);
      p = skip >= p.size() ? std::span<const std::byte>{} : p.subspan(skip);
      sq = rcv_nxt_;
    }
    const auto off = static_cast<std::uint32_t>(sq - rcv_nxt_);
    const std::size_t room = rx_.free();
    if (!p.empty() && off < room) {
      p = p.first(std::min(p.size(), room - off));
      if (off == 0) {
        rcv_nxt_ += static_cast<std::uint32_t>(rx_.push(p));
      } else {
        ++stats_.out_of_order;
        rx_.write_at(rx_.size() + off, p);
        range r{sq, sq + static_cast<std::uint32_t>(p.size())};
        // Merge into the range set; drop the segment's tracking if the set is full.
        bool merged = false;
        for (unsigned i = 0; i < range_count_; ++i) {
          if (r.begin <= ranges_[i].end && ranges_[i].begin <= r.end) {
            ranges_[i].begin = std::min(ranges_[i].begin, r.begin);
            ranges_[i].end = std::max(ranges_[i].end, r.end);
            merged = true;
            break;
          }
        }
        if (!merged && range_count_ < max_ranges)
          ranges_[range_count_++] = r;
      }
      // Pull in buffered out-of-order ranges that are now contiguous.
      for (bool progress = true; progress;) {
        progress = false;
        for (unsigned i = 0; i < range_count_; ++i) {
          if (ranges_[i].begin <= rcv_nxt_) {
            if (ranges_[i].end > rcv_nxt_) {
              const auto extra = static_cast<std::uint32_t>(ranges_[i].end - rcv_nxt_);
              rx_.grow(extra);
              rcv_nxt_ += extra;
            }
            ranges_[i] = ranges_[--range_count_];
            progress = true;
            break;
          }
        }
      }
    }
  }
  if (s.has(flag::fin)) {
    ack_now_ = true;
    if (fin_seq == rcv_nxt_) {
      rcv_nxt_ += 1;
      fin_received_ = true;
    } else if (fin_seq > rcv_nxt_) {
      ooo_fin_ = true;
      ooo_fin_seq_ = fin_seq;
    }
  }
  if (ooo_fin_ && !fin_received_ && ooo_fin_seq_ == rcv_nxt_) {
    rcv_nxt_ += 1;
    fin_received_ = true;
    ooo_fin_ = false;
  }
}

bool connection::on_icmp_error(io::error e, bool hard, seq quoted) noexcept {
  if (state_ == state::closed || state_ == state::time_wait)
    return false;
  if (!(snd_una_ <= quoted && quoted < snd_max_))
    return false; // RFC 5927 4.1: not a segment in flight
  if (hard && state_ == state::syn_sent) {
    enter_closed(e);
    return true;
  }
  soft_error_ = e;
  return true;
}

void connection::on_timer(time::instant now) noexcept {
  if (now >= time_wait_deadline_) {
    enter_closed(std::nullopt);
    return;
  }
  if (now >= rto_deadline_) {
    if (flight() == 0) {
      rto_deadline_ = time::instant::max();
    } else {
      ++retries_;
      const bool syn_state = state_ == state::syn_sent || state_ == state::syn_received;
      if (retries_ > (syn_state ? cfg_.max_syn_retransmissions : cfg_.max_retransmissions)) {
        if (!syn_state)
          rst_now_ = true;
        enter_closed(soft_error_.value_or(io::error::timed_out));
        return;
      }
      ++stats_.timeouts;
      cc_.on_timeout(flight(), mss_);
      in_recovery_ = false;
      dup_acks_ = 0;
      snd_nxt_ = snd_una_;
      rtt_active_ = false; // Karn
      rto_ = std::min(time::duration{rto_.ns * 2}, cfg_.rto_max);
      stats_.rto = rto_;
      rto_deadline_ = now + rto_;
    }
  }
  if (now >= persist_deadline_) {
    probe_now_ = true;
    ++persist_backoff_;
    const unsigned shift = std::min(persist_backoff_, 7u);
    persist_deadline_ =
        now + std::min(time::duration{cfg_.persist_min.ns << shift}, time::seconds(60));
  }
}

time::instant connection::next_deadline() const noexcept {
  return std::min({rto_deadline_, persist_deadline_, time_wait_deadline_});
}

outgoing connection::make(std::uint8_t flags, seq s) noexcept {
  outgoing o;
  o.seg.flags = flags;
  o.seg.sequence = s;
  if (flags & flag::ack) {
    o.seg.acknowledgment = rcv_nxt_;
  }
  o.seg.window = receive_window();
  rcv_wnd_advertised_ = o.seg.window;
  ack_now_ = false;
  ++stats_.segments_out;
  return o;
}

std::optional<outgoing> connection::next_output(time::instant now) noexcept {
  if (rst_now_) {
    rst_now_ = false;
    return make(flag::rst | flag::ack, snd_nxt_);
  }
  switch (state_) {
  case state::closed:
    return std::nullopt;
  case state::syn_sent:
  case state::syn_received:
    if (snd_nxt_ == iss_) {
      if (snd_max_ != iss_)
        ++stats_.retransmissions;
      auto o = make(state_ == state::syn_sent ? flag::syn
                                              : static_cast<std::uint8_t>(flag::syn | flag::ack),
                    iss_);
      o.seg.mss = cfg_.mss;
      o.with_mss = true;
      snd_nxt_ = iss_ + 1;
      if (snd_max_ < snd_nxt_)
        snd_max_ = snd_nxt_;
      if (!rtt_active_ && retries_ == 0) {
        rtt_active_ = true;
        rtt_seq_ = iss_;
        rtt_start_ = now;
      }
      arm_rto(now);
      return o;
    }
    if (ack_now_ && state_ == state::syn_received)
      return make(flag::ack, snd_nxt_);
    ack_now_ = false;
    return std::nullopt;
  default:
    break;
  }

  const bool sending_state = state_ == state::established || state_ == state::close_wait ||
                             state_ == state::fin_wait_1 || state_ == state::closing ||
                             state_ == state::last_ack;
  if (sending_state) {
    const seq end = data_end();
    if (retransmit_one_) {
      retransmit_one_ = false;
      if (snd_una_ < end) {
        const auto n = std::min<std::uint32_t>(static_cast<std::uint32_t>(end - snd_una_), mss_);
        auto o = make(flag::ack | flag::psh, snd_una_);
        o.payload_offset = static_cast<std::size_t>(snd_una_ - data_seq_);
        o.payload_length = n;
        ++stats_.retransmissions;
        return o;
      }
      if (fin_sent_ && snd_una_ == end) {
        ++stats_.retransmissions;
        return make(flag::fin | flag::ack, end);
      }
    }
    if (snd_nxt_ < end) {
      const std::uint32_t usable = std::min(snd_wnd_, cc_.window());
      const std::uint32_t in_flight = static_cast<std::uint32_t>(snd_nxt_ - snd_una_);
      const std::uint32_t can = usable > in_flight ? usable - in_flight : 0;
      const auto avail = static_cast<std::uint32_t>(end - snd_nxt_);
      const std::uint32_t n = std::min({avail, can, static_cast<std::uint32_t>(mss_)});
      if (n > 0) {
        const bool retransmission = snd_nxt_ < snd_max_;
        auto o =
            make(static_cast<std::uint8_t>(flag::ack | (n == avail ? flag::psh : 0)), snd_nxt_);
        o.payload_offset = static_cast<std::size_t>(snd_nxt_ - data_seq_);
        o.payload_length = n;
        if (retransmission)
          ++stats_.retransmissions;
        else if (!rtt_active_) {
          rtt_active_ = true;
          rtt_seq_ = snd_nxt_;
          rtt_start_ = now;
        }
        snd_nxt_ += n;
        if (snd_max_ < snd_nxt_)
          snd_max_ = snd_nxt_;
        arm_rto(now);
        return o;
      }
      if (snd_wnd_ == 0 && flight() == 0) {
        if (probe_now_) {
          probe_now_ = false;
          ++stats_.window_probes;
          auto o = make(flag::ack, snd_nxt_);
          o.payload_offset = static_cast<std::size_t>(snd_nxt_ - data_seq_);
          o.payload_length = 1;
          return o;
        }
        if (persist_deadline_ == time::instant::max())
          persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
      }
    }
    if (fin_queued_ && snd_nxt_ == end) {
      if (fin_sent_)
        ++stats_.retransmissions;
      fin_sent_ = true;
      auto o = make(flag::fin | flag::ack, end);
      snd_nxt_ = end + 1;
      if (snd_max_ < snd_nxt_)
        snd_max_ = snd_nxt_;
      arm_rto(now);
      return o;
    }
  }
  if (ack_now_)
    return make(flag::ack, snd_nxt_);
  return std::nullopt;
}

void connection::copy_payload(const outgoing& o, std::span<std::byte> out) const noexcept {
  tx_.peek(o.payload_offset, out.first(o.payload_length));
}

std::size_t connection::read(std::span<std::byte> out) noexcept {
  const std::size_t n = rx_.peek(0, out);
  rx_.consume(n);
  if (n && (state_ == state::established || state_ == state::fin_wait_1 ||
            state_ == state::fin_wait_2)) {
    const std::uint16_t w = receive_window();
    const std::uint32_t threshold =
        std::min<std::uint32_t>(mss_, static_cast<std::uint32_t>(rx_.capacity() / 2));
    if (w >= rcv_wnd_advertised_ + threshold)
      ack_now_ = true; // window update (receiver-side SWS avoidance, RFC 9293 3.8.6.2.2)
  }
  return n;
}

std::size_t connection::write(std::span<const std::byte> in) noexcept {
  if (!can_write())
    return 0;
  return tx_.push(in);
}

void connection::shutdown_write() noexcept {
  if (fin_queued_)
    return;
  fin_queued_ = true;
  switch (state_) {
  case state::established:
    state_ = state::fin_wait_1;
    break;
  case state::close_wait:
    state_ = state::last_ack;
    break;
  case state::syn_sent:
    enter_closed(std::nullopt);
    break;
  default:
    break;
  }
}

void connection::abort() noexcept {
  const bool synchronized =
      state_ != state::closed && state_ != state::syn_sent && state_ != state::time_wait;
  enter_closed(io::error::connection_aborted);
  rst_now_ = synchronized;
  rx_.clear();
  tx_.clear();
}

} // namespace vtr::tcp
