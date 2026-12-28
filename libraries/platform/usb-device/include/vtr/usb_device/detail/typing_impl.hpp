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
  own_ = {};
  begins_anew_ = true;
  begins_ = reads_ = heard_ = open_ = deaf_ = dropped_ = false;
  backlog_ = lost_ = skipped_ = after_cr_ = false;
  at_ = size_ = echoed_ = before_ = sure_ = typed_ = 0;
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
    if (me.asked_.aside)
      return;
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
  case sign::again: // of another program, perhaps, which has set the port up in its own way
    me.asked_.vouches = false;
    if (me.to_ask) // it is to go out yet
      return;
    me.ask(now, me.deaf_);
    return;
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
  // Nothing went out before it in this opening, or that was serial.hpp's `opening` after it began,
  // when a terminal has set the port up.
  me.asked_.vouches = true;
  me.open_ = true;
}

inline void typing::ask(time::instant now, bool after_text) noexcept {
  to_ask = true;
  asked_ = {.open = true, .quiet = false, .after_text = after_text, .counted = false};
  asked_at_ = now;
  dropped_ = false;
  sure_ = 0;
}

inline void typing::ask_about_this(time::instant now) noexcept {
  ask(now, true);
  asked_.vouches = true;
  sure_ = static_cast<std::uint8_t>(left());
}

// What waits came before it.
inline void typing::mark_border() noexcept {
  border& at = waits != 0 ? next_border_ : border_;
  at = {.here = true, .deaf = at.deaf || deaf_, .echo = at.echo || asked_.open, .lost = at.lost};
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
  if (asked_.stale && !to_ask) {
    (void)throw_away(text); // it came in one go with what went, and the echo may be off by now
    return ask_about_this(now);
  }
  asked_.quiet = true;
  if (asked_.vouches && !to_ask) // what went out before it does not come any more
    forget_words(text, asked_behind);
  if (std::exchange(deaf_, false))
    lost_ = lost_ || dropped_;
}

// --- the board's own words ------------------------------------------------------------------

inline void typing::see_what_was_said(auto& text) noexcept {
  const time::instant now = text.now();
  if (waits != 0 || left() != 0) { // some of it is here, or in the computer
    own_.moved_at = now;
  } else if (now - own_.moved_at >= comes_back_within) {
    own_.moved_at = now;
    asked_.aside = false;
    own_.old = std::exchange(own_.newer, own_.seen.at);
    own_.old_unknown = std::exchange(own_.newer_unknown, false);
    own_.other = false;
  }
  const detail::progress far = text.far(), last = std::exchange(own_.seen, far);
  own_.other = own_.other || far.end != last.end;
  // When much is said without a pause, the next lines are in the place of those that went out.
  const auto replaced = [&](std::uint32_t from) {
    return own_.other && far.at != from && far.end - from > text.kept;
  };
  own_.old_unknown = own_.old_unknown || replaced(own_.old);
  own_.newer_unknown = own_.newer_unknown || replaced(own_.newer) || far.first != last.first ||
                       far.missing < last.missing;
  // A key in the middle of a line is shown at once, unless a whole line may come back. The first
  // one of a line may be the beginning of one whose rest the computer has not read yet.
  own_.here = own_.old_unknown || own_.newer_unknown || text.said_since(own_.old) ||
              (line_.empty() && far.at != own_.old);
  // A paste without a pause, of which more is shown than is kept, is asked about on its way: were
  // its echo switched on, it would go round for ever. Nothing waits for that answer.
  if (open_ && !own_.other && !to_ask && left() != 0 && far.at - asked_behind > text.kept) {
    to_ask = true;
    if (!asked_.open)
      asked_ = {.open = true, .quiet = true, .counted = true};
    asked_.aside = asked_.quiet;
  }
}

// What went out before `place` does not come back.
inline void typing::forget_words(auto& text, std::uint32_t place) noexcept {
  own_.old = own_.newer = place;
  own_.old_unknown = false;
  own_.newer_unknown = text.far().end - place > text.kept;
}

// It looks at the next line as a whole, before a character of it is used.
inline auto typing::tell_whose(auto& text) noexcept -> whose {
  std::string_view next(&came_[at_], left());
  if (after_cr_ != next.starts_with('\n') && (after_cr_ || next.starts_with('\n')))
    own_.other = begins_anew_ = true; // the last line ended with CR alone, or this one does with LF
  if (!own_.here && typed_ == 0)      // nothing had gone out when it came
    typed_ = static_cast<std::uint8_t>(left());
  if (typed_ != 0)
    return whose::typed;
  const std::size_t skip = after_cr_ && next.starts_with('\n') ? 1 : 0;
  next.remove_prefix(skip);
  if (next.empty()) {
    typed_ = 1;
    return whose::typed;
  }
  const std::size_t end = std::min(next.find_first_of("\r\n"), next.size());
  const bool ended = end != next.size(), full = next.size() > came_.size() - packet_bytes;
  const bool more = !full && text.now() - came_at_ < answer_pause;
  if (!ended && more)
    return whose::wait;
  bool own = ended || end >= text.long_enough;
  const std::string_view heard = next.substr(0, end);
  const bool begins = line_.empty() && part_ == part::whole; // or a line that was typed goes on
  const bool answered = asked_.open && asked_.quiet && asked_.vouches;
  if (answered && sure_ >= skip + end + (ended ? 1 : 0)) {
    own = false; // it was asked about, and else a sentence that is said all the time never came
  } else if (own_.old_unknown || own_.newer_unknown) {
    // Behind a question as before it: somebody who types to a program that says so much is heard.
    own = own &&
          !(answered && before_ != 0 && !text.said(own_.old, heard, ended, begins && begins_anew_));
  } else if (own && !text.said(own_.old, heard, ended, begins && begins_anew_)) {
    // The end of a line that was typed, behind another line: Linux sends it back with two line
    // ends.
    const std::string_view behind = next.substr(end);
    own = begins && ended && !heard.empty() && text.said(own_.old, heard, true, true);
    constexpr std::string_view two = "\r\n\r\n", bare = "\n\n";
    if (own && more && behind.size() < two.size() &&
        (two.starts_with(behind) || bare.starts_with(behind)))
      return whose::wait;
    own = own && (behind.starts_with(two) || behind.starts_with(bare));
  }
  // The board ends its lines with CR LF, which comes back as that, or as two line ends. A
  // terminal's Enter is a CR alone, and a script's line has an LF: those were typed.
  if (own && ended) {
    if (end + 1 != next.size())
      own = next[end + 1] == '\n';
    else if (more)
      return whose::wait;
    else
      own = full || border_.here || next_border_.here;
  }
  typed_ = static_cast<std::uint8_t>(skip + end + (ended ? 1 : 0));
  own_.found = own && !own_.old_unknown && !own_.newer_unknown;
  if (own)
    return whose::own;
  begins_anew_ = part_ != part::whole;
  return whose::typed;
}

