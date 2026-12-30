#include <algorithm>
#include <array>
#include <utility>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/memcached/detail/keeper.hpp>

namespace vtr::memcached {

const char* describe(trouble what) noexcept {
  switch (what) {
  case trouble::none:
    break;
  case trouble::nobody_answers:
    return "nobody answers there";
  case trouble::silent:
    return "the server says nothing";
  case trouble::hung_up:
    return "the server hung up";
  case trouble::crowded:
    return "the server takes no more connections (memcached's option -c says how many)";
  case trouble::not_understood:
    return "what answers is no memcached of version 1.6 or later";
  case trouble::no_memory:
    return "this program has no memory for a connection";
  }
  return "no trouble";
}

namespace detail {

namespace {

// The console hears of a server that is away once in this time.
constexpr time::duration told_every = time::minutes(1);

std::string_view good(const key_text& key) {
  if (key.text().empty())
    raise<invalid_argument>(error::bad_key);
  return key.text();
}

// Whole seconds, none of them lost: a part of one is one. For more than nothing.
std::uint32_t seconds_of(time::duration time) noexcept {
  const std::int64_t second = time::seconds(1).ns;
  const std::int64_t whole = time.ns / second + (time.ns % second != 0 ? 1 : 0);
  return static_cast<std::uint32_t>(std::min<std::int64_t>(whole, most_seconds));
}

} // namespace

std::optional<place> place_of(std::string_view address) noexcept {
  place out;
  std::string_view host = address;
  std::string_view port;
  if (address.starts_with('[')) {
    const std::size_t end = address.find(']');
    if (end == std::string_view::npos)
      return std::nullopt;
    host = address.substr(1, end - 1);
    port = address.substr(end + 1);
  } else if (const std::size_t colon = address.find(':'); colon != std::string_view::npos) {
    host = address.substr(0, colon);
    port = address.substr(colon);
  }
  if (!port.empty()) {
    const auto number = charconv::to_integer<std::uint16_t>(port.substr(1));
    if (port[0] != ':' || !number || *number == 0)
      return std::nullopt;
    out.port = *number;
  }
  // What stands in a longer address (a URL, a user's name) or is no letter: a name with it would
  // only fail later, and be taken for a server that is away.
  const bool odd = std::ranges::any_of(host, [](char each) {
    const auto byte = static_cast<unsigned char>(each);
    return byte <= 0x20 || byte == 0x7f || each == '/' || each == '@';
  });
  if (host.empty() || host.size() > place::most_host || odd)
    return std::nullopt;
  std::ranges::copy(host, out.letters.data());
  out.letter_count = static_cast<std::uint8_t>(host.size());
  return out;
}

keeper::keeper(exec::executor& loop, const network_calls& net, const cache_config& how)
    : loop_(&loop), net_(net), within_(how.within), largest_value_(how.largest_value) {
  if (!how.valid())
    raise<invalid_argument>(error::bad_config);
  const auto where = place_of(how.address);
  if (!where)
    raise<invalid_argument>(error::bad_address);
  where_ = *where;
}
keeper::~keeper() {
  if (inside_ != 0)
    panic("memcached: a call to it is still there, begun or not, while a cache is destroyed: the "
          "cache has to outlive the tasks that use it");
  if (line_ != nullptr)
    line_->close(trouble::none);
}

// --- the connection ---------------------------------------------------------------------------

line* keeper::now(bool waits) noexcept {
  if (line_ == nullptr && loop_->now() >= away_until_)
    open();
  if (line_ == nullptr || (doubtful_ && !line_->proven() && !waits) || line_->is_quiet())
    return nullptr;
  return line_;
}
void keeper::open() noexcept {
  line* const one = line::make(*this);
  if (one == nullptr)
    return gone(false, trouble::no_memory);
  line_ = one; // until gone(), which can come before net_.open returns
  if (one->send({.what = command::kind::alive}, {}, nullptr) && net_.open(net_.net, *one))
    return;
  one->close(trouble::no_memory);
  one->ended();
}
void keeper::answered() noexcept {
  ++counts_.opened;
  doubtful_ = false;
  if (std::exchange(told_, false) && net_.tell != nullptr)
    net_.tell(net_.net, "memcached: the server answers again");
}
void keeper::gone(bool was_useful, trouble why) noexcept {
  line_ = nullptr;
  if (why == trouble::none)
    return;
  counts_.last_trouble = why;
  if (was_useful && why == trouble::hung_up)
    return;
  doubtful_ = true;
  away_until_ = loop_->now() + rest;
  tell(why);
}
void keeper::tell(trouble why) noexcept {
  const time::instant now = loop_->now();
  if (net_.tell == nullptr || now < silent_until_)
    return;
  silent_until_ = now + told_every;
  told_ = true;
  std::array<char, 512> room;
  std::size_t size = 0;
  const auto say = [&](std::string_view text) {
    std::ranges::copy(text, room.data() + size);
    size += text.size();
  };
  say("memcached: ");
  say(where_.host());
  say(", port ");
  say(charconv::digits(where_.port));
  say(": ");
  say(describe(why));
  say(". While that is so, nothing is found there and nothing is kept.");
  net_.tell(net_.net, {room.data(), size});
}

// --- the calls --------------------------------------------------------------------------------

bool keeper::ask(const command& what, std::span<const std::byte> value, call& who,
                 bool surely) noexcept {
  ++counts_.calls;
  line* const on = now(surely);
  const bool waits = on != nullptr && !on->is_open();
  const bool behind = on != nullptr && on->is_busy();
  const bool in_vain = on != nullptr && what.what == command::kind::get && on->is_late();
  if (on == nullptr || in_vain || !on->send(what, value, &who)) {
    ++counts_.unanswered;
    return false;
  }
  counts_.waited += waits ? 1 : 0;
  counts_.behind += behind ? 1 : 0;
  return true;
}
// Behind its wait: what the server made of it.
answer::kind keeper::said(const call& who, io::cancel_token stop) noexcept {
  const answer::kind out = who.said();
  if (out == answer::kind::more)
    counts_.unanswered += stop.requested() ? 0 : 1; // its caller's end is not the server's
  else if (out == answer::kind::refused || out == answer::kind::too_large)
    ++counts_.refused;
  return out;
}

task<fillable> keeper::get(inside, key_text key, io::cancel_token stop) {
  call me(*loop_, good(key));
  const command what{.what = command::kind::get, .key = key.text(), .seconds = place_seconds};
  open_place to_fill;
  me.place = &to_fill;
  if (stop.requested() || !ask(what, {}, me))
    co_return fillable(held_bytes());
  (void)co_await me.wait(stop);
  if (said(me, stop) == answer::kind::place)
    co_return fillable(std::move(to_fill));
  co_return fillable(std::move(me.value));
}
task<found> keeper::find(inside, key_text key, io::cancel_token stop) {
  call me(*loop_, good(key));
  if (!stop.requested() && ask({.what = command::kind::get, .key = key.text()}, {}, me)) {
    (void)co_await me.wait(stop);
    (void)said(me, stop);
  }
  co_return found(std::move(me.value));
}
// Whatever ends it before the server has done or refused it for good, `at` is given back.
task<bool> keeper::fill(inside, open_place at, value_view value, keep_time keep_for,
                        io::cancel_token stop) {
  if (at.on() == nullptr) {
    counts_.calls += at.lost() ? 1 : 0;
    counts_.unanswered += at.lost() ? 1 : 0;
    co_return false;
  }
  if (at.on()->of() != this)
    panic("memcached: a fill for what the get of another cache did not find");
  const std::span<const std::byte> bytes = value.bytes();
  const std::optional<time::duration> time = keep_for.time();
  if (stop.requested() || (time && *time <= time::duration::zero()))
    co_return false;
  if (bytes.size() > largest_value_) {
    ++counts_.calls;
    ++counts_.refused;
    co_return false;
  }
  if (at.on()->is_stuck()) {
    ++counts_.calls;
    ++counts_.unanswered;
    co_return false;
  }
  call me(*loop_, at.key());
  const command what{.what = command::kind::fill,
                     .key = at.key(),
                     .token = at.token(),
                     .value_size = static_cast<std::uint32_t>(bytes.size()),
                     .seconds = time ? seconds_of(*time) : 0};
  if (!ask(what, bytes, me))
    co_return false;
  (void)co_await me.wait(stop);
  const answer::kind got = said(me, stop);
  const bool overtaken = got == answer::kind::not_found || got == answer::kind::not_kept;
  counts_.overtaken += overtaken ? 1 : 0;
  if (overtaken || got == answer::kind::done)
    at.used();
  co_return got == answer::kind::done;
}
task<removal> keeper::remove(inside, key_text key, io::cancel_token stop, bool surely) {
  call me(*loop_, good(key));
  if (stop.requested() || !ask({.what = command::kind::remove, .key = key.text()}, {}, me, surely))
    co_return removal::unsure;
  (void)co_await me.wait(stop);
  const answer::kind got = said(me, stop);
  const bool gone = got == answer::kind::done || got == answer::kind::not_found;
  co_return gone ? removal::gone : removal::unsure;
}
task<void> keeper::remove_surely(inside here, key_text key) {
  const removal is = co_await remove(std::move(here), key, {}, true);
  if (is != removal::gone)
    raise<connection_failure>(error::not_confirmed);
}

cache_stats keeper::stats() const noexcept {
  cache_stats out = counts_;
  out.connected = line_ != nullptr && line_->proven();
  return out;
}

} // namespace detail
} // namespace vtr::memcached
