// The bodies of vtr/neighbors/detail/service_book.hpp: links, messages, and when there is work.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/neighbors/detail/service_book.hpp>

namespace vtr::net::detail {

template <alloc::allocator Memory>
service_book<Memory>::service_book(const service_kind& kind, std::uint32_t most,
                                   const random::key& seed, Memory memory)
    : most_(most), seeds_(seed), names_key_(random::derive(seed, 1)), memory_(memory) {
  const mdns::service_types all(kind.types);
  if (!all.valid())
    vtr::raise<vtr::invalid_argument>(mdns::text_error::service_type);
  if (most == 0)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  for (std::size_t i = 0; i < all.size(); ++i) {
    std::memcpy(types_[i].data(), kind.types[i], std::strlen(kind.types[i]));
    asked_.types[i] = types_[i].data();
  }
}

template <alloc::allocator Memory>
service_book<Memory>::~service_book() {
  for (std::size_t i = 0; i < zones_.size(); ++i)
    if (zones_[i] != nullptr)
      drop_zone(i);
  // A group without a member is still to be looked at; the others have an entry.
  for (group* g = dirty_.pop_front(); g != nullptr; g = dirty_.pop_front())
    drop_if_empty(*g);
  while (!entries_.empty()) {
    group& g = *entries_.front().in;
    forget(entries_.front());
    drop_if_empty(g);
  }
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_talk(talk** at) noexcept {
  talk* const gone = *at;
  gone->found.each_note([&](sight& s) {
    if (s.in != nullptr)
      take_out(s);
  });
  *at = gone->next;
  const mdns::browse_stats& its = gone->found.stats();
  past_.questions += its.questions;
  past_.suppressed += its.suppressed;
  past_.left_out += its.left_out;
  past_.no_memory += its.no_memory;
  past_.pushed_out += its.pushed_out;
  past_.malformed += its.malformed;
  give_back(gone);
}

// ---------------------------------------------------------------- links

template <alloc::allocator Memory>
void service_book<Memory>::fill(std::size_t at, time::instant now) {
  const link_info& link = zones_[at]->link;
  // `most` counts what a person sees, which can have all the types.
  const auto each = static_cast<std::uint32_t>(
      std::min<std::uint64_t>(std::uint64_t{most_} * asked_.size(), mdns::no_limit));
  for (const bool ipv6 : {false, true}) {
    if (ipv6 ? link.ipv6_count == 0 : link.ipv4.is_any())
      continue;
    talk** end = &talks_;
    while (*end != nullptr && !((*end)->zone == at && (*end)->ipv6 == ipv6))
      end = &(*end)->next;
    if (*end != nullptr)
      continue;
    void* const block = room_for<talk>();
    const std::uint64_t half = seeds_.next();
    *end = ::new (block) talk{.next = nullptr,
                              .zone = static_cast<std::uint8_t>(at),
                              .ipv6 = ipv6,
                              .found = {{.seed = {half, seeds_.next()},
                                         .type = asked_,
                                         .most = each,
                                         .ipv6 = ipv6,
                                         .texts = true},
                                        now,
                                        memory_}};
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
  look_anew(index);
  fill(index, now);
  in_zone(index, [&](auto& found) { found.ask_anew(now); });
  here.open = true;
  return index;
}

template <alloc::allocator Memory>
void service_book<Memory>::update(std::size_t at, const link_info& link, time::instant now) {
  zone& here = *zones_[at];
  if (here.link == link)
    return;
  const bool elsewhere = here.link.returns != link.returns || here.link.ipv4 != link.ipv4;
  here.link = link;
  look_anew(at);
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
  for (talk* t = talks_; t != nullptr; t = t->next) {
    t->found.doubt(now, doubted_for);
    t->found.ask_anew(now);
  }
}

template <alloc::allocator Memory>
void service_book<Memory>::drop_zone(std::size_t at) noexcept {
  for (talk** each = &talks_; *each != nullptr;)
    if ((*each)->zone == at)
      drop_talk(each);
    else
      each = &(*each)->next;
  give_back(std::exchange(zones_[at], nullptr));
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
  const auto kept = [this](std::span<const std::uint8_t> label) {
    if (most_ == mdns::no_limit)
      return false;
    const group* const g = find_group(label, mdns::name_hash(names_key_, label));
    return g != nullptr && g->known;
  };
  for (talk* t = talks_; t != nullptr; t = t->next)
    if (t->zone == at && t->ipv6 != from.is_v4_mapped())
      t->found.heard(message, from, now, kept);
}

template <alloc::allocator Memory>
auto service_book<Memory>::write_question(std::size_t at, std::span<std::byte> out,
                                          time::instant now) noexcept -> question {
  for (talk* t = talks_; t != nullptr; t = t->next)
    if (t->zone == at && t->found.next_question(now) <= now)
      if (const std::size_t size = t->found.write_question(out, now); size != 0)
        return {size, t->ipv6};
  return {};
}

template <alloc::allocator Memory>
time::instant service_book<Memory>::next_question(std::size_t at,
                                                  time::instant now) const noexcept {
  time::instant due = time::instant::max();
  for (const talk* t = talks_; t != nullptr; t = t->next)
    if (t->zone == at)
      due = std::min(due, t->found.next_question(now));
  return due;
}

// ---------------------------------------------------------------- work

template <alloc::allocator Memory>
bool service_book<Memory>::work(time::instant now, unsigned steps) noexcept {
  drop_closed(now);
  if (retry_at_ <= now) {
    retry_at_ = time::instant::max();
    for (talk* t = talks_; t != nullptr; t = t->next)
      t->found.each_note([&](sight& s) { t->found.look_again(s); });
  }
  while (true) {
    for (talk* t = talks_; t != nullptr; t = t->next)
      while (t->found.take_change(now, [&](sight& s, bool there) { visit(*t, s, there, now); }))
        if (--steps == 0)
          return false;
    // One group after the other, since each can end services in the tables. While there is a free
    // place, whoever waits for one has a turn.
    group* g = dirty_.pop_front();
    if (g == nullptr && count_ < most_)
      g = waiting_.pop_front();
    if (g == nullptr)
      break;
    arrange(*g, now);
    if (--steps == 0)
      return false;
  }
  while (time::timer_node* const n = settling_.pop_expired(now))
    news_.push_back(static_cast<entry&>(*n));
  return true;
}

template <alloc::allocator Memory>
time::instant service_book<Memory>::next_news(time::instant now) const noexcept {
  if (!news_.empty() || !dirty_.empty())
    return now;
  time::instant due = std::min(settling_.next(), retry_at_);
  for (const talk* t = talks_; t != nullptr; t = t->next)
    due = std::min(due, t->found.next_news(now));
  for (const zone* z : zones_)
    if (z != nullptr && !z->open)
      due = std::min(due, z->until);
  return std::max(due, now);
}

template <alloc::allocator Memory>
mdns::browse_stats service_book<Memory>::stats() const noexcept {
  mdns::browse_stats sum = past_;
  for (const talk* t = talks_; t != nullptr; t = t->next) {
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
