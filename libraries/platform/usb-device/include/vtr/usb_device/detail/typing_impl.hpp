// The bodies of typing.hpp.
#pragma once

#include <algorithm>
#include <vtr/usb_device/typing.hpp>

namespace vtr::usb_device {

inline bool typing::resume() noexcept {
  if (waiter_ == nullptr || !(waiter_->done || waiter_->canceled))
    return false;
  std::exchange(waiter_, nullptr)->task.resume();
  return true;
}

inline void typing::begin_anew() noexcept {
  VTR_ASSERT(waiter_ == nullptr);
  static_cast<detail::listener&>(*this) = {.told = &hear};
  border_ = next_border_ = {};
  asked_ = {};
  deaf_ = told_deaf_ = open_ = heard_ = false;
  listens_until_ = given_at_ = {};
  at_ = size_ = echoed_ = before_ = 0;
  wanted_ = gone_ = skipping_ = after_cr_ = false;
  escape_ = escape::none;
  line_ = {};
}

inline void typing::no_more() noexcept {
  waiter_ = nullptr;
  wanted_ = false;
  listens_until_ = {};
}

// What happens on the cable, in the middle of its poll.
inline void typing::hear(detail::listener& who, sign what, time::instant now) noexcept {
  typing& me = static_cast<typing&>(who);
  switch (what) {
  case sign::asked:
    me.to_ask = false;
    me.asked_at_ = now;
    return;
  case sign::reset:
    me.waits = 0;
    me.told_deaf_ = false;
    [[fallthrough]];
  case sign::closed:
    me.mark_border();
    me.asked_ = {};
    me.to_ask = me.deaf_ = me.open_ = false;
    return;
  case sign::opened:
    me.mark_border();
    break;
  case sign::there:
    me.open_ = true;
    break;
  case sign::came:
    break;
  }
  me.deaf_ = false;
  me.to_ask = true;
  me.asked_ = {.open = true, .quiet = false, .after_text = me.open_, .counted = false};
  me.asked_at_ = now;
  me.open_ = true;
}

// What waits came before it.
inline void typing::mark_border() noexcept {
  const bool doubtful = asked_.open && !asked_.quiet && asked_.after_text;
  border& at = waits != 0 ? next_border_ : border_;
  at = {.here = true, .doubtful = at.doubtful || doubtful};
}

inline bool typing::serve(auto& text, auto& cable) noexcept {
  begin_or_end(text);
  bool moved = false;
  // What nobody wants goes, so that the computer is rid of it. An echo among it is seen.
  if (waits != 0 && (deaf_ || text.now() >= listens_until_)) {
    (void)throw_away(text);
    if (border_.here)
      pass_border(text);
    (void)take(text, cable);
    if (deaf_)
      at_ = size_ = 0;
    (void)throw_away(text);
    moved = true;
  }
  if (asked_.open && !asked_.quiet && waits == 0)
    asked_.quiet = text.now() - asked_at_ >= (to_ask ? asked_within : answered_within);
  for (bool more = true; more; moved = moved || more) {
    more = take(text, cable);
    more = step(text) || more;
  }
  const bool needed = needs_time;
  needs_time = (asked_.open && !asked_.quiet && waits == 0) ||
               (waits != 0 && listens_until_ != time::instant::max());
  return moved || needs_time != needed;
}

// When somebody begins to read, and when nobody does any more.
inline void typing::begin_or_end(auto& text) noexcept {
  const bool wanted = waiter_ != nullptr;
  if (wanted == wanted_)
    return;
  if (!std::exchange(heard_, true))
    gone_ = text.hear_with(*this);
  // What nobody has read for so long is old: a command would be obeyed when it is forgotten.
  if (wanted && text.now() >= listens_until_)
    (void)throw_away(text);
  wanted_ = wanted;
  listens_until_ = wanted ? time::instant::max() : text.now() + patience;
}

// The packet that waits, when there is room for it. One from behind a border waits until what came
// before the border is used.
inline bool typing::take(auto& text, auto& cable) noexcept {
  if (waits == 0 || border_.here || left() > came_.size() - packet_bytes)
    return false;
  std::copy(came_.begin() + at_, came_.begin() + size_, came_.begin());
  size_ = static_cast<std::uint8_t>(size_ - at_);
  at_ = 0;
  const std::size_t from = size_;
  cable.read(detail::serial_out, std::as_writable_bytes(std::span(came_).subspan(from, waits)));
  size_ = static_cast<std::uint8_t>(from + waits);
  waits = 0;
  border_ = std::exchange(next_border_, {});
  if (!asked_.quiet)
    asked_at_ = text.now();
  cable.receive(detail::serial_out);
  if (asked_.open)
    look_for_echo(text, from);
  return true;
}

// The question comes back as it is, or as Linux shows it, and perhaps in pieces.
inline void typing::look_for_echo(auto& text, std::size_t from) noexcept {
  constexpr std::string_view plain = std::remove_reference_t<decltype(text)>::question,
                             shown = question_shown;
  // The longest beginning of either with which `so_far` ends.
  const auto matched = [=](std::string_view so_far) -> std::size_t {
    for (std::size_t n = shown.size(); n != 0; --n)
      if (so_far.ends_with(shown.substr(0, n)) ||
          (n <= plain.size() && so_far.ends_with(plain.substr(0, n))))
        return n;
    return 0;
  };
  for (std::size_t n = from; n < size_; ++n) {
    const std::size_t begun = n - std::min<std::size_t>(n, shown.size() - 1);
    const std::string_view so_far(&came_[begun], n + 1 - begun);
    if (so_far.ends_with(shown) || so_far.ends_with(plain)) {
      at_ = size_ = echoed_ = before_ = 0;
      drop_line(text);
      skipping_ = gone_ = false;
      asked_ = {};
      deaf_ = true;
      if (!std::exchange(told_deaf_, true))
        tell(text, "[this port sends back what the board says: what you type here is not heard]");
      return;
    }
    echoed_ = static_cast<std::uint8_t>(matched(so_far));
  }
}

// One character, or one thing that stands between two. False: nothing is to do now.
inline bool typing::step(auto& text) noexcept {
  if (border_.here && (left() == 0 || (border_.doubtful && throw_away(text)))) {
    pass_border(text);
    return true;
  }
  if (waiter_ == nullptr || waiter_->done)
    return false;
  // Before a border there is no question any more: it was that of the opening before.
  const bool open = asked_.open && !border_.here;
  if (open && asked_.quiet && !std::exchange(asked_.counted, true))
    before_ = static_cast<std::uint8_t>(left());
  if (open && !asked_.quiet) {
    if (left() <= came_.size() - packet_bytes)
      return false;
    if (asked_.after_text) // it may be the board's own, and the answer comes behind it
      return throw_away(text);
  }
  if (std::exchange(gone_, false)) {
    tell(text, "[what was typed while the program did not listen is gone]");
    return true;
  }
  if (left() <= (open ? echoed_ : 0))
    return false;
  // Who pastes much waits until the computer has read what is shown of it. Who types to a program
  // that says more than the computer reads is heard all the same.
  const time::instant now = text.now();
  if (text.heard() && text.room() < text.kept / 2 && now - given_at_ < slowest)
    return false;
  given_at_ = now;
  const bool fresh = open && asked_.quiet && before_ == 0;
  if (before_ != 0)
    --before_;
  give(text, came_[at_++], fresh);
  return true;
}

inline void typing::pass_border(auto& text) noexcept {
  border_ = {};
  drop_line(text);
  skipping_ = after_cr_ = false;
  at_ = size_ = echoed_ = before_ = 0;
}

// All that is here. True, for step().
inline bool typing::throw_away(auto& text) noexcept {
  if (left() == 0 && line_.empty())
    return true;
  const char last = left() == 0 ? ' ' : came_[size_ - 1];
  gone_ = true;
  skipping_ = last != '\n' && last != '\r';
  after_cr_ = last == '\r';
  at_ = size_ = before_ = 0;
  drop_line(text);
  // An echo that has begun goes on in the next packet.
  if (asked_.open && echoed_ != 0) {
    const std::string_view begun =
        last == '\x01' ? std::string_view("\x01") : question_shown.substr(0, echoed_);
    size_ = static_cast<std::uint8_t>(begun.copy(came_.data(), begun.size()));
  }
  return true;
}

inline void typing::give(auto& text, char c, bool fresh) noexcept {
  if (std::exchange(after_cr_, c == '\r') && c == '\n')
    return;
  if (c == '\r')
    c = '\n';
  if (c == '\0')
    return;
  if (waiter_->line != nullptr)
    return edit(text, c, fresh);
  waiter_->key = c;
  end(fresh);
}

inline void typing::edit(auto& text, char c, bool fresh) noexcept {
  if (c == '\n') {
    escape_ = escape::none;
    if (std::exchange(skipping_, false))
      return;
    text.add("\n");
    *waiter_->line = std::exchange(line_, {});
    return end(fresh);
  }
  if (skipping_ || in_escape(c))
    return;
  constexpr char backspace = '\b', del = '\x7f';
  if (c == backspace || c == del) {
    if (line_.take_back())
      text.add("\b \b");
    return;
  }
  if (c == '\t')
    c = ' ';
  if (static_cast<unsigned char>(c) < ' ')
    return;
  if (line_.add(c))
    return text.add({&c, 1});
  static_assert(typed_line::most == 80);
  tell(text, "[a line has at most 80 characters: this one is not taken]");
  skipping_ = true;
}

// ESC, '[' and what follows up to a letter or '~'; or ESC, 'O' and one more.
inline bool typing::in_escape(char c) noexcept {
  const escape was = std::exchange(escape_, escape::none);
  if (c == '\x1b') {
    escape_ = escape::begun;
    return true;
  }
  if (was == escape::none || static_cast<unsigned char>(c) < ' ')
    return false;
  if (was == escape::begun) {
    escape_ = c == '[' ? escape::bracket : c == 'O' ? escape::one_more : escape::none;
    return escape_ != escape::none;
  }
  if (was == escape::bracket && (c < '@' || c > '~'))
    escape_ = escape::bracket;
  return true;
}

inline void typing::end(bool fresh) noexcept {
  waiter_->done = true;
  if (fresh)
    asked_.open = to_ask; // one that the computer has not taken yet stays open
}

// The line so far is none. What the terminal shows of it stands alone: what comes next begins anew.
inline void typing::drop_line(auto& text) noexcept {
  if (!line_.empty())
    text.add("\n");
  line_ = {};
  escape_ = escape::none;
}

// A line of its own, in the place of one that is being typed.
inline void typing::tell(auto& text, std::string_view what) noexcept {
  drop_line(text);
  text.add(what);
  text.add("\n");
}

} // namespace vtr::usb_device
