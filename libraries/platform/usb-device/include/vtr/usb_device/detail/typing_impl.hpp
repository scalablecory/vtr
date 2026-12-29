// The bodies of typing.hpp.
#pragma once

#include <algorithm>
#include <vtr/usb_device/typing.hpp>

namespace vtr::usb_device {

// --- the tasks ------------------------------------------------------------------------------

// A read that has ended leaves the place, and its task waits for resume().
inline void typing::make_place() noexcept {
  if (waiter_ == nullptr || !(waiter_->done || waiter_->canceled))
    return;
  waiter_->next = std::exchange(ended_, waiter_);
  waiter_ = nullptr;
}

inline void typing::forget(const waiter& who) noexcept {
  if (waiter_ == &who)
    waiter_ = nullptr;
  for (waiter** at = &ended_; *at != nullptr; at = &(*at)->next)
    if (*at == &who) {
      *at = who.next;
      return;
    }
}

inline bool typing::resume() noexcept {
  make_place();
  if (ended_ == nullptr)
    return false;
  waiter& first = *ended_;
  ended_ = first.next;
  first.task.resume();
  return true;
}

inline void typing::begin_anew() noexcept {
  VTR_ASSERT(waiter_ == nullptr && ended_ == nullptr);
  static_cast<detail::listener&>(*this) = {.told = &hear};
  wanted_until_ = asked_at_ = came_at_ = given_at_ = {};
  border_ = next_border_ = {};
  asked_ = {};
  counts_from_ = {};
  begins_ = reads_ = heard_ = open_ = deaf_ = dropped_ = false;
  backlog_ = lost_ = skipped_ = after_cr_ = false;
  at_ = size_ = echoed_ = before_ = counted_ = 0;
  part_ = part::whole;
  escape_ = escape::none;
  line_ = {};
}

inline void typing::no_more() noexcept {
  waiter_ = ended_ = nullptr;
  begins_ = reads_ = backlog_ = false;
  wanted_until_ = {};
}

// --- the port -------------------------------------------------------------------------------

// What happens on the cable, in the middle of its poll.
inline void typing::hear(detail::listener& who, sign what, time::instant now) noexcept {
  typing& me = static_cast<typing&>(who);
  switch (what) {
  case sign::asked:
    me.to_ask = false;
    me.asked_at_ = now;
    me.asked_.quiet = me.asked_.counted = false; // it may be so late that it had been given up
    return;
  case sign::slept:
    me.asked_at_ = now;
    return;
  case sign::reset:
    me.mark_border();
    if (me.waits != 0) { // the controller has forgotten that packet
      me.waits = 0;
      const border behind = std::exchange(me.next_border_, {});
      if (!me.border_.here)
        me.border_ = behind;
      me.border_.lost = me.border_.lost || !behind.deaf;
    }
    break;
  case sign::closed:
    me.mark_border();
    break;
  case sign::again: { // of another program, perhaps, which has set the port up in its own way
    // What is on its way while nobody has answered may be the board's own, also when the echo is
    // off now.
    const bool doubtful = me.asked_.open && !me.asked_.quiet && me.asked_.after_text;
    if (doubtful) {
      me.backlog_ = true;
      me.came_at_ = now;
    }
    if (!me.to_ask) // else it is to go out yet
      me.ask(now, me.deaf_ || doubtful);
    return;
  }
  case sign::there:
    me.open_ = true;
    break;
  case sign::opened:
  case sign::came:
    break;
  }
  if (what == sign::reset || what == sign::closed) {
    me.asked_ = {};
    me.to_ask = me.deaf_ = me.open_ = false;
    return;
  }
  me.ask(now, me.open_);
  me.open_ = true;
}

inline void typing::ask(time::instant now, bool after_text) noexcept {
  to_ask = true;
  asked_ = {.open = true, .quiet = false, .after_text = after_text, .counted = false};
  asked_at_ = now;
  dropped_ = false;
}

// A line has ended. Nobody types so many so fast: a script does, or a port whose echo was switched
// on, and it goes round.
inline void typing::count_line(time::instant now) noexcept {
  if (now - counts_from_ >= time::seconds(1)) {
    counts_from_ = now;
    counted_ = 0;
  }
  if (counted_ == many_lines || ++counted_ != many_lines || to_ask)
    return;
  counts_from_ = now;
  ask(now, false); // a script's lines are given while it waits
}

// What waits came before it.
inline void typing::mark_border() noexcept {
  border& at = waits != 0 ? next_border_ : border_;
  at = {.here = true,
        .doubtful = at.doubtful || (asked_.open && !asked_.quiet && asked_.after_text),
        .deaf = at.deaf || deaf_,
        .echo = at.echo || asked_.open,
        .lost = at.lost};
}

// Whether the question's echo may be in what is taken next, or go on behind what is here.
inline bool typing::echo_may_come() const noexcept {
  if (border_.here)
    return false;
  return next_border_.here ? next_border_.echo : asked_.open;
}

inline void typing::see_whether_quiet(auto& text) noexcept {
  const bool never = to_ask && asked_.after_text; // the board's own words may still come back
  const time::instant now = text.now();
  if (!asked_.open || asked_.quiet || waits != 0 || never || text.asleep() ||
      now - came_at_ < answer_pause || now - asked_at_ < (to_ask ? asked_within : answered_within))
    return;
  asked_.quiet = true;
  if (std::exchange(deaf_, false))
    lost_ = lost_ || dropped_;
}

// --- what comes -----------------------------------------------------------------------------

inline bool typing::serve(auto& text, auto& cable) noexcept {
  if (waiter_ != nullptr && std::exchange(begins_, false))
    begin(text);
  else if (reads_ && waiter_ == nullptr)
    wanted_until_ = text.now() + patience;
  else if (reads_ && text.now() >= wanted_until_)
    begin_late(text);
  bool moved = false;
  for (bool more = true; more; moved = moved || more) {
    see_whether_quiet(text);
    const bool old = waiter_ == nullptr && text.now() >= wanted_until_;
    more = (deaf_ || backlog_ || old) && throw_away(text);
    more = take(text, cable) || more;
    more = step(text) || more;
  }
  if (text.now() - came_at_ >= backlog_ends)
    backlog_ = false; // needs_time tells it below, or asks for another poll anyhow
  reads_ = waiter_ != nullptr;
  if (reads_)
    wanted_until_ = text.now() + patience;
  const bool needed = needs_time;
  needs_time = backlog_ || (waits != 0 && waiter_ == nullptr) ||
               (echoed_ != 0 && asked_.open && waiter_ != nullptr) ||
               (waits == 0 && asked_.open && !asked_.quiet && !(to_ask && asked_.after_text));
  return moved || needs_time != needed;
}

// A read begins. What was typed too long before it is old: a command would be obeyed when it is
// forgotten. The computer may hold more of it, when the program did not poll all that time.
inline void typing::begin(auto& text) noexcept {
  if (!std::exchange(heard_, true)) {
    const auto [lost, cut, cr] = text.hear_with(*this);
    lost_ = lost;
    part_ = cut ? part::cut : part::whole;
    after_cr_ = cr;
  }
  if (text.now() >= wanted_until_)
    begin_late(text);
}

inline void typing::begin_late(auto& text) noexcept {
  (void)throw_away(text);
  backlog_ = waits != 0;
  came_at_ = text.now();
}

// The packet that waits, when there is room for it. One from behind a border waits until what came
// before the border is used.
inline bool typing::take(auto& text, auto& cable) noexcept {
  if (waits == 0 || border_.here || left() > came_.size() - packet_bytes)
    return false;
  const bool look = echo_may_come();
  std::copy(came_.begin() + at_, came_.begin() + size_, came_.begin());
  size_ = static_cast<std::uint8_t>(size_ - at_);
  at_ = 0;
  const std::size_t from = size_;
  cable.read(detail::serial_out, std::as_writable_bytes(std::span(came_).subspan(from, waits)));
  size_ = static_cast<std::uint8_t>(from + waits);
  waits = 0;
  border_ = std::exchange(next_border_, {});
  came_at_ = text.now();
  cable.receive(detail::serial_out);
  if (look)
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
    echoed_ = static_cast<std::uint8_t>(matched(so_far));
    if (so_far.ends_with(shown) || so_far.ends_with(plain))
      return sends_back(text);
  }
}

