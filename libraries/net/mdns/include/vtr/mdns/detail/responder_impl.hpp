// The bodies of mdns::responder's member functions for setup, probing, announcing and the
// records written (vtr/mdns/responder.hpp, which declares them with their contracts); a
// received message and its answer are in detail/responder_answer.hpp. Part of
// responder.hpp, which includes it after the class; included first, it includes
// responder.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/mdns/responder.hpp> // IWYU pragma: keep

namespace vtr::mdns {

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::set_services(
    std::span<const service> list) noexcept
  requires(with_services)
{
  if (svc_.running) // the old records would go without goodbyes, the new ones unprobed
    return false;
  svc_.n = 0;
  if (list.size() > MaxServices)
    return false;
  for (std::size_t i = 0; i < list.size(); ++i) {
    detail::service_entry& e = svc_.s[i];
    e = {};
    e.def = &list[i];
    if (!list[i].instance || !list[i].type || !valid_service_type(list[i].type) ||
        !valid_txt(list[i].txt))
      return false; // the label's length is checked by build_instance
    char t[32];
    const std::size_t tl = std::strlen(list[i].type); // at most 21 (valid_service_type)
    std::memcpy(t, list[i].type, tl);
    std::memcpy(t + tl, ".local", 7);
    if (!e.type_name.assign(t))
      return false;
    e.lists_type = true;
    for (std::size_t j = 0; j < i; ++j)
      if (equal(svc_.s[j].type_name, e.type_name))
        e.lists_type = false;
    const std::size_t il = std::strlen(list[i].instance);
    if (il >= sizeof e.label)
      return false;
    for (std::size_t k = 0; k < il; ++k) { // no ASCII control characters (RFC 6763 4.1.1)
      const auto c = static_cast<unsigned char>(list[i].instance[k]);
      if (c < 0x20 || c == 0x7f)
        return false;
    }
    std::memcpy(e.label, list[i].instance, il + 1);
    if (!build_instance(e))
      return false;
  }
  if (message_size(list) > message_room()) // its name could never be probed for
    return false;
  svc_.n = list.size();
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void>
responder<Socket, Timers, Observer, Frames, MaxServices>::run(io::cancel_token stop) {
  time::instant next = timers_->now();
  // The one receive buffer, held for the whole run and reused after each message (handle()
  // only reads it), so the receive loop never takes from the pool and never finds it dry
  // (decision 0124). None to be had at start: out of memory, run() returns at once
  // (counted in no_buffer).
  vtr::lease rx = label_[0] != '\0' ? pool_->try_acquire() : vtr::lease{};
  if (rx.empty()) {
    if (label_[0] != '\0')
      ++stats_.no_buffer;
    co_return;
  }
  const std::uint32_t rx_headroom = rx.headroom();
  // One block for the frame of every step below, one at a time (decision 0040).
  step_frames frames(frames_.get());
  const run_end at_end(*this);
  set_hops();
  // Nothing of an earlier run counts: the name may be another host's by now, so the address is
  // probed for and announced as a new one is. (An answer planned in it goes with the first.)
  address_ = {};
  set_state(state::waiting_address);
  while (!stop.requested() && label_[0] != '\0') { // no label: an invalid hostname
    if constexpr (agrees_names)
      if (const moved_names moved = names_moved(); moved.any) {
        if (announced_)
          co_await own_frame(goodbye(std::allocator_arg, frames, moved.records, moved.services));
        next = take_names(moved, next);
      }
    const address_set a = read_addresses();
    if (std::exchange(relink_, false) && a == address_ && !a.empty())
      next = ask_again();
    if (a != address_) {
      if constexpr (observes_addresses)
        report_addresses(address_, a);
      // A changed address replaces the old in caches through the cache-flush bit of the
      // announcements, so a goodbye is sent only for a type whose records all go away
      // (8.4): every record when the interface loses its last address.
      if (announced_) {
        const mask gone = lost_types(a);
        if (gone != 0)
          co_await own_frame(
              goodbye(std::allocator_arg, frames, gone, a.empty() ? all_services() : 0));
      }
      next = begin_with(a);
    }
    const time::instant now = timers_->now();
    if (deferred_.active && now >= deferred_.at) {
      co_await own_frame(send_deferred(std::allocator_arg, frames, now));
      continue;
    }
    if (now >= next) {
      if constexpr (observes_waits)
        observer_.waited();
      next = act(now);
      if (pending_ != pending::none)
        co_await own_frame(send_pending(std::allocator_arg, frames));
      if constexpr (observes_waits)
        tell_probe_wait(next);
      continue;
    }
    if constexpr (shares_computer)
      if (guest_asks(now, next)) {
        co_await own_frame(ask_holder(std::allocator_arg, frames));
        continue;
      }
    // Wait for a packet, the next action, address_changed(), or a periodic address check.
    const time::instant until = wake_time(next, now);
    io::linked_cancel_source src(stop);
    std::optional<typename Timers::deadline> dl;
    if (until != time::instant::max())
      dl.emplace(*timers_, src.source(), until);
    rx.clear(rx_headroom);
    wake_ = &src.source();
    auto got = co_await sock_->receive_from(std::move(rx), src.token());
    wake_ = nullptr;
    rx = std::move(got.buffer);
    if (awoke() && got.status)
      continue;
    if (!got.status) {
      // The deadline or stop cancels the receive; any other failure is not a timeout and
      // waits out the same time, so a broken socket cannot spin the loop.
      if (got.status.error() != io::error::canceled) {
        ++stats_.receive_errors;
        co_await io::pause_until(*timers_, until, stop);
      }
      // A failure the socket threw gave the lease back to the pool as it unwound
      // (completion.hpp): the next receive takes one again, and with none the run ends
      // as it does at start.
      if (rx.empty() && !stop.requested()) {
        rx = pool_->try_acquire();
        if (rx.empty()) {
          ++stats_.no_buffer;
          break;
        }
      }
      continue;
    }
    VTR_ASSERT(!rx.empty()); // a completed receive gives its lease back (completion.hpp)
    ++stats_.received;
    if constexpr (shares_computer) {
      if (own_message(rx.bytes(), got.status->source, next))
        continue;
    } else if (from_self(got.status->source)) {
      continue; // our own multicast looped back (a local querier uses another port)
    }
    if constexpr (observes_messages)
      if (is_for_querier(rx.bytes(), got.status->source, got.status->destination))
        observer_.heard(rx.bytes(), got.status->source);
    const verdict means = co_await own_frame(handle(std::allocator_arg, frames, rx.bytes(),
                                                    got.status->source, got.status->destination));
    // No conflict is judged with old addresses: another program of this computer may know a new
    // one before we do. The next turn starts anew with it.
    if constexpr (shares_computer)
      if (means != verdict::none && read_addresses() != address_)
        continue;
    switch (means) {
    case verdict::rename: // a response defends the name while we probe it
      ++stats_.conflicts;
      if (announced_)
        co_await own_frame(
            goodbye(std::allocator_arg, frames, records_of(announced_set_), announced_services_));
      set_label(++rename_);
      begin_host();
      next = probe_after(cfg_.conflict_wait);
      break;
    case verdict::rename_service: // a response defends an instance name while we probe it
      ++stats_.conflicts;
      if constexpr (with_services) {
        const std::size_t s = conflict_service_;
        const svc_mask its = service_bits(s) & announced_services_;
        if (announced_ && its != 0)
          co_await own_frame(goodbye(std::allocator_arg, frames, 0, its));
        announced_services_ &= ~its;
        ++stats_.service_renames;
        rename_service(svc_.s[s]);
      }
      next = probe_after(cfg_.conflict_wait);
      break;
    default:
      next = keep_names(means, next);
      break;
    }
  }
  rx.reset(); // back to the pool before the goodbyes take theirs
  if (announced_)
    co_await own_frame(
        goodbye(std::allocator_arg, frames, records_of(announced_set_), announced_services_));
  if constexpr (shares_computer)
    announced_ = false; // also when a guest took only its services back
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
time::instant responder<Socket, Timers, Observer, Frames, MaxServices>::begin_with(
    const address_set& a) noexcept {
  deferred_.active = false;
  // Who has the computer's own name and gets another address has it still.
  const bool holds = !address_.empty() && !guest();
  address_ = a;
  if (holds || a.empty())
    leave_guest();
  else
    begin_host();
  set_state(a.empty() ? state::waiting_address : state::probing);
  step_ = 0;
  return timers_->now() + first_probe_delay();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
time::instant responder<Socket, Timers, Observer, Frames, MaxServices>::wake_time(
    time::instant next, time::instant now) const noexcept {
  time::instant until = next;
  if constexpr (shares_computer)
    if (guest())
      until = std::min(until, guest_.due);
  if (cfg_.address_poll > time::duration::zero())
    until = std::min(until, now + cfg_.address_poll);
  if (deferred_.active)
    until = std::min(until, deferred_.at);
  return until;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
time::instant
responder<Socket, Timers, Observer, Frames, MaxServices>::keep_names(verdict means,
                                                                     time::instant next) noexcept {
  switch (means) {
  case verdict::reprobe: // conflict after probing: probe the same names again (9)
    ++stats_.conflicts;
    ++stats_.reprobes;
    return probe_after({});
  case verdict::defer: // lost a simultaneous-probe tie-break (8.2)
    ++stats_.tiebreaks_lost;
    return probe_after(cfg_.tiebreak_wait);
  case verdict::announce: // caches would drop a record of ours early (6.6)
    ++stats_.refreshed;
    announcements_owed_ = 2;
    return std::min(next, timers_->now()); // act() waits for the second since the last one
  case verdict::none:
  case verdict::rename: // these two are run()'s: they send
  case verdict::rename_service:
    break;
  }
  return next;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::service_bits(
    std::size_t s) const noexcept -> svc_mask {
  if constexpr (with_services) {
    svc_mask m = svc_bit(s, svc_ptr) | svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
    if (svc_.s[s].lists_type)
      m |= svc_bit(s, svc_enum);
    return m;
  } else {
    (void)s;
    return 0;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::all_services() const noexcept
    -> svc_mask {
  svc_mask m = 0;
  if constexpr (with_services)
    for (std::size_t s = 0; s < svc_.n; ++s)
      m |= service_bits(s);
  return m;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::read_addresses() noexcept
    -> address_set {
  address_set s{};
  if (addr_fn_)
    s.v4 = addr_fn_(addr_ctx_);
  if constexpr (dual_stack) {
    if (v6_.addresses) {
      std::array<io::ipv6_address, max_ipv6_addresses> got{};
      const std::size_t n = std::min(v6_.addresses(addr_ctx_, got), got.size());
      // Keep this four-element range explicit: GCC 14's inlined introsort reports bounds here.
      for (std::size_t i = 1; i < n; ++i) {
        const io::ipv6_address a = got[i];
        std::size_t j = i;
        while (j > 0 && a < got[j - 1]) {
          got[j] = got[j - 1];
          --j;
        }
        got[j] = a;
      }
      for (std::size_t i = 0; i < n; ++i)
        if (!got[i].is_any() && (s.n6 == 0 || s.v6[s.n6 - 1] != got[i]))
          s.v6[s.n6++] = got[i];
    }
  }
  return s;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::report_addresses(
    const address_set& old, const address_set& now) noexcept {
  address_change change{};
  change.now.v4 = now.v4;
  if (now.v4 != old.v4) {
    change.added.v4 = now.v4; // unspecified (none) when the address went
    change.lost.v4 = old.v4;
  }
  [[maybe_unused]] std::array<io::ipv6_address, dual_stack ? max_ipv6_addresses : 0> added{},
      lost{};
  if constexpr (dual_stack) {
    const auto holds = [](const address_set& s, const io::ipv6_address& a) {
      return std::find(s.v6.begin(), s.v6.begin() + s.n6, a) != s.v6.begin() + s.n6;
    };
    std::size_t n_added = 0, n_lost = 0;
    for (std::size_t i = 0; i < now.n6; ++i)
      if (!holds(old, now.v6[i]))
        added[n_added++] = now.v6[i];
    for (std::size_t i = 0; i < old.n6; ++i)
      if (!holds(now, old.v6[i]))
        lost[n_lost++] = old.v6[i];
    change.now.v6 = std::span<const io::ipv6_address>(now.v6.data(), now.n6);
    change.added.v6 = std::span<const io::ipv6_address>(added.data(), n_added);
    change.lost.v6 = std::span<const io::ipv6_address>(lost.data(), n_lost);
  }
  observer_.addresses_changed(change, label_);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::lost_types(
    const address_set& next) const noexcept -> mask {
  const mask had = records_of(announced_set_), now = records_of(next);
  mask gone = 0;
  if ((had & a_bit) && !(now & a_bit))
    gone |= a_bit;
  if ((had & aaaa_bits) && !(now & aaaa_bits))
    gone |= had & aaaa_bits;
  return gone;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::from_self(
    const endpoint& from) const noexcept {
  if (from.port() != port || address_.empty())
    return false;
  if constexpr (dual_stack) {
    if (from.address().is_v4_mapped())
      return !address_.v4.is_any() && from.address().v4() == address_.v4;
    return find6(from.address().bytes.data(), 16) >= 0;
  } else {
    return from.address() == address_.v4;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::on_link(
    const address_type& a) const noexcept {
  if constexpr (dual_stack) {
    if (a.is_v4_mapped())
      return !cfg_.on_link || cfg_.on_link(addr_ctx_, a.v4());
    return a.is_link_local() || !v6_.on_link || v6_.on_link(addr_ctx_, a);
  } else {
    return !cfg_.on_link || cfg_.on_link(addr_ctx_, a);
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
int responder<Socket, Timers, Observer, Frames, MaxServices>::find6(
    const void* rdata, std::size_t size) const noexcept {
  if constexpr (dual_stack) {
    if (size == 16)
      for (unsigned i = 0; i < address_.n6; ++i)
        if (std::memcmp(address_.v6[i].bytes.data(), rdata, 16) == 0)
          return static_cast<int>(i);
  }
  (void)rdata;
  (void)size;
  return -1;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::ours(
    const dns::reader::record& rr) const noexcept -> std::optional<mask> {
  if (rr.type == dns::type_a) {
    if (address_.v4.is_any())
      return mask{0};
    if (rr.rdata.size() == 4 && load_be32(rr.rdata.data()) == address_.v4.value)
      return a_bit;
    return std::nullopt;
  }
  if constexpr (dual_stack) {
    if (rr.type == dns::type_aaaa) {
      if (address_.n6 == 0)
        return mask{0};
      const int i = find6(rr.rdata.data(), rr.rdata.size());
      if (i >= 0)
        return static_cast<mask>(2u << i);
      return std::nullopt;
    }
  }
  return mask{0};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::set_label(unsigned n) noexcept {
  if (!valid_hostname(cfg_.hostname))
    return;
  std::size_t i = std::strlen(cfg_.hostname);
  std::memcpy(label_, cfg_.hostname, i);
  if (n > 0) {
    label_[i++] = '-';
    i += charconv::format_integer(std::uint64_t{n} + 1,
                                  std::span<char>(label_ + i, sizeof label_ - 1 - i));
  }
  label_[i] = '\0';
  char full[72];
  std::memcpy(full, label_, i);
  std::memcpy(full + i, ".local", 7);
  name_.assign(full);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::size_t responder<Socket, Timers, Observer, Frames, MaxServices>::message_size(
    const dns::name& hostname, std::span<const service> list) noexcept
  requires(with_services)
{
  const std::size_t host = hostname.size + 8; // a rename adds "-N"
  std::size_t need = host_probe_size(host, true, dual_stack ? max_ipv6_addresses : 0);
  for (const service& s : list) {
    const std::size_t type = s.type ? std::strlen(s.type) + 8 : 0; // with .local, as sent
    // The label at its longest: a rename appends " (N)" (rename_service, up to 63 bytes).
    const std::size_t label = s.instance ? std::strlen(s.instance) : 0;
    const std::size_t inst = 1 + std::min<std::size_t>(63, label + 13) + type;
    // No single record is larger with its question: not a PTR, nor an NSEC (its name twice).
    need = std::max(need, service_probe_size(inst, host, std::max<std::size_t>(1, s.txt.size())));
  }
  return header_size + need;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::size_t responder<Socket, Timers, Observer, Frames, MaxServices>::probe_until(
    std::size_t first) const noexcept
  requires(with_services)
{
  const std::size_t room = message_room();
  std::size_t size = header_size, until = first;
  for (; until <= svc_.n; ++until) {
    size += until == 0 ? host_probe_size(name_.size, !address_.v4.is_any(), count_v6(address_))
                       : service_probe_size(svc_.s[until - 1].instance.size, name_.size,
                                            txt_of(*svc_.s[until - 1].def).size());
    if (size > room && until != first) // the first one fits: set_services() has seen to it
      break;
  }
  return until;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
bool responder<Socket, Timers, Observer, Frames, MaxServices>::build_instance(
    detail::service_entry& e) noexcept {
  const std::size_t len = std::strlen(e.label);
  if (len == 0 || len > 63 || 1 + len + e.type_name.size > dns::max_name)
    return false;
  e.instance.bytes[0] = static_cast<std::uint8_t>(len);
  std::memcpy(e.instance.bytes + 1, e.label, len);
  std::memcpy(e.instance.bytes + 1 + len, e.type_name.bytes, e.type_name.size);
  e.instance.size = 1 + len + e.type_name.size;
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::rename_service(
    detail::service_entry& e) noexcept {
  ++e.renames;
  char suffix[16]; // " (" and up to 10 digits and ")"
  std::size_t k = 0;
  suffix[k++] = ' ';
  suffix[k++] = '(';
  k += charconv::format_integer(std::uint64_t{e.renames} + 1,
                                std::span<char>(suffix + k, sizeof suffix - 1 - k));
  suffix[k++] = ')';
  std::size_t base = std::strlen(e.def->instance);
  if (base + k > 63) {
    base = 63 - k;
    // Not inside a UTF-8 character (RFC 6763 4.1.1): back up over continuation bytes.
    while (base > 0 && (static_cast<unsigned char>(e.def->instance[base]) & 0xc0) == 0x80)
      --base;
  }
  std::memcpy(e.label, e.def->instance, base);
  std::memcpy(e.label + base, suffix, k);
  e.label[base + k] = '\0';
  (void)build_instance(e);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
auto responder<Socket, Timers, Observer, Frames, MaxServices>::names_moved() noexcept -> moved_names
  requires(agrees_names)
{
  moved_names moved{.any = observer_.agree(0, rename_) > rename_, .records = 0, .services = 0};
  if (moved.any)
    moved = {.any = true, .records = records_of(announced_set_), .services = announced_services_};
  else if constexpr (with_services)
    for (std::size_t s = 0; s < svc_.n; ++s)
      if (observer_.agree(s + 1, svc_.s[s].renames) > svc_.s[s].renames) {
        moved.any = true;
        moved.services |= service_bits(s) & announced_services_;
      }
  return moved;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
time::instant
responder<Socket, Timers, Observer, Frames, MaxServices>::take_names(const moved_names& moved,
                                                                     time::instant next) noexcept
  requires(agrees_names)
{
  if (const unsigned all = observer_.agree(0, rename_); all > rename_) {
    rename_ = all;
    set_label(all);
    begin_host(); // what is known was of the old name
  }
  if constexpr (with_services)
    for (std::size_t s = 0; s < svc_.n; ++s)
      if (const unsigned all = observer_.agree(s + 1, svc_.s[s].renames); all > svc_.s[s].renames) {
        svc_.s[s].renames = all - 1; // rename_service counts one
        rename_service(svc_.s[s]);
      }
  announced_services_ &= ~moved.services;
  deferred_.active = false;
  return state_ == state::waiting_address ? next : probe_after({});
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
time::instant
responder<Socket, Timers, Observer, Frames, MaxServices>::act(time::instant now) noexcept {
  pending_ = pending::none;
  switch (state_) {
  case state::waiting_address:
    return time::instant::max();
  case state::probing:
    if (step_ < cfg_.probes) {
      pending_ = pending::probe;
      ++step_;
      return now + cfg_.probe_interval;
    }
    set_state(state::announcing);
    step_ = 0;
    [[fallthrough]];
  case state::announcing:
    if (step_ >= cfg_.announcements)
      set_state(state::serving);
    [[fallthrough]];
  case state::serving:
    if (state_ == state::serving && announcements_owed_ == 0)
      break;
    // A second after our last multicast (6), which may have been an answer in between. The
    // first announcement of a name follows its probes at once.
    if (step_ > 0 && last_multicast_ + time::seconds(1) > now)
      return last_multicast_ + time::seconds(1);
    if (state_ == state::announcing)
      ++step_;
    pending_ = pending::announce;
    return now + cfg_.announce_interval;
  }
  return time::instant::max();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::write_records(
    message_writer& w, const dns::name& n, const address_set& s, mask m, std::uint16_t cls,
    std::uint32_t ttl) noexcept {
  if (m & a_bit) {
    std::byte b[4];
    store_be32(b, s.v4.value);
    w.write_record(n, dns::type_a, cls, ttl, b);
  }
  if constexpr (dual_stack) {
    for (unsigned i = 0; i < s.n6; ++i)
      if (m & (2u << i))
        w.write_record(n, dns::type_aaaa, cls, ttl, std::as_bytes(std::span(s.v6[i].bytes)));
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::size_t responder<Socket, Timers, Observer, Frames, MaxServices>::srv_rdata(
    std::byte* out, std::uint16_t p, const dns::name& host) noexcept {
  store_be16(out, 0);
  store_be16(out + 2, 0);
  store_be16(out + 4, p);
  std::memcpy(out + 6, host.bytes, host.size);
  return 6 + host.size;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
void responder<Socket, Timers, Observer, Frames, MaxServices>::write_services(
    message_writer& w, svc_mask m, bool flush, std::uint32_t ttl_cap, bool old) const noexcept {
  if constexpr (with_services) {
    const auto unique = static_cast<std::uint16_t>(dns::class_in | (flush ? cache_flush : 0));
    for (std::size_t s = 0; s < svc_.n; ++s) {
      const detail::service_entry& e = svc_.s[s];
      const dns::name& inst = old ? e.announced_instance : e.instance;
      if (m & svc_bit(s, svc_ptr))
        w.write_record(e.type_name, dns::type_ptr, dns::class_in, std::min(service_ttl, ttl_cap),
                       as_rdata(inst));
      if (m & svc_bit(s, svc_srv)) {
        std::byte b[6 + dns::max_name + 1];
        const std::size_t n = srv_rdata(b, e.def->port, old ? announced_name_ : name_);
        w.write_record(inst, dns::type_srv, unique, std::min(cfg_.ttl, ttl_cap), {b, n});
      }
      if (m & svc_bit(s, svc_txt))
        w.write_record(inst, dns::type_txt, unique, std::min(service_ttl, ttl_cap), txt_of(*e.def));
      if (m & svc_bit(s, svc_enum))
        w.write_record(svc_.enumeration, dns::type_ptr, dns::class_in,
                       std::min(service_ttl, ttl_cap), as_rdata(e.type_name));
    }
  } else {
    (void)w, (void)m, (void)flush, (void)ttl_cap, (void)old;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::span<const std::byte>
responder<Socket, Timers, Observer, Frames, MaxServices>::nsec_rdata() noexcept {
  std::memcpy(nsec_bytes_, name_.bytes, name_.size);
  std::size_t n = name_.size;
  const mask m = records_of(address_);
  const bool aaaa = (m & aaaa_bits) != 0;
  nsec_bytes_[n++] = std::byte{0};
  nsec_bytes_[n++] = std::byte{static_cast<std::uint8_t>(aaaa ? 4 : 1)};
  nsec_bytes_[n++] = std::byte{static_cast<std::uint8_t>((m & a_bit) ? 0x40 : 0)};
  if (aaaa) {
    nsec_bytes_[n++] = std::byte{0};
    nsec_bytes_[n++] = std::byte{0};
    nsec_bytes_[n++] = std::byte{0x08};
  }
  return {nsec_bytes_, n};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
std::span<const std::byte>
responder<Socket, Timers, Observer, Frames, MaxServices>::service_nsec_rdata(
    const dns::name& inst) noexcept {
  std::memcpy(nsec_bytes_, inst.bytes, inst.size);
  std::size_t n = inst.size;
  const std::uint8_t bitmap[7] = {0, 5, 0, 0, 0x80, 0, 0x40};
  for (std::uint8_t b : bitmap)
    nsec_bytes_[n++] = std::byte{b};
  return {nsec_bytes_, n};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void> responder<Socket, Timers, Observer, Frames, MaxServices>::goodbye(
    std::allocator_arg_t, step_frames&, mask gone, svc_mask services) {
  if (gone == records_of(announced_set_) && gone != 0)
    announced_ = false;
  // Only from an address we still have: 0.0.0.0 is no source for it (RFC 1122 3.2.1.3).
  const unsigned fams = announced_fams_ & families_of(read_addresses());
  if (fams == 0)
    co_return;
  ++stats_.goodbyes;
  const address_set old = announced_set_;
  const dns::name old_name = announced_name_;
  const auto n = static_cast<std::uint16_t>(count(gone) + std::popcount(services));
  auto fill = [&](message_writer& w) {
    w.write_header({0, dns::flag_qr | dns::flag_aa, 0, n, 0, 0});
    write_records(w, old_name, old, gone, dns::class_in, 0);
    write_services(w, services, false, 0, true);
  };
  co_await emit_groups(fams, fill);
  if (!announced_)
    announced_services_ = 0;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<void>
responder<Socket, Timers, Observer, Frames, MaxServices>::send_pending(std::allocator_arg_t,
                                                                       step_frames&) {
  const mask all = host_records();
  const svc_mask svcs = all_services();
  const unsigned fams = families_of(address_);
  if (pending_ == pending::probe) {
    // QU on the first probe (RFC 6762 8.1), but not where the answer may reach another program,
    // and a name would seem free that is not (15.1).
    const bool unicast_wanted = step_ == 1 && !shares_computer;
    if (unicast_wanted)
      last_qu_ = timers_->now();
    // The names that one message asks for: all without services. A name's question and all
    // the records that we propose for it are in one message, for the tie-break (8.2). A guest
    // asks for its services alone.
    std::size_t from = guest() ? 1 : 0, until = 1;
    auto fill = [&](message_writer& w) {
      const bool host = from == 0;
      const auto questions = static_cast<std::uint16_t>(until - from);
      const auto proposed_records =
          static_cast<std::uint16_t>((host ? count(all) : 0) + 2 * (questions - (host ? 1 : 0)));
      w.write_header({0, 0, questions, 0, proposed_records, 0});
      const auto qc =
          static_cast<std::uint16_t>(dns::class_in | (unicast_wanted ? unicast_response : 0));
      if (host)
        w.write_question(name_, dns::type_any, qc);
      svc_mask its = 0;
      if constexpr (with_services)
        for (std::size_t s = host ? 0 : from - 1; s + 1 < until; ++s) {
          w.write_question(svc_.s[s].instance, dns::type_any, qc);
          its |= svc_bit(s, svc_srv) | svc_bit(s, svc_txt);
        }
      if (host)
        write_records(w, name_, address_, all, dns::class_in, cfg_.ttl);
      write_services(w, its, false, ~std::uint32_t{0}, false);
    };
    bool sent = true;
    while (sent && from <= service_count()) {
      if constexpr (with_services)
        until = probe_until(from);
      sent = co_await emit_groups(fams, fill);
      from = until;
    }
    if (sent) {
      ++stats_.probes;
      if constexpr (observes_probes)
        if (!guest())
          observer_.probe_sent(step_, cfg_.probes, label_);
    } else {
      --step_;
    }
  } else if (pending_ == pending::announce) {
    const auto an = static_cast<std::uint16_t>(count(all) + std::popcount(svcs));
    auto fill = [&](message_writer& w) {
      w.write_header({0, dns::flag_qr | dns::flag_aa, 0, an, 0, 0});
      write_records(w, name_, address_, all, dns::class_in | cache_flush, cfg_.ttl);
      write_services(w, svcs, true, ~std::uint32_t{0}, false);
    };
    bool sent = true;
    if (!guest() || an != 0) // a guest without services has nothing to say
      sent = co_await emit_groups(fams, fill);
    if (sent) {
      ++stats_.announcements;
      const time::instant now = timers_->now();
      svc_plan sp{};
      if constexpr (with_services)
        sp.recs = svcs;
      for (unsigned f = 0; f < families; ++f)
        if (fams & (1u << f))
          mark_multicast(f, all, false, sp, now);
      announced_ = true;
      announced_name_ = name_;
      announced_set_ = guest() ? address_set{} : address_;
      announced_fams_ = static_cast<std::uint8_t>(fams);
      announced_services_ = svcs;
      if constexpr (with_services)
        for (std::size_t s = 0; s < svc_.n; ++s)
          svc_.s[s].announced_instance = svc_.s[s].instance;
      if (announcements_owed_ > 0)
        --announcements_owed_;
    } else if (state_ == state::announcing) {
      --step_;
    }
  }
  pending_ = pending::none;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Observer, class Frames,
          std::size_t MaxServices>
vtr::task<bool> responder<Socket, Timers, Observer, Frames, MaxServices>::emit_to(endpoint to,
                                                                                  unsigned fams,
                                                                                  filler fill) {
  bool ok = true;
  for (unsigned f = 0; f < (fams == 0 ? 1u : families); ++f) {
    if (fams != 0 && !(fams & (1u << f)))
      continue;
    [[maybe_unused]] unsigned first = 0; // the record that the next datagram begins with
    do {
      vtr::lease l = pool_->try_acquire();
      if (l.empty()) {
        ++stats_.send_failures;
        ok = false;
        break;
      }
      std::size_t size = 0; // 0: it does not fit
      if constexpr (with_services) {
        message_writer w(l.spare().first(std::min(l.spare().size(), message_room())), first);
        fill.write(fill.context, w);
        // Only a guest sends a question alone (ask_holder).
        size = w.finish() || (shares_computer && w.asks_only()) ? w.size() : 0;
        first = w.next();
      } else {
        message_writer w(l.spare());
        fill.write(fill.context, w);
        size = w.ok() ? w.size() : 0;
      }
      if (size == 0) {
        ok = false;
        break;
      }
      l.commit(static_cast<std::uint32_t>(size));
      if constexpr (shares_computer)
        observer_.sent(l.bytes());
      auto r = co_await sock_->send_to(std::move(l), fams == 0 ? to : group_of(f));
      if (!r.status) {
        ++stats_.send_failures;
        ok = false;
      }
    } while (with_services && first != 0);
  }
  co_return ok;
}

} // namespace vtr::mdns