// --- what comes -----------------------------------------------------------------------------

inline bool typing::serve(auto& text, auto& cable) noexcept {
  if (heard_)
    see_what_was_said(text);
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
  if (backlog_ && text.now() - came_at_ >= backlog_ends) {
    backlog_ = false;
    moved = true;
  }
  own_.seen.end = text.far().end; // up to here this reader has said it
  reads_ = waiter_ != nullptr;
  if (reads_)
    wanted_until_ = text.now() + patience;
  const bool needed = needs_time;
  needs_time = backlog_ || ((own_.here || lost_) && waiter_ != nullptr) ||
               (waits != 0 && waiter_ == nullptr) ||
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
    own_.seen = text.far();
    own_.old = own_.newer = own_.seen.at;
    // When that went out, nobody has noted, nor whether the port has been set up since.
    own_.newer_unknown = open_ && own_.old != 0;
    asked_.vouches = asked_.vouches && !own_.newer_unknown;
    own_.moved_at = text.now();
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
  begins_anew_ = begins_anew_ || text.now() - came_at_ >= answer_pause;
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
  if (border_.here && border_.deaf)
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
  // All waits for the answer. When there is no more room, that is behind it, and each line is
  // looked at alone, up to the first that the board has said.
  if (open && !asked_.quiet) {
    if (left() <= came_.size() - packet_bytes)
      return false;
    if (asked_.suspects)
      return throw_away(text);
  }
  // The rest of an echo comes at once: after a pause it was typed.
  const bool paused = waits == 0 && text.now() - came_at_ >= answer_pause;
  if (open && asked_.quiet && paused)
    echoed_ = 0;
  const bool none = left() <= hidden();
  const whose is = none ? whose::wait : tell_whose(text);
  // Once for all that is lost: not while more of it may come.
  if (lost_ && (is == whose::typed || (none && paused))) {
    lost_ = false;
    tell(text, part_ == part::cut
                   ? "[some of what was typed is lost: press Enter, then type it again]"
                   : "[some of what was typed is lost: type it again]");
    return true;
  }
  if (is == whose::wait)
    return false;
  if (is == whose::own) {
    // It waits for the answer to a question. A closed port cannot be asked, and when there is no
    // room to wait, the line goes; when it is known to be the board's, with all that is behind it.
    const bool closed = border_.here || next_border_.here;
    const bool too_late = before_ != 0 && !asked_.vouches; // somebody has set the port up since
    if (!closed && !too_late && (!open || asked_.quiet)) {
      typed_ = 0;
      ask_about_this(text.now());
      return true;
    }
    begins_anew_ = true;
    asked_.stale = asked_.stale || (open && !asked_.quiet);
    if (own_.found) {
      asked_.suspects = asked_.suspects || !closed;
      return throw_away(text);
    }
    if (!line_.empty())
      cut(text);
    for (; typed_ != 0; --typed_)
      lose(use());
    return true;
  }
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
  if (typed_ != 0)
    --typed_;
  give(text, use(), fresh);
  return true;
}

inline void typing::pass_border(auto& text) noexcept {
  lost_ = lost_ || border_.lost;
  border_ = {};
  drop_line(text);
  part_ = part::whole;
  skipped_ = after_cr_ = false;
  // What comes next is of another opening, whose text goes out behind its question.
  backlog_ = false;
  // A question that is not its first was asked behind some of that text.
  if (!asked_.open || asked_.vouches)
    forget_words(text, asked_.open && !to_ask ? asked_behind : text.far().at);
  at_ = size_ = echoed_ = before_ = sure_ = typed_ = 0;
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
    lose(use());
  if (any)
    before_ = typed_ = 0;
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
    text.end_shown();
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
    asked_.open = to_ask || asked_.aside; // one that the computer has not taken yet stays open
}

// The line so far is none. What the terminal shows of it stands alone: what comes next begins anew.
inline void typing::drop_line(auto& text) noexcept {
  if (!line_.empty())
    text.end_shown();
  line_ = {};
  escape_ = escape::none;
}

// A line of its own. One that is being typed is shown again behind it.
inline void typing::tell(auto& text, std::string_view what) noexcept {
  own_.other = true;
  if (!line_.empty())
    text.end_shown();
  text.add(what);
  text.add("\n");
  text.add(line_.view());
}

} // namespace vtr::usb_device