// The echo has come.
inline void typing::sends_back(auto& text) noexcept {
  echoed_ = 0;
  if (border_.here) { // to an opening that has ended: nobody is there to be told
    border_.deaf = true;
    return;
  }
  asked_ = {};
  deaf_ = true;
  (void)throw_away(text);
  lost_ = false; // this says it too
  tell(text, "[this port sends back what the board says, so nothing that is typed here is heard. "
             "On Linux this ends it: stty -F /dev/ttyACM0 raw -echo]");
}

// One character, or one thing that stands between two. False: nothing is to do now.
inline bool typing::step(auto& text) noexcept {
  if (border_.here && (border_.doubtful || border_.deaf))
    (void)throw_away(text);
  if (border_.here && left() <= hidden()) { // an echo that has begun ends with its opening
    pass_border(text);
    return true;
  }
  if (waiter_ == nullptr || waiter_->done || deaf_ || backlog_)
    return false;
  // Before a border there is no question any more: it was that of the opening before.
  const bool open = asked_.open && !border_.here && !next_border_.here;
  if (open && asked_.quiet && !std::exchange(asked_.counted, true))
    before_ = static_cast<std::uint8_t>(left());
  if (open && !asked_.quiet) {
    if (left() <= came_.size() - packet_bytes)
      return false;
    if (asked_.after_text) // it may be the board's own, and the answer comes behind it
      return throw_away(text);
  }
  if (std::exchange(lost_, false)) {
    tell(text, part_ == part::cut
                   ? "[some of what was typed is lost: press Enter, then type it again]"
                   : "[some of what was typed is lost: type it again]");
    return true;
  }
  if (open && asked_.quiet && waits == 0 && text.now() - came_at_ >= answer_pause)
    echoed_ = 0; // the rest of an echo comes at once: after a pause it was typed
  if (left() <= hidden())
    return false;
  // Who pastes much waits until the computer has read what is shown of it. Who types to a program
  // that says more than the computer reads is heard all the same.
  const time::instant now = text.now();
  const time::duration since = now - given_at_;
  if (text.heard() && text.room() < text.kept / 2 && since < slowest)
    return false;
  given_at_ = now;
  if (since >= within_a_key)
    escape_ = escape::none;
  const bool fresh = open && asked_.quiet && before_ == 0;
  if (before_ != 0)
    --before_;
  const char c = came_[at_++];
  give(text, c, fresh);
  if (waiter_->done && (c == '\r' || c == '\n'))
    count_line(now);
  return true;
}

