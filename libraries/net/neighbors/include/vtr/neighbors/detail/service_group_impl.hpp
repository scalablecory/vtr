// The bodies of vtr/neighbors/detail/service_book.hpp that make one list of all conversations:
// which services are the same, and what the program is told of them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/mdns/shown_text.hpp>
#include <vtr/neighbors/detail/service_book.hpp>

namespace vtr::net::detail {

// Upper and lower case are one in a name of the DNS (RFC 6762 16).
constexpr char lower_case(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}
constexpr bool same_name(std::string_view a, std::string_view b) noexcept {
  return std::ranges::equal(a, b, {}, lower_case, lower_case);
}

// ---------------------------------------------------------------- groups

template <alloc::allocator Memory>
std::uint64_t service_book<Memory>::hash_of(std::span<const std::uint8_t> label) const noexcept {
  std::array<std::uint8_t, 63> lower{};
  std::ranges::transform(label, lower.begin(),
                         [](std::uint8_t c) { return lower_case(static_cast<char>(c)); });
  return random::siphash13(names_key_, std::as_bytes(std::span(lower).first(label.size())));
}

template <alloc::allocator Memory>
auto service_book<Memory>::find_group(std::span<const std::uint8_t> label,
                                      std::uint64_t hash) const noexcept -> group* {
  const std::string_view name(reinterpret_cast<const char*>(label.data()), label.size());
  return groups_.find(hash, [&](const group& one) {
    const std::span<const std::uint8_t> its = one.name();
    return same_name({reinterpret_cast<const char*>(its.data()), its.size()}, name);
  });
}

template <alloc::allocator Memory>
auto service_book<Memory>::group_of(const mdns::service_view& view) noexcept -> group* {
  const std::uint64_t hash = hash_of(view.label);
  group* g = find_group(view.label, hash);
  if (g != nullptr)
    return g;
  void* const block = memory_.allocate(sizeof(group), alignof(group));
  if (block == nullptr)
    return nullptr;
  g = ::new (block) group{};
  g->hash = hash;
  std::ranges::copy(view.label, g->label.begin());
  g->label_size = static_cast<std::uint8_t>(view.label.size());
  groups_.insert(*g);
  return g;
}

template <alloc::allocator Memory>
void service_book<Memory>::visit(talk& of, sight& s, bool there, time::instant now) noexcept {
  if (!there) {
    if (s.in != nullptr)
      take_out(s);
    return;
  }
  if (s.in == nullptr) {
    const auto view = of.found.view(s, now);
    group* const g = view ? group_of(*view) : nullptr;
    if (g == nullptr) {
      refused(now);
      return;
    }
    s.from = &of;
    s.in = g;
    sight** end = &g->sights; // of two that are as good the older one counts
    while (*end != nullptr)
      end = &(*end)->next;
    *end = &s;
  }
  mark(*s.in);
}

template <alloc::allocator Memory>
void service_book<Memory>::take_out(sight& s) noexcept {
  group& g = *s.in;
  sight** at = &g.sights;
  while (*at != &s)
    at = &(*at)->next;
  *at = s.next;
  s = {};
  mark(g);
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_if_empty(group& g) noexcept {
  if (g.sights != nullptr || g.entries != nullptr)
    return;
  if (g.in_dirty::linked())
    dirty_.erase(g);
  if (g.in_waiting::linked())
    waiting_.erase(g);
  groups_.erase(g);
  give_back(&g);
}

// ---------------------------------------------------------------- which are one

template <alloc::allocator Memory>
void service_book<Memory>::look(sight& s, time::instant now) const noexcept {
  s.rank = sight::none;
  s.part = 0;
  const auto view = s.from->found.view(s, now);
  if (!view)
    return; // its time ran out just now: that is still to be told
  s.host = &view->host;
  s.port = view->port;
  s.type = view->type;
  const zone& here = *zones_[s.from->zone];
  const entry* const mine = s.belongs;
  view->each_address([&](const io::ipv6_address& address, bool leaving) {
    // An address of this link's network, IPv4 before IPv6; then one behind a router; and after all
    // of these for every type, one that is good on a link alone: on this one, or on another.
    const bool near = here.link.reaches(address);
    std::uint32_t worth = 0;
    if (address.is_v4_mapped()) {
      const io::ipv4_address four = address.v4();
      worth = near ? 0 : four.octet(0) == 169 && four.octet(1) == 254 ? 65 : 2;
    } else if (address.is_link_local()) {
      if (!is_plain_link_local(address))
        return;
      worth = 64;
    } else {
      worth = near ? 1 : 3;
    }
    // One that is about to end comes last. Of two that are as good, the one that the program knows.
    const bool stays = mine != nullptr && mine->there && mine->link == here.link.number &&
                       mine->now.address.address() == address;
    const std::uint32_t rank = (worth + s.type * 8u + (leaving ? 256u : 0u)) * 2 + (stays ? 0 : 1);
    if (rank < s.rank) {
      s.rank = rank;
      s.address = address;
    }
  });
}

template <alloc::allocator Memory>
bool service_book<Memory>::related(const sight& a, const sight& b) noexcept {
  const bool one_link = a.from->zone == b.from->zone;
  return (one_link && (a.type == b.type || a.address == b.address)) || equal(*a.host, *b.host);
}

template <alloc::allocator Memory>
unsigned service_book<Memory>::divide(group& g) noexcept {
  unsigned parts = 0;
  for (sight* first = g.sights; first != nullptr; first = first->next) {
    if (first->rank == sight::none || first->part != 0)
      continue;
    first->part = static_cast<std::uint8_t>(++parts);
    first->queue = nullptr;
    for (sight* open = first; open != nullptr;) {
      const sight& one = *open;
      open = open->queue;
      for (sight* s = g.sights; s != nullptr; s = s->next)
        if (s->rank != sight::none && s->part == 0 && related(one, *s)) {
          s->part = one.part;
          s->queue = std::exchange(open, s);
        }
    }
  }
  return parts;
}

template <alloc::allocator Memory>
bool service_book<Memory>::taken(const group& g, std::uint8_t part) noexcept {
  for (const entry* e = g.entries; e != nullptr; e = e->next)
    if (e->part == part)
      return true;
  return false;
}

template <alloc::allocator Memory>
auto service_book<Memory>::best_of(const group& g, std::uint8_t part) noexcept -> sight* {
  sight* best = nullptr;
  for (sight* s = g.sights; s != nullptr; s = s->next)
    if (s->part == part && (best == nullptr || s->rank < best->rank))
      best = s;
  return best;
}

template <alloc::allocator Memory>
std::uint8_t service_book<Memory>::part_for(const group& g, const entry& e) const noexcept {
  if (!e.there && count_ >= most_)
    return 0;
  const sight* best = nullptr;
  for (const sight* s = g.sights; s != nullptr; s = s->next)
    if (s->part != 0 && s->belongs == &e && (best == nullptr || s->rank < best->rank) &&
        !taken(g, s->part))
      best = s;
  if (best != nullptr)
    return best->part;
  // None that it was seen by is left: one at the same place is the same.
  for (const sight* s = g.sights; s != nullptr; s = s->next) {
    if (s->part == 0 || taken(g, s->part))
      continue;
    char host[dns::max_name + 1]{};
    mdns::shown_name(*s->host, host);
    if (same_name(host, e.now.host) ||
        (zones_[s->from->zone]->link.number == e.link && s->address == e.now.address.address()))
      return s->part;
  }
  return 0;
}

template <alloc::allocator Memory>
void service_book<Memory>::arrange(group& g, time::instant now) noexcept {
  for (sight* s = g.sights; s != nullptr; s = s->next)
    look(*s, now);
  const unsigned parts = divide(g);
  for (entry* e = g.entries; e != nullptr; e = e->next)
    e->part = 0;
  // Those that the program knows go on before those that it was not told of.
  for (const bool told : {true, false})
    for (entry* e = g.entries; e != nullptr; e = e->next)
      if (e->told == told) {
        e->part = part_for(g, *e);
        if (e->part != 0 && !std::exchange(e->there, true))
          ++count_;
      }
  for (entry* e = g.entries; e != nullptr;) {
    entry* const next = e->next;
    if (e->part == 0 && e->there) {
      goes(*e, now);
      ask_who_was_left_out(now); // a place is free
    }
    e = next;
  }
  for (unsigned i = 1; i <= parts; ++i) {
    const auto part = static_cast<std::uint8_t>(i);
    entry* mine = g.entries;
    while (mine != nullptr && mine->part != part)
      mine = mine->next;
    if (mine == nullptr)
      mine = new_entry(g, part, now);
    bool counted = false;
    for (sight* s = g.sights; s != nullptr; s = s->next)
      if (s->part == part) {
        s->belongs = mine;
        counted = counted || s->left_out;
        s->left_out = mine == nullptr;
      }
    if (mine != nullptr)
      settle(*mine, *best_of(g, part), now);
    else
      past_.left_out += counted ? 0 : 1;
  }
  bool left_out = false; // also one whose place a later one of this very group has taken
  for (const sight* s = g.sights; s != nullptr; s = s->next)
    left_out = left_out || (s->part != 0 && s->belongs == nullptr);
  const bool no_memory = left_out && count_ < most_; // that is asked for again
  if (left_out && !no_memory && !g.in_waiting::linked())
    waiting_.push_back(g); // it may stay there without need: then its turn changes nothing
  keep_known(g, no_memory, now);
  // Who keeps a list by names loses this one with the other that went: it is told again after that.
  bool one_went = false;
  for (const entry* e = g.entries; e != nullptr; e = e->next)
    one_went = one_went || (!e->there && e->told);
  if (one_went)
    for (entry* e = g.entries; e != nullptr; e = e->next)
      if (e->there) {
        e->changed = e->told;
        tell(*e, now);
      }
  drop_if_empty(g);
}

// ---------------------------------------------------------------- the program's list

template <alloc::allocator Memory>
bool service_book<Memory>::make_room(const io::ipv6_address& from, time::instant now) noexcept {
  std::uint32_t mine = 0, votes = 0, its = 0;
  const io::ipv6_address* crowd = nullptr; // whoever has more than half is this one
  for (const entry& e : entries_) {
    if (!e.there)
      continue;
    mine += e.from == from ? 1 : 0;
    if (votes == 0)
      crowd = &e.from;
    votes += e.from == *crowd ? 1u : std::uint32_t(-1);
  }
  entry* newest = nullptr;
  for (entry& e : entries_)
    if (e.there && e.from == *crowd) {
      ++its;
      newest = &e;
    }
  if (newest == nullptr || its <= most_ / 2 || its < mine + 2)
    return false;
  group& g = *newest->in;
  for (sight* s = g.sights; s != nullptr; s = s->next)
    if (s->belongs == newest)
      s->belongs = nullptr;
  if (!g.in_waiting::linked())
    waiting_.push_back(g);
  mark(g); // others in it are told again after its end
  goes(*newest, now);
  ++past_.pushed_out;
  return true;
}

template <alloc::allocator Memory>
auto service_book<Memory>::new_entry(group& g, std::uint8_t part, time::instant now) noexcept
    -> entry* {
  const sight& best = *best_of(g, part);
  const auto view = best.from->found.view(best, now);
  if (!view || (count_ >= most_ && !make_room(view->from, now)))
    return nullptr;
  void* const block = memory_.allocate(sizeof(entry), alignof(entry));
  if (block == nullptr) {
    refused(now);
    return nullptr;
  }
  auto* const e = ::new (block) entry{};
  service& one = e->now;
  one.name[mdns::shown_text(view->label, one.name)] = '\0';
  one.label_size = static_cast<std::uint8_t>(view->label.size());
  std::memcpy(one.label_bytes.data(), view->label.data(), view->label.size());
  e->in = &g;
  e->part = part;
  e->there = true;
  e->settled = now + settles_in;
  entry** end = &g.entries;
  while (*end != nullptr)
    end = &(*end)->next;
  *end = e;
  entries_.push_back(*e);
  ++count_;
  return e;
}

template <alloc::allocator Memory>
void service_book<Memory>::settle(entry& e, sight& best, time::instant now) noexcept {
  const auto view = best.from->found.view(best, now);
  if (!view)
    return;
  const link_info& link = zones_[best.from->zone]->link;
  const service_address address({best.address, best.port}, link.number);
  const char* const type = types_[best.type].data();
  bool changed = false;
  if (e.now.address != address || e.now.type != std::string_view(type)) {
    e.now.address = address;
    std::memcpy(e.now.type, type, sizeof e.now.type);
    changed = true;
  }
  e.link = link.number;
  e.from = view->from;
  char host[dns::max_name + 1]{};
  mdns::shown_name(view->host, host);
  if (std::string_view(host) != e.now.host) {
    std::memcpy(e.now.host, host, sizeof host);
    changed = true;
  }
  if (e.now.text.data() != view->text) {
    if (auto text = service_text::keep(view->text)) {
      e.now.text = std::move(*text);
      changed = true;
    } else { // the old one stays until there is memory
      refused(now);
    }
  }
  // Nothing better can come than the first type at an address of the link's first family.
  const bool best_there_is =
      best.type == 0 && link.reaches(best.address) &&
      (best.address.is_v4_mapped() || (link.ipv4.is_any() && !best.address.is_link_local()));
  if (best_there_is)
    e.settled = std::min(e.settled, now);
  if (e.told && !changed)
    return;
  e.changed = e.changed || changed;
  if (!e.in_news::linked())
    tell(e, now);
}

template <alloc::allocator Memory>
void service_book<Memory>::tell(entry& e, time::instant now) noexcept {
  if (e.in_news::linked())
    news_.erase(e);
  if (e.armed())
    settling_.erase(e);
  if (e.told || e.settled <= now) {
    news_.push_back(e);
  } else {
    e.when = e.settled;
    settling_.insert(e);
  }
}

template <alloc::allocator Memory>
void service_book<Memory>::goes(entry& e, time::instant now) noexcept {
  e.there = false;
  --count_;
  if (e.told)
    tell(e, now);
  else
    forget(e);
}

template <alloc::allocator Memory>
void service_book<Memory>::ask_who_was_left_out(time::instant now) noexcept {
  for (talk* t = talks_; t != nullptr; t = t->next)
    t->found.ask_who_was_left_out(now);
}

template <alloc::allocator Memory>
void service_book<Memory>::keep_known(group& g, bool no_memory, time::instant now) noexcept {
  if (most_ == mdns::no_limit)
    return;
  bool known = g.known && no_memory; // one follows another: it keeps its places till then
  for (const entry* e = g.entries; e != nullptr; e = e->next)
    known = known || e->there;
  if (known == g.known)
    return;
  g.known = known;
  for (talk* t = talks_; t != nullptr; t = t->next)
    t->found.keep(g.name(), known, now);
  if (known) // it may have been left out itself, over another way
    ask_who_was_left_out(now);
}

template <alloc::allocator Memory>
void service_book<Memory>::forget(entry& e) noexcept {
  group& g = *e.in;
  for (sight* s = g.sights; s != nullptr; s = s->next)
    if (s->belongs == &e)
      s->belongs = nullptr;
  entry** at = &g.entries;
  while (*at != &e)
    at = &(*at)->next;
  *at = e.next;
  if (e.in_news::linked())
    news_.erase(e);
  if (e.armed())
    settling_.erase(e);
  entries_.erase(e);
  give_back(&e);
}

template <alloc::allocator Memory>
std::optional<service_news> service_book<Memory>::take_news(bool all) noexcept {
  while (all && !settling_.empty())
    news_.push_back(static_cast<entry&>(*settling_.pop_expired(time::instant::max())));
  while (entry* const e = news_.pop_front()) {
    if (e->there && e->told && !e->changed)
      continue; // it went and came back, and the program heard of neither
    service_news news;
    static_cast<service&>(news) = e->now;
    news.what = !e->there  ? service_change::gone
                : !e->told ? service_change::found
                           : service_change::changed;
    e->told = true;
    e->changed = false;
    if (!e->there) {
      group& g = *e->in;
      forget(*e);
      drop_if_empty(g);
    }
    return news;
  }
  return std::nullopt;
}

} // namespace vtr::net::detail
