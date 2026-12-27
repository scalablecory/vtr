// The bodies of vtr/neighbors/detail/service_book.hpp.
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
#include <vtr/core/failure.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/shown_text.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/neighbors/detail/service_book.hpp>

namespace vtr::net::detail {

// Upper and lower case are one in a name of the DNS (RFC 6762 16).
constexpr bool same_name(std::string_view a, std::string_view b) noexcept {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
  return std::ranges::equal(a, b, {}, lower, lower);
}
inline std::string_view label_text(const mdns::service_view& view) noexcept {
  return {reinterpret_cast<const char*>(view.label.data()), view.label.size()};
}

template <alloc::allocator Memory>
service_book<Memory>::service_book(const service_kind& kind, std::uint32_t most,
                                   const random::key& seed, Memory memory)
    : most_(most), seeds_(seed), memory_(memory) {
  for (std::size_t i = 0; i < kind.size(); ++i) {
    if (!mdns::valid_service_type(kind.types[i]))
      vtr::raise<vtr::invalid_argument>(mdns::text_error::service_type);
    std::memcpy(types_[i].data(), kind.types[i], std::strlen(kind.types[i]));
    ++type_count_;
  }
  if (type_count_ == 0)
    vtr::raise<vtr::invalid_argument>(mdns::text_error::service_type);
  if (most == 0)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
}

template <alloc::allocator Memory>
service_book<Memory>::~service_book() {
  for (std::size_t i = 0; i < zones_.size(); ++i)
    if (zones_[i] != nullptr)
      drop_zone(i);
  while (first_ != nullptr)
    forget(first_);
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_table(table** at) noexcept {
  table* const gone = *at;
  *at = gone->next;
  const mdns::browse_stats& its = gone->found.stats();
  past_.questions += its.questions;
  past_.suppressed += its.suppressed;
  past_.left_out += its.left_out;
  past_.no_memory += its.no_memory;
  past_.pushed_out += its.pushed_out;
  past_.malformed += its.malformed;
  gone->~table();
  memory_.deallocate(gone, sizeof(table), alignof(table));
  dirty_ = true;
}

template <alloc::allocator Memory>
void service_book<Memory>::forget(entry* e) noexcept {
  for (table* t = tables_; t != nullptr; t = t->next)
    t->found.clear_mark(e);
  entry** at = &first_;
  while (*at != e)
    at = &(*at)->next;
  *at = e->next;
  if (count_-- == most_)
    dirty_ = true; // one that found no place has one now
  e->~entry();
  memory_.deallocate(e, sizeof(entry), alignof(entry));
}

// ---------------------------------------------------------------- links

template <alloc::allocator Memory>
void service_book<Memory>::fill(std::size_t at, time::instant now) {
  const link_info& link = zones_[at]->link;
  for (const bool ipv6 : {false, true}) {
    if (ipv6 ? link.ipv6_count == 0 : link.ipv4.is_any())
      continue;
    for (std::size_t type = 0; type < type_count_; ++type) {
      table** end = &tables_;
      while (*end != nullptr &&
             !((*end)->zone == at && (*end)->type == type && (*end)->ipv6 == ipv6))
        end = &(*end)->next;
      if (*end != nullptr)
        continue;
      void* const block = room_for<table>();
      const std::uint64_t half = seeds_.next();
      *end = ::new (block) table{.next = nullptr,
                                 .zone = static_cast<std::uint8_t>(at),
                                 .type = static_cast<std::uint8_t>(type),
                                 .ipv6 = ipv6,
                                 .found = {{.seed = {half, seeds_.next()},
                                            .type = types_[type].data(),
                                            .most = most_,
                                            .ipv6 = ipv6,
                                            .texts = true},
                                           now,
                                           memory_}};
    }
  }
}

template <alloc::allocator Memory>
std::size_t service_book<Memory>::open(const link_info& link, time::instant now) {
  drop_closed(now);
  const auto same = [&](const zone* z) {
    return z != nullptr && !z->open && z->link.number == link.number;
  };
  auto at = std::ranges::find_if(zones_, same);
  if (at == zones_.end())
    at = std::ranges::find(zones_, nullptr);
  if (at == zones_.end()) { // the one that went first makes room
    at = std::ranges::min_element(
        zones_, {}, [](const zone* z) { return z->open ? time::instant::max() : z->until; });
    if ((*at)->open)
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    drop_zone(static_cast<std::size_t>(at - zones_.begin()));
  }
  if (*at == nullptr)
    *at = ::new (room_for<zone>()) zone{};
  zone& here = **at;
  const auto index = static_cast<std::size_t>(at - zones_.begin());
  here.link = link;
  here.until = now + doubted_for; // for when there is no memory
  fill(index, now);
  in_zone(index, [&](auto& found) { found.ask_anew(now); });
  here.open = true;
  dirty_ = true;
  return index;
}

template <alloc::allocator Memory>
void service_book<Memory>::update(std::size_t at, const link_info& link, time::instant now) {
  zone& here = *zones_[at];
  if (here.link == link)
    return;
  const bool elsewhere = here.link.returns != link.returns || here.link.ipv4 != link.ipv4;
  here.link = link;
  dirty_ = true;
  in_zone(at, [&](auto& found) {
    if (elsewhere)
      found.doubt(now, doubted_for);
    found.ask_anew(now);
  });
  fill(at, now);
}

template <alloc::allocator Memory>
void service_book<Memory>::close(std::size_t at, time::instant now) noexcept {
  zones_[at]->open = false;
  zones_[at]->until = now + doubted_for;
  in_zone(at, [&](auto& found) { found.doubt(now, doubted_for); });
}

template <alloc::allocator Memory>
void service_book<Memory>::slept(time::instant now) noexcept {
  for (table* t = tables_; t != nullptr; t = t->next) {
    t->found.doubt(now, doubted_for);
    t->found.ask_anew(now);
  }
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_zone(std::size_t at) noexcept {
  for (table** each = &tables_; *each != nullptr;)
    if ((*each)->zone == at)
      drop_table(each);
    else
      each = &(*each)->next;
  memory_.deallocate(zones_[at], sizeof(zone), alignof(zone));
  zones_[at] = nullptr;
  dirty_ = true;
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_closed(time::instant now) noexcept {
  for (std::size_t i = 0; i < zones_.size(); ++i)
    if (zones_[i] != nullptr && !zones_[i]->open && zones_[i]->until <= now)
      drop_zone(i);
}

// ---------------------------------------------------------------- messages

template <alloc::allocator Memory>
void service_book<Memory>::heard(std::size_t at, std::span<const std::byte> message,
                                 const io::ipv6_address& from, time::instant now) noexcept {
  for (table* t = tables_; t != nullptr; t = t->next)
    if (t->zone == at && t->ipv6 != from.is_v4_mapped())
      t->found.heard(message, from, now);
}

template <alloc::allocator Memory>
auto service_book<Memory>::write_question(std::size_t at, std::span<std::byte> out,
                                          time::instant now) noexcept -> question {
  for (table* t = tables_; t != nullptr; t = t->next)
    if (t->zone == at && t->found.next_question(now) <= now)
      if (const std::size_t size = t->found.write_question(out, now); size != 0)
        return {size, t->ipv6};
  return {};
}

template <alloc::allocator Memory>
time::instant service_book<Memory>::next_question(std::size_t at,
                                                  time::instant now) const noexcept {
  time::instant due = time::instant::max();
  for (const table* t = tables_; t != nullptr; t = t->next)
    if (t->zone == at)
      due = std::min(due, t->found.next_question(now));
  return due;
}

// ---------------------------------------------------------------- one list

template <alloc::allocator Memory>
void service_book<Memory>::merge(time::instant now) noexcept {
  drop_closed(now);
  bool any = dirty_;
  for (table* t = tables_; t != nullptr; t = t->next)
    any = t->found.take_all_news(now) || any;
  if (!any)
    return;
  do {
    dirty_ = false;
    for (entry* e = first_; e != nullptr; e = e->next) {
      e->best = {};
      e->seen = 0;
    }
    for (table* t = tables_; t != nullptr; t = t->next)
      t->found.each_view(now, [&](const mdns::service_view& view) { see(*t, view); });
    for (entry* e = first_; e != nullptr;) {
      entry* const next = e->next;
      settle(*e, now);
      e = next;
    }
  } while (fold());
}

template <alloc::allocator Memory>
auto service_book<Memory>::look(const table& from, const mdns::service_view& view) const noexcept
    -> sight {
  const link_info& link = zones_[from.zone]->link;
  sight out{.zone = from.zone, .type = from.type, .port = view.port, .text = view.text};
  out.host = &view.host;
  // An address of this link's network, IPv4 before IPv6; then one behind a router; and after all
  // of these for every type, one that is good on the link alone.
  std::uint32_t kind = sight::none;
  const auto offer = [&](const io::ipv6_address& address, std::uint32_t worth) {
    if (worth < kind) {
      kind = worth;
      out.address = address;
    }
  };
  if (!view.address.is_any()) {
    const io::ipv6_address four = io::ipv6_address::mapped(view.address);
    offer(four, link.reaches(four) ? 0 : 2);
  }
  if (view.address6 != io::ipv6_address{})
    offer(view.address6, link.reaches(view.address6) ? 1 : 3);
  if (is_plain_link_local(view.link_local))
    offer(view.link_local, 64);
  if (kind == sight::none)
    return out;
  const auto* const mine = static_cast<const entry*>(view.mark);
  const bool stays = mine != nullptr && mine->there && mine->now.address.address() == out.address &&
                     mine->zone == from.zone;
  // Of two that are as good, the one that the program knows.
  out.rank = (kind + from.type * 8u) * 2 + (stays ? 0 : 1);
  return out;
}

template <alloc::allocator Memory>
auto service_book<Memory>::entry_for(const table& from, const mdns::service_view& view) noexcept
    -> entry* {
  if (view.mark != nullptr)
    return static_cast<entry*>(view.mark);
  char host[dns::max_name + 1]{};
  mdns::shown_name(view.host, host);
  for (entry* e = first_; e != nullptr; e = e->next)
    if (!e->folded && same_name(e->now.label(), label_text(view)) &&
        ((((e->zones | e->seen) >> from.zone) & 1) != 0 || same_name(e->now.host, host))) {
      view.mark = e;
      return e;
    }
  if (count_ >= most_) {
    ++past_.left_out;
    return nullptr;
  }
  void* const block = memory_.allocate(sizeof(entry), alignof(entry));
  if (block == nullptr) {
    ++past_.left_out;
    ++past_.no_memory;
    dirty_ = true; // it is tried again at the next look
    return nullptr;
  }
  auto* const e = ::new (block) entry{};
  service& now = e->now;
  now.name[mdns::shown_text(view.label, now.name)] = '\0';
  now.label_size = static_cast<std::uint8_t>(view.label.size());
  std::memcpy(now.label_bytes.data(), view.label.data(), view.label.size());
  std::memcpy(now.host, host, sizeof host);
  entry** end = &first_;
  while (*end != nullptr)
    end = &(*end)->next;
  *end = e;
  ++count_;
  view.mark = e;
  return e;
}

template <alloc::allocator Memory>
void service_book<Memory>::see(const table& from, const mdns::service_view& view) noexcept {
  const sight here = look(from, view);
  if (here.rank == sight::none)
    return;
  entry* const e = entry_for(from, view);
  if (e == nullptr)
    return;
  e->seen |= static_cast<std::uint16_t>(1u << from.zone);
  if (here.rank < e->best.rank)
    e->best = here;
}

template <alloc::allocator Memory>
void service_book<Memory>::settle(entry& e, time::instant now) noexcept {
  const bool was_there = std::exchange(e.there, e.best.rank != sight::none);
  e.zones = e.seen;
  if (!e.there) {
    if (!e.told)
      forget(&e);
    return;
  }
  const sight& best = e.best;
  const link_info& link = zones_[best.zone]->link;
  const service_address address({best.address, best.port}, link.number);
  if (e.now.address != address || e.now.type != std::string_view(types_[best.type].data())) {
    e.now.address = address;
    std::memcpy(e.now.type, types_[best.type].data(), sizeof e.now.type);
    e.changed = true;
  }
  char host[dns::max_name + 1]{};
  mdns::shown_name(*best.host, host);
  if (std::string_view(host) != e.now.host) {
    std::memcpy(e.now.host, host, sizeof host);
    e.changed = e.moved = true;
  }
  if (e.now.text.data() != best.text) {
    if (auto text = service_text::keep(best.text)) {
      e.now.text = std::move(*text);
      e.changed = true;
    } else { // the old one stays, and it is tried again at the next look
      ++past_.no_memory;
      dirty_ = true;
    }
  }
  e.zone = best.zone;
  // Nothing better can come than the first type at an address of the link's first family.
  const bool best_there_is =
      best.type == 0 && link.reaches(best.address) &&
      (best.address.is_v4_mapped() || (link.ipv4.is_any() && !best.address.is_link_local()));
  if (!was_there && !e.told)
    e.settled = now + settles_in;
  if (best_there_is)
    e.settled = std::min(e.settled, now);
}

template <alloc::allocator Memory>
bool service_book<Memory>::fold() noexcept {
  bool any = false;
  for (entry* e = first_; e != nullptr; e = e->next) {
    if (!std::exchange(e->moved, false) || !e->there)
      continue;
    for (entry* other = first_; other != nullptr; other = other->next) {
      if (other == e || !other->there || !same_name(other->now.label(), e->now.label()) ||
          !same_name(other->now.host, e->now.host))
        continue;
      for (table* t = tables_; t != nullptr; t = t->next)
        t->found.clear_mark(other);
      other->there = false;
      other->folded = true;
      any = true;
    }
  }
  return any;
}

template <alloc::allocator Memory>
std::optional<service_news> service_book<Memory>::take_news(time::instant now, bool all) noexcept {
  merge(now);
  for (entry* e = first_; e != nullptr; e = e->next) {
    if (!e->news() || (!e->told && e->settled > now && !all))
      continue;
    service_news news;
    static_cast<service&>(news) = e->now;
    news.what = !e->there  ? service_change::gone
                : !e->told ? service_change::found
                           : service_change::changed;
    e->told = true;
    e->changed = false;
    if (!e->there)
      forget(e);
    return news;
  }
  return std::nullopt;
}

template <alloc::allocator Memory>
time::instant service_book<Memory>::next_news(time::instant now) const noexcept {
  time::instant due = time::instant::max();
  for (const table* t = tables_; t != nullptr; t = t->next)
    due = std::min(due, t->found.next_news(now));
  for (const zone* z : zones_)
    if (z != nullptr && !z->open)
      due = std::min(due, z->until);
  for (const entry* e = first_; e != nullptr; e = e->next)
    if (e->news())
      due = std::min(due, e->told ? now : e->settled);
  return due;
}

template <alloc::allocator Memory>
mdns::browse_stats service_book<Memory>::stats() const noexcept {
  mdns::browse_stats sum = past_;
  for (const table* t = tables_; t != nullptr; t = t->next) {
    const mdns::browse_stats& its = t->found.stats();
    sum.questions += its.questions;
    sum.suppressed += its.suppressed;
    sum.left_out += its.left_out;
    sum.no_memory += its.no_memory;
    sum.pushed_out += its.pushed_out;
    sum.malformed += its.malformed;
  }
  return sum;
}

} // namespace vtr::net::detail