inline void typing::pass_border(auto& text) noexcept {
  lost_ = lost_ || border_.lost;
  border_ = {};
  drop_line(text);
  part_ = part::whole;
  skipped_ = after_cr_ = false;
  backlog_ = false; // what comes next is of another opening
  at_ = size_ = echoed_ = before_ = 0;
}

// --- what is thrown away --------------------------------------------------------------------

// All that is here, but for the beginning of an echo that goes on in the next packet. False: there
// was nothing.
inline bool typing::throw_away(auto& text) noexcept {
  const bool typed = !line_.empty();
  if (typed)
    cut(text);
  const std::size_t stays = echo_may_come() ? echoed_ : 0;
  const bool any = left() > stays;
  while (left() > stays)
    lose(came_[at_++]);
  if (any)
    before_ = 0;
  return typed || any;
}

// The line has lost what is here of it.
inline void typing::cut(auto& text) noexcept {
  drop_line(text);
  part_ = part::cut;
  lost_ = true;
}

inline void typing::lose(char c) noexcept {
  if ((std::exchange(after_cr_, c == '\r') && c == '\n') || c == '\0')
    return;
  const bool ends = c == '\r' || c == '\n';
  const bool refused = part_ == part::refused; // the terminal knows of this line
  if (ends)
    skipped_ = false;
  if (ends || !refused)
    part_ = ends ? part::whole : part::cut;
  if (refused)
    return;
  // What an echoing port sent is the board's own, as far as anybody can tell.
  if (border_.here ? border_.deaf : deaf_)
    dropped_ = dropped_ || !border_.here;
  else
    lost_ = true;
}

// --- a line ---------------------------------------------------------------------------------

inline void typing::give(auto& text, char c, bool fresh) noexcept {
  if (std::exchange(after_cr_, c == '\r') && c == '\n')
    return;
  if (c == '\r')
    c = '\n';
  if (c == '\0')
    return;
  if (waiter_->line != nullptr)
    return edit(text, c, fresh);
  if (!line_.empty()) // of a read_line() that was stopped: it goes on with this key
    cut(text);
  if (c == '\n') {
    part_ = part::whole;
    skipped_ = false;
  }
  waiter_->key = c;
  end(fresh);
}

inline void typing::edit(auto& text, char c, bool fresh) noexcept {
  constexpr char backspace = '\b', del = '\x7f';
  if (c == '\n') {
    escape_ = escape::none;
    const bool more = std::exchange(skipped_, false);
    const part was = std::exchange(part_, part::whole);
    if (was != part::whole) {
      lost_ = lost_ || (more && was == part::cut);
      return;
    }
    text.add("\n");
    *waiter_->line = std::exchange(line_, {});
    return end(fresh);
  }
  if (in_escape(c))
    return;
  if (part_ != part::whole) {
    skipped_ = skipped_ || (static_cast<unsigned char>(c) > ' ' && c != del);
    return;
  }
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
  drop_line(text);
  tell(text, "[a line has at most 80 characters: this one is not taken]");
  part_ = part::refused;
}

// ESC, '[' and what follows up to a letter or '~' (the console of Linux sends a second '[' and one
// more); ESC, 'O' and one more; ESC, one of "]P_" and all up to BEL, or to ESC and one more.
inline bool typing::in_escape(char c) noexcept {
  const escape was = std::exchange(escape_, escape::none);
  if (c == '\x1b') {
    escape_ = was == escape::words ? escape::one_more : escape::begun;
    return true;
  }
  const bool control = static_cast<unsigned char>(c) < ' ';
  switch (was) {
  case escape::none:
    return false;
  case escape::begun:
    if (c == '[')
      escape_ = escape::bracket;
    else if (c == 'O')
      escape_ = escape::one_more;
    else if (c == ']' || c == 'P' || c == '_')
      escape_ = escape::words;
    return escape_ != escape::none;
  case escape::bracket:
    if (c == '[')
      escape_ = escape::one_more;
    else if (!control && (c < '@' || c > '~'))
      escape_ = escape::bracket;
    return !control;
  case escape::one_more:
    return !control;
  case escape::words:
    if (c != '\a')
      escape_ = escape::words;
    return true;
  }
  return false;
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

// A line of its own. One that is being typed is shown again behind it.
inline void typing::tell(auto& text, std::string_view what) noexcept {
  if (!line_.empty())
    text.add("\n");
  text.add(what);
  text.add("\n");
  text.add(line_.view());
}

} // namespace vtr::usb_device
