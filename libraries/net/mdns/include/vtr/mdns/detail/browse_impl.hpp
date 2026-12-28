// The bodies of mdns::browse_table's member functions (vtr/mdns/browse.hpp, which declares
// them with their contracts and includes this at its end): its tables, and the news. What is
// heard is in browse_heard.hpp, what is asked in browse_asks.hpp.
//
// A bare section number in this file, such as "(7.1)", is RFC 6762's.
#pragma once

#include <algorithm>
#include <cstring>
#include <new>
#include <vtr/mdns/browse.hpp> // IWYU pragma: keep
#include <vtr/mdns/shown_text.hpp>

namespace vtr::mdns {

template <alloc::allocator Memory, class Note>
browse_table<Memory, Note>::browse_table(const browse_config& c, time::instant now, Memory memory)
    : most_(c.most), ipv6_(c.ipv6), texts_(c.texts), names_key_(random::derive(c.seed, 1)),
      rng_(c.seed), memory_(memory) {
  if (!c.valid()) {
    if (c.most != 0)
      vtr::raise<vtr::invalid_argument>(text_error::service_type);
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  }
  for (std::size_t i = 0; i < c.type.size(); ++i) {
    char text[32]; // a valid type has 21 bytes at most
    const std::size_t n = std::strlen(c.type.types[i]);
    std::memcpy(text, c.type.types[i], n);
    std::memcpy(text + n, ".local", 7);
    dns::name name;
    name.assign(text);
    std::memcpy(types_[i].wire.data(), name.bytes, name.size);
    types_[i].size = static_cast<std::uint8_t>(name.size);
  }
  ask_anew(now);
}

template <alloc::allocator Memory, class Note>
browse_table<Memory, Note>::~browse_table() {
  while (first_ != nullptr)
    drop(first_);
}

template <alloc::allocator Memory, class Note>
template <class T>
T* browse_table<Memory, Note>::make() noexcept {
  void* const block = detail::take_block(memory_, sizeof(T), alignof(T));
  if (block == nullptr) {
    ++stats_.no_memory;
    return nullptr;
  }
  return ::new (block) T{};
}

// ---------------------------------------------------------------- names

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::find(std::span<const std::uint8_t> label,
                                      std::size_t type) noexcept -> service* {
  // Services of one label have one hash, whatever their types are: these are four at most.
  return services_.find(name_hash(names_key_, label), [&](const service& s) {
    return s.type == type && same_name({s.label + 1, s.label[0]}, label);
  });
}

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::find_host(std::span<const std::uint8_t> name,
                                           std::uint64_t hash) noexcept -> host* {
  return hosts_.find(hash,
                     [&](const host& h) { return same_name(detail::bytes_of(h.name), name); });
}

template <alloc::allocator Memory, class Note>
dns::name browse_table<Memory, Note>::name_of(const type_state& t) const noexcept {
  dns::name out;
  std::memcpy(out.bytes, t.wire.data(), t.size);
  out.size = t.size;
  return out;
}

template <alloc::allocator Memory, class Note>
dns::name browse_table<Memory, Note>::name_of(const service& s) const noexcept {
  dns::name out;
  const type_state& type = types_[s.type];
  const std::size_t label = 1u + s.label[0];
  std::memcpy(out.bytes, s.label, label);
  std::memcpy(out.bytes + label, type.wire.data(), type.size);
  out.size = label + type.size;
  return out;
}

template <alloc::allocator Memory, class Note>
std::size_t browse_table<Memory, Note>::type_of(std::span<const std::uint8_t> name) const noexcept {
  for (std::size_t i = 0; i < types_.size(); ++i)
    if (types_[i].size != 0 && same_name(name, std::span(types_[i].wire.data(), types_[i].size)))
      return i;
  return types_.size();
}

template <alloc::allocator Memory, class Note>
std::size_t browse_table<Memory, Note>::type_of_instance(const dns::name& name) const noexcept {
  const std::size_t label = 1u + name.bytes[0];
  if (name.bytes[0] == 0 || name.size <= label)
    return types_.size();
  return type_of({name.bytes + label, name.size - label});
}

// ---------------------------------------------------------------- services, hosts and senders

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::make_room(const detail::sender& from, time::instant now) noexcept {
  // A sender that has its share gets only a place that it has already.
  const bool share_used = from.services >= (std::size_t{most_} + 1) / 2;
  service *oldest = nullptr, *oldest_of_crowd = nullptr, *newest_of_crowd = nullptr;
  for (service* s = first_; s != nullptr; s = s->after) {
    if (s->ended || s->kept)
      continue;
    const bool crowd = s->from->services > most_ / 2 && s->from->services >= from.services + 2;
    if (!s->told && !s->whole(now)) {
      if ((!share_used || s->from == &from) &&
          (oldest == nullptr || s->lacking_since < oldest->lacking_since))
        oldest = s;
      if (crowd &&
          (oldest_of_crowd == nullptr || s->lacking_since < oldest_of_crowd->lacking_since))
        oldest_of_crowd = s;
    } else if (crowd) {
      newest_of_crowd = s;
    }
  }
  if (!share_used && oldest_of_crowd != nullptr)
    oldest = oldest_of_crowd;
  if (oldest != nullptr) {
    types_[oldest->type].left_out = true;
    drop(oldest);
    ++stats_.pushed_out;
  } else if (!share_used && newest_of_crowd != nullptr) {
    push_out(*newest_of_crowd, now);
  } else {
    return false;
  }
  return true;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::push_out(service& s, time::instant now) noexcept {
  types_[s.type].left_out = true;
  ++stats_.pushed_out;
  s.ptr.until = now;
  (void)arrange(s, now); // it is over, and goes when that was told
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::keep(std::span<const std::uint8_t> label, bool kept,
                                      time::instant now) noexcept {
  for (std::size_t type = 0; type < types_.size(); ++type) {
    service* const s = find(label, type);
    if (s == nullptr || s->kept == kept)
      continue;
    s->kept = kept;
    const std::uint32_t change = kept ? std::uint32_t(-1) : 1u;
    places_ += change;
    s->from->services += s->ended ? 0 : change;
    if (places_ > most_)
      push_out(*s, now);
  }
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::ask_who_was_left_out(time::instant now) noexcept {
  for (type_state& t : types_)
    if (std::exchange(t.left_out, false)) {
      const time::instant ask =
          std::max(now + between_ms(20, 120), t.asked + time::seconds(1)); // (5.2)
      t.ask_at = std::min(t.ask_at, ask);
      t.wait = time::seconds(1);
    }
}

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::no_memory_for(std::size_t type, time::instant now) noexcept
    -> service* {
  type_state& t = types_[type];
  ++stats_.left_out;
  t.again_at = std::min(t.again_at, now + t.retry);
  t.retry = std::min(t.retry * 2, time::seconds(3600));
  return nullptr;
}

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::enter_sender(const io::ipv6_address& from) noexcept
    -> detail::sender* {
  const std::uint64_t hash = detail::hash_of(names_key_, from);
  detail::sender* who =
      senders_.find(hash, [&](const detail::sender& s) { return s.address == from; });
  if (who == nullptr) {
    who = make<detail::sender>();
    if (who == nullptr)
      return nullptr;
    who->address = from;
    who->hash = hash;
    senders_.insert(*who);
  }
  ++who->users;
  return who;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::leave_sender(detail::sender* who) noexcept {
  if (--who->users != 0)
    return;
  senders_.erase(*who);
  give_back(who);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::offered_by(service& s, const io::ipv6_address& from) noexcept {
  if (s.from->address == from)
    return;
  detail::sender* const who = enter_sender(from);
  if (who == nullptr)
    return; // it stays with the one before
  if (!s.ended && !s.kept) {
    --s.from->services;
    ++who->services;
  }
  leave_sender(std::exchange(s.from, who));
}

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::new_service(std::span<const std::uint8_t> label, std::size_t type,
                                             const io::ipv6_address& from, bool kept,
                                             time::instant now) noexcept -> service* {
  detail::sender* const who = enter_sender(from); // it stays, whoever makes room
  if (who == nullptr)
    return no_memory_for(type, now);
  const bool no_place = !kept && places_ >= most_ && !make_room(*who, now);
  service* const s = no_place ? nullptr : make<service>();
  if (s == nullptr) {
    leave_sender(who);
    if (!no_place)
      return no_memory_for(type, now);
    ++stats_.left_out;
    types_[type].left_out = true;
    return nullptr;
  }
  types_[type].retry = time::seconds(1);
  s->from = who;
  s->kept = kept;
  who->services += kept ? 0 : 1;
  places_ += kept ? 0 : 1;
  s->hash = name_hash(names_key_, label);
  s->type = static_cast<std::uint8_t>(type);
  s->text_by = texts_ ? time::instant::max() : time::instant{};
  s->lacking_since = now;
  s->label[0] = static_cast<std::uint8_t>(label.size());
  std::memcpy(s->label + 1, label.data(), label.size());
  services_.insert(*s);
  s->before = last_;
  (last_ == nullptr ? first_ : last_->after) = s;
  last_ = s;
  ++count_;
  return s;
}

template <alloc::allocator Memory, class Note>
bool browse_table<Memory, Note>::move_to(service& s, const dns::name& name) noexcept {
  const std::span<const std::uint8_t> bytes = detail::bytes_of(name);
  if (s.at != nullptr && same_name(detail::bytes_of(s.at->name), bytes))
    return true;
  const std::uint64_t hash = name_hash(names_key_, bytes);
  host* h = find_host(bytes, hash);
  if (h == nullptr) {
    h = make<host>();
    if (h == nullptr)
      return false;
    h->is_host = true;
    h->name = name;
    h->from = s.from;
    ++h->from->users;
    h->hash = hash;
    hosts_.insert(*h);
  }
  leave_host(s);
  s.at = h;
  h->services.push_back(s);
  s.host_new = true;
  return true;
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::leave_host(service& s) noexcept {
  host* const h = std::exchange(s.at, nullptr);
  if (h == nullptr)
    return;
  h->services.erase(s);
  h->wanted -= std::exchange(s.wants_host, false) ? 1u : 0u;
  if (!h->services.empty())
    return;
  if (h->by_time::armed())
    times_.erase(static_cast<detail::by_time&>(*h));
  if (h->by_order::armed())
    asks_.erase(static_cast<detail::by_order&>(*h));
  while (h->addresses != nullptr)
    give_back(std::exchange(h->addresses, h->addresses->next));
  hosts_.erase(*h);
  leave_sender(h->from);
  give_back(h);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::drop(service* s) noexcept {
  if (known_next_ == s)
    known_next_ = s->after;
  if (s->by_time::armed())
    times_.erase(static_cast<detail::by_time&>(*s));
  if (s->by_order::armed())
    asks_.erase(static_cast<detail::by_order&>(*s));
  if (s->in_changed::linked())
    changed_.erase(*s);
  services_.erase(*s);
  leave_host(*s);
  end(*s);
  leave_sender(s->from);
  (s->before == nullptr ? first_ : s->before->after) = s->after;
  (s->after == nullptr ? last_ : s->after->before) = s->before;
  --count_;
  places_ -= s->kept ? 0 : 1;
  if (s->text_data != nullptr)
    detail::give_block(memory_, s->text_data, s->text_size, 1);
  give_back(s);
}

template <alloc::allocator Memory, class Note>
void browse_table<Memory, Note>::doubt(time::instant now, time::duration rest) noexcept {
  // What the answers to the question for the type do not bring by themselves is asked for once,
  // after the time that they take; that question is for the pointer.
  const time::instant ask = now + time::seconds(1) + between_ms(20, 120),
                      never = time::instant::max();
  for (service* s = first_; s != nullptr;) {
    service* const next = s->after;
    if (host* const h = s->at; h != nullptr && &h->services.front() == s) { // each host once
      h->ask_at = {never, never};
      h->parts[0].none_until = h->parts[1].none_until = {};
      h->rest_asked = 0;
      for (host_address* a = h->addresses; a != nullptr; a = a->next) {
        a->life.doubt(now, rest, never);
        h->ask_at[a->address.is_v4_mapped() ? 0 : 1] = ask;
      }
      arrange(*h, now);
    }
    s->parts[0].none_until = s->parts[1].none_until = {};
    s->ptr.doubt(now, rest, never);
    s->srv.doubt(now, rest, s->port == 0 ? never : ask);
    s->said.doubt(now, rest, s->port == 0 ? never : ask);
    (void)arrange(*s, now);
    s = next;
  }
}

// ---------------------------------------------------------------- news

template <alloc::allocator Memory, class Note>
template <class Visit>
bool browse_table<Memory, Note>::take_change(time::instant now, Visit visit) noexcept {
  catch_up(now);
  if (changed_.empty())
    return false;
  service& s = *changed_.pop_front();
  s.told = s.whole(now);
  visit(s.note, s.told);
  if (!s.told && !s.ptr.alive(now))
    drop_ended(&s, now);
  return true;
}

template <alloc::allocator Memory, class Note>
std::optional<service_view> browse_table<Memory, Note>::view(const Note& note,
                                                             time::instant now) noexcept {
  const auto& s = static_cast<const service&>(reinterpret_cast<const noted&>(note));
  if (!s.whole(now))
    return std::nullopt;
  return service_view{.label = {s.label + 1, s.label[0]},
                      .host = s.at->name,
                      .port = s.port,
                      .type = s.type,
                      .text = s.text(),
                      .from = s.from->address,
                      .addresses = s.at->addresses,
                      .now = now};
}

template <alloc::allocator Memory, class Note>
std::optional<service_news> browse_table<Memory, Note>::take_news(time::instant now) noexcept {
  catch_up(now);
  while (service* const s = changed_.pop_front()) {
    const bool there = s->whole(now), knew = std::exchange(s->told, there);
    if (!there) {
      std::optional<service_news> news;
      if (knew)
        news = news_of(*s, service_change::gone, now);
      if (!s->ptr.alive(now))
        drop_ended(s, now);
      if (news)
        return news;
      continue;
    }
    const host_addresses at = first_addresses(s->at, now);
    const bool moved = s->host_new || s->text_new || at != s->told_at || s->port != s->told_port;
    s->host_new = s->text_new = false;
    s->told_at = at;
    s->told_port = s->port;
    if (!knew || moved)
      return news_of(*s, knew ? service_change::moved : service_change::came, now);
  }
  return std::nullopt;
}

template <alloc::allocator Memory, class Note>
auto browse_table<Memory, Note>::first_addresses(const host* h, time::instant now) noexcept
    -> host_addresses {
  host_addresses out;
  // One that is about to end counts when its host has no other of its kind.
  for (const bool leaving : {false, true})
    for (const host_address* a = h->addresses; a != nullptr; a = a->next) {
      if (!a->life.alive(now) || a->life.leaving != leaving)
        continue;
      if (a->address.is_v4_mapped()) {
        if (out.four.is_any())
          out.four = a->address.v4();
      } else if (auto& held = a->address.is_link_local() ? out.link_local : out.six;
                 held.is_any()) {
        held = a->address;
      }
    }
  return out;
}

template <alloc::allocator Memory, class Note>
service_news browse_table<Memory, Note>::news_of(const service& s, service_change what,
                                                 time::instant now) noexcept {
  service_news out;
  const bool gone = what == service_change::gone;
  const host_addresses at = gone ? s.told_at : first_addresses(s.at, now);
  out.what = what;
  out.port = gone ? s.told_port : s.port;
  out.address = at.four;
  out.address6 = at.six;
  out.link_local = at.link_local;
  out.label_size = s.label[0];
  std::memcpy(out.label_bytes.data(), s.label + 1, s.label[0]);
  shown_text({s.label + 1, s.label[0]}, out.name);
  if (s.at != nullptr)
    shown_name(s.at->name, out.host);
  return out;
}

} // namespace vtr::mdns
