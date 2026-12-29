#include <algorithm>
#include <new>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/detail/line.hpp>

namespace vtr::memcached::detail {

line* line::make(keeper& of) noexcept {
  void* const at = alloc::default_pool::allocate(sizeof(line));
  return at == nullptr ? nullptr : ::new (at) line(of);
}
line::line(keeper& of) noexcept
    : bell(of.loop()), of_(&of), loop_(&of.loop()), where_(of.where()), within_(of.within()),
      largest_value_(of.largest_value()), heard_(loop_->now()) {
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
  for (; !owes_.empty(); owes_.pop_front())
    give(owes_[0], answer::kind::more);
  over_.request_cancel();
  bell.set();
  std::exchange(of_, nullptr)->gone(proven_, why);
}

// --- what is asked ----------------------------------------------------------------------------

bool line::send(command what, std::span<const std::byte> value, call* who) noexcept {
  what.number = first_ + static_cast<std::uint32_t>(owes_.size());
  std::array<char, most_command> room;
  const std::string_view head = write_head(what, room);
  const bool sets = what.what == command::kind::set;
  const std::size_t size = head.size() + (sets ? value.size() + 2 : 0);
  const auto out = gathers_.more(size);
  const time::instant now = loop_->now();
  if (out.empty() || !owes_.push_back({who, now, what.what}))
    return false;
  std::ranges::copy(std::as_bytes(std::span(head)), out.data());
  if (sets) {
    std::ranges::copy(value, out.data() + head.size());
    out[size - 2] = std::byte{'\r'};
    out[size - 1] = std::byte{'\n'};
  }
  gathers_.added(size);
  if (who != nullptr) {
    who->on_ = this;
    who->number_ = what.number;
  }
  if (!watch_.armed())
    loop_->arm(watch_, now + within_);
  bell.set();
  return true;
}
std::span<std::byte> line::to_send() noexcept {
  if (closing())
    return {};
  going_.swap(gathers_);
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
      close(trouble::not_understood);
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
    return got == value || got == too_large || got == missing || got == refused;
  case command::kind::set:
    return got == done || got == not_kept || got == refused;
  case command::kind::remove:
    return got == done || got == not_found || got == refused;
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
  const bool numbered = got.what != missing && got.what != alive && got.what != refused;
  if (numbered && got.number != first_)
    return false;
  owed& first = owes_[0];
  if (got.what == alive) {
    proven_ = true;
    of_->answered();
  }
  if (got.what == value && first.who != nullptr)
    first.who->value = found(in_.current(), got.value);
  give(first, got.what);
  owes_.pop_front();
  ++first_;
  if (late_ != 0)
    --late_;
  return true;
}

// --- what does not come -----------------------------------------------------------------------

void line::time_came(exec::timer* self) noexcept { static_cast<watch*>(self)->of->look(); }

// The time of the oldest was over, or could be. All have the same, so those that are late are the
// first ones, `late_` of them known already. The line ends when the server has said nothing for as
// long as a call waits, and when the first is late by as much again: a server that says a little
// from time to time would let the list grow for ever.
void line::look() noexcept {
  if (owes_.empty())
    return;
  const time::instant now = loop_->now();
  const time::instant first_late = owes_[0].since + within_;
  if (first_late <= now && (heard_ + within_ <= now || first_late + within_ <= now))
    return close(trouble::silent);
  while (late_ < owes_.size() && owes_[late_].since + within_ <= now)
    give(owes_[late_++], answer::kind::more);
  time::instant next = time::instant::max();
  if (late_ < owes_.size())
    next = owes_[late_].since + within_;
  if (late_ != 0)
    next = std::min({next, heard_ + within_, first_late + within_});
  loop_->arm(watch_, next);
}

} // namespace vtr::memcached::detail
