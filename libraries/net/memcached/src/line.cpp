#include <algorithm>
#include <new>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/detail/line.hpp>

namespace vtr::memcached::detail {

void open_place::take(open_place& from) noexcept {
  key_ = from.key_;
  token_ = from.token_;
  lost_ = from.lost_;
  on_ = std::exchange(from.on_, nullptr);
  if (on_ != nullptr) {
    intrusive_list<open_place>::insert(from, *this);
    intrusive_list<open_place>::erase(from);
  }
}
void open_place::used() noexcept {
  if (std::exchange(on_, nullptr) != nullptr)
    intrusive_list<open_place>::erase(*this);
}
void open_place::give_back() noexcept {
  line* const to = on_;
  used();
  if (to != nullptr)
    to->give_back(key_.text(), token_);
}

line* line::make(keeper& of) noexcept {
  void* const at = alloc::default_pool::allocate(sizeof(line));
  return at == nullptr ? nullptr : ::new (at) line(of);
}
line::line(keeper& of) noexcept
    : bell(of.loop()), of_(&of), loop_(&of.loop()), where_(of.where()), within_(of.within()),
      largest_value_(of.largest_value()), start_(loop_->now()), heard_(start_), writes_(start_) {
  watch_.of = this;
  watch_.on_fire = &time_came;
}
void line::ended() noexcept {
  close(trouble::hung_up);
  this->~line();
  alloc::default_pool::deallocate(this, sizeof(line));
}

void line::close(trouble why) noexcept {
  if (closing())
    return;
  loop_->disarm(watch_);
  while (open_place* const each = places_.pop_front()) {
    each->on_ = nullptr;
    each->lost_ = true;
  }
  for (; !owes_.empty(); owes_.pop_front())
    give(owes_[0], answer::kind::more);
  over_.request_cancel();
  bell.set();
  std::exchange(of_, nullptr)->gone(useful_, why);
}

// --- what is asked ----------------------------------------------------------------------------

bool line::is_quiet() noexcept {
  if (owes_.empty())
    return false;
  const time::instant now = loop_->now(), late = owes_[0].since + within_;
  return late <= now && (heard_ + within_ <= now || late + patience <= now);
}
bool line::is_late() noexcept { return !owes_.empty() && owes_[0].since + within_ <= loop_->now(); }
bool line::is_stuck() const noexcept {
  if (gathers_.all().size() > largest_value_ + 65536)
    return true;
  return !going_.all().empty() && writes_ + within_ / 4 <= loop_->now();
}

bool line::send(command what, std::span<const std::byte> value, call* who) noexcept {
  what.number = first_ + static_cast<std::uint32_t>(owes_.size());
  std::array<char, most_command> room;
  const std::string_view head = write_head(what, room);
  const bool fills = what.what == command::kind::fill;
  const std::size_t size = head.size() + (fills ? value.size() + 2 : 0);
  const auto out = gathers_.more(size);
  const time::instant now = loop_->now();
  if (out.empty() || !owes_.push_back({who, now, what.what}))
    return false;
  std::ranges::copy(std::as_bytes(std::span(head)), out.data());
  if (fills) {
    std::ranges::copy(value, out.data() + head.size());
    out[size - 2] = std::byte{'\r'};
    out[size - 1] = std::byte{'\n'};
  }
  gathers_.added(size);
  if (who != nullptr) {
    who->on_ = this;
    who->number_ = what.number;
  }
  bell.set();
  if (late_ + 1 == owes_.size()) { // the first that somebody waits for: its time is the next
    loop_->disarm(watch_);
    look();
  }
  return true;
}
std::span<std::byte> line::to_send() noexcept {
  if (closing())
    return {};
  going_.swap(gathers_);
  writes_ = loop_->now();
  return going_.all();
}

void line::count_wait(const owed& of) noexcept {
  if (!open_ && of.who != nullptr)
    of_->waited(loop_->now() - of.since);
}
void line::opened() noexcept {
  if (closing())
    return;
  for (std::size_t i = 0; i < owes_.size(); ++i)
    count_wait(owes_[i]);
  open_ = true;
  start_ = loop_->now();
  loop_->disarm(watch_);
  look(); // the end of the line is another one now
}

void line::give(owed& to, answer::kind said) noexcept {
  if (to.who == nullptr)
    return;
  count_wait(to);
  call& who = *std::exchange(to.who, nullptr);
  who.on_ = nullptr;
  who.said_ = said;
  who.over_.set();
}
void line::leave(call& who) noexcept {
  owed& at = owes_[who.number_ - first_];
  count_wait(at);
  at.who = nullptr;
  who.on_ = nullptr;
}

void line::give_back(std::string_view key, std::uint64_t token) noexcept {
  // Without memory the server ends the place by itself, after its seconds.
  (void)send({.what = command::kind::give_back, .key = key, .token = token}, {}, nullptr);
}

// --- what came --------------------------------------------------------------------------------

std::span<std::byte> line::room() noexcept {
  const auto room = in_.room(wants_);
  if (room.empty())
    close(trouble::no_memory);
  return room;
}

bool line::came(std::size_t bytes) noexcept {
  if (closing())
    return false;
  in_.came(bytes);
  heard_ = loop_->now();
  wants_ = 0;
  while (true) {
    if (skips_ != 0) {
      const auto here = static_cast<std::size_t>(std::min<std::uint64_t>(skips_, in_.all().size()));
      in_.take(here);
      skips_ -= here;
      if (skips_ != 0)
        return true;
    }
    const answer got = read_answer(in_.all(), largest_value_);
    if (got.what == answer::kind::more) {
      wants_ = static_cast<std::size_t>(got.size);
      return true;
    }
    if (!take(got)) {
      const bool full = got.what == answer::kind::crowded && !proven_;
      close(full ? trouble::crowded : trouble::not_understood);
      return false;
    }
    if (got.what == answer::kind::too_large)
      skips_ = got.size;
    else
      in_.take(static_cast<std::size_t>(got.size));
  }
}

bool line::fits(command::kind asked, answer::kind got) noexcept {
  using enum answer::kind;
  switch (asked) {
  case command::kind::get:
    return got == value || got == too_large || got == place || got == missing || got == refused;
  case command::kind::fill:
    return got == done || got == not_kept || got == not_found || got == refused;
  case command::kind::remove:
    return got == done || got == not_found || got == refused;
  case command::kind::give_back:
    return got == done || got == not_found || got == not_kept || got == refused;
  case command::kind::alive:
    return got == alive;
  }
  return false;
}

// Gives the answer to the first that is owed one. False: it is not that one's.
bool line::take(const answer& got) noexcept {
  if (owes_.empty() || !fits(owes_[0].what, got.what))
    return false;
  using enum answer::kind;
  // Some versions say EN without a number, and these two never have one.
  const bool may_lack = got.what == missing || got.what == alive || got.what == refused;
  if (got.number ? *got.number != first_ : !may_lack)
    return false;
  owed& first = owes_[0];
  if (got.what == alive) {
    proven_ = true;
    of_->answered();
  } else {
    useful_ = true;
  }
  if (first.who != nullptr && first.what == command::kind::get) {
    const bool has_key = got.what != missing && got.what != refused;
    if ((has_key || !got.key.empty()) && got.key != first.who->key_)
      return false;
    if (got.what == value)
      first.who->value = held_bytes(in_.current(), got.value);
    if (got.what == place && first.who->place != nullptr) {
      open_place& to = *first.who->place;
      to.key_ = got.key;
      to.token_ = got.token;
      to.on_ = this;
      places_.push_back(to);
    }
  }
  const bool nobodys = first.who == nullptr && got.what == place && good_key(got.key);
  answered_ = heard_;
  give(first, got.what);
  owes_.pop_front();
  ++first_;
  if (late_ != 0)
    --late_;
  if (nobodys)
    give_back(got.key, got.token);
  return true;
}

// --- what does not come -----------------------------------------------------------------------

void line::time_came(exec::timer* self) noexcept { static_cast<watch*>(self)->of->look(); }

// The time of the oldest was over, or could be. All have the same, so those that are late are the
// first ones, `late_` of them known already. The line ends by the last complete answer: bytes alone
// do not keep it, or a server that never ends its answer would. A timer runs before the loop reads
// what came meanwhile, so the line doubts first, and gives up at a second look that is on time.
void line::look() noexcept {
  if (owes_.empty())
    return;
  constexpr time::duration again = patience / 2;
  const time::instant now = loop_->now();
  const time::instant end = open_
                                ? std::max({owes_[0].since, start_, answered_}) + within_ + patience
                                : start_ + most_opening;
  time::instant next = end - again;
  if (next <= now) {
    if (std::exchange(doubted_, end) != end || gives_up_ + again <= now)
      gives_up_ = now + again;
    if (gives_up_ <= now)
      return close(open_ ? trouble::silent : trouble::nobody_answers);
    next = gives_up_;
  }
  while (late_ < owes_.size() && owes_[late_].since + within_ <= now)
    give(owes_[late_++], answer::kind::more);
  if (late_ < owes_.size())
    next = std::min(next, owes_[late_].since + within_);
  loop_->arm(watch_, next);
}

} // namespace vtr::memcached::detail
