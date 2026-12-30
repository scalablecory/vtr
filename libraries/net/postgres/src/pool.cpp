#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/io/within.hpp>
#include <vtr/postgres/database.hpp>
#include <vtr/postgres/detail/calls.hpp>
#include <vtr/postgres/detail/pool.hpp>

namespace vtr::postgres::detail {

namespace {

// After a server refused another connection, no more are asked for this long.
constexpr time::duration rest = time::seconds(1);

// The parts of an address.
struct address_parts {
  std::string_view user, host, database;
  std::uint16_t port = 5432;
};
// A port as people write it; 0 when it is none.
std::uint16_t port_of(std::string_view digits) noexcept {
  std::uint32_t value = 0;
  for (const char each : digits) {
    if (each < '0' || each > '9')
      return 0;
    value = value * 10 + static_cast<std::uint32_t>(each - '0');
    if (value > 65535)
      return 0;
  }
  return static_cast<std::uint16_t>(value);
}

// Nothing when it is none.
std::optional<address_parts> parts_of(std::string_view address) noexcept {
  const std::size_t slash = address.find('/');
  if (slash == std::string_view::npos)
    return std::nullopt;
  const std::size_t at = address.substr(0, slash).rfind('@'); // a user's name may have one
  if (at == std::string_view::npos)
    return std::nullopt;
  address_parts out{.user = address.substr(0, at), .host = {}, .database = {}};
  out.database = address.substr(slash + 1);
  std::string_view host = address.substr(at + 1, slash - at - 1);
  std::string_view port;
  if (host.starts_with('[')) {
    const std::size_t end = host.find(']');
    if (end == std::string_view::npos)
      return std::nullopt;
    port = host.substr(end + 1);
    host = host.substr(1, end - 1);
    if (!port.empty() && port[0] != ':')
      return std::nullopt;
  } else if (const std::size_t colon = host.find(':'); colon != std::string_view::npos) {
    port = host.substr(colon);
    host = host.substr(0, colon);
  }
  if (!port.empty()) {
    out.port = port_of(port.substr(1));
    if (out.port == 0)
      return std::nullopt;
  }
  out.host = host;
  if (out.user.empty() || host.empty() || out.database.empty())
    return std::nullopt;
  return out;
}

// Behind a COMMIT that nobody has heard good news of, a rollback() is no mistake.
class unless_kept {
public:
  unless_kept(line& on, std::uint32_t loan) noexcept : on_(&on), loan_(loan) {}
  unless_kept(const unless_kept&) = delete;
  unless_kept& operator=(const unless_kept&) = delete;
  ~unless_kept() {
    if (on_ != nullptr)
      on_->commit_failed(loan_);
  }
  void kept() noexcept { on_ = nullptr; }

private:
  line* on_;
  std::uint32_t loan_;
};

constexpr std::string_view commit_text = "commit";
// How long a connection stays that nobody uses.
constexpr time::duration idle_most = time::minutes(5);

[[noreturn]] void used_too_late() {
  panic("postgres: a transaction was used after its commit() or rollback()");
}

} // namespace

const char* begin_text(isolation how) noexcept {
  switch (how) {
  case isolation::read_committed:
    break;
  case isolation::repeatable_read:
    return "begin isolation level repeatable read";
  case isolation::serializable:
    return "begin isolation level serializable";
  }
  // Said also when it is the server's usual one, which its administrator can change.
  return "begin isolation level read committed";
}

std::string_view few_for(std::span<char> room, std::uint32_t all, std::size_t cores) noexcept {
  std::size_t used = 0;
  const auto say = [&](std::string_view text) {
    std::memcpy(room.data() + used, text.data(), text.size());
    used += text.size();
  };
  const auto say_number = [&](std::uint64_t value) {
    std::array<char, 20> digits;
    std::size_t at = digits.size();
    do {
      digits[--at] = static_cast<char>('0' + value % 10);
      value /= 10;
    } while (value != 0);
    say({digits.data() + at, digits.size() - at});
  };
  say("postgres: .connections = ");
  say_number(all);
  say(" for ");
  say_number(cores);
  if (all < cores) {
    say(" cores, and each needs one: configure at least ");
    say_number(cores);
    say(", or run on at most ");
    say_number(all);
  } else {
    say(" cores: a core with one lets every other statement wait while a transaction is open. "
        "Better are at least ");
    say_number(2 * cores);
  }
  return {room.data(), used};
}

// --- credentials ------------------------------------------------------------------------------

credentials* credentials::make(const database_config& from) {
  const auto parts = parts_of(from.address);
  if (!parts)
    raise_error(error::bad_address);
  const std::array<std::string_view, 5> texts{parts->user, from.password, parts->database,
                                              from.program, parts->host};
  if (!startup::valid({texts[0], texts[1], texts[2], texts[3]}))
    raise_error(error::bad_address);
  std::size_t bytes = 0;
  for (const std::string_view text : texts)
    bytes += text.size();
  void* const at = alloc::default_pool::allocate(sizeof(credentials) + bytes);
  if (at == nullptr)
    raise_error(error::no_memory);
  auto* const out = ::new (at) credentials;
  out->bytes = bytes;
  out->port = parts->port;
  auto* room = reinterpret_cast<char*>(out + 1);
  std::array<std::string_view, 5> copies;
  for (std::size_t i = 0; i < texts.size(); ++i) {
    std::copy_n(texts[i].data(), texts[i].size(), room);
    copies[i] = {room, texts[i].size()};
    room += texts[i].size();
  }
  out->who = {copies[0], copies[1], copies[2], copies[3], from.trusts_any_server};
  out->host = copies[4];
  return out;
}
void credentials::let_go() noexcept {
  if (--users != 0)
    return;
  crypto::wipe({reinterpret_cast<std::byte*>(this + 1), bytes});
  const std::size_t size = sizeof(credentials) + bytes;
  this->~credentials(); // which wipes the keys
  alloc::default_pool::deallocate(this, size);
}

// --- the pool ---------------------------------------------------------------------------------

pool::waiter::~waiter() {
  if (list_hook::linked()) {
    waiters::erase(*this);
    of->settle(); // it may have been the one whose turn it was
    return;
  }
  // Its caller left between the handing over and its next turn.
  if (got != nullptr) {
    got->roll_back();
    got->let_go();
  } else if (woken.is_set() && !resumed) {
    leave_place();
    of->settle(); // for the next one
  }
}
void pool::waiter::leave_place() noexcept {
  of->expected_ -= std::exchange(expected, false) ? 1 : 0;
}

pool::pool(exec::executor& loop, const network_calls& net, const database_config& how,
           std::uint32_t connections)
    : loop_(&loop), net_(net), who_(nullptr), most_(connections), within_(how.within),
      retry_(loop, this, [](void* own) noexcept { static_cast<pool*>(own)->settle(); }),
      tidy_(loop, this, [](void* own) noexcept { static_cast<pool*>(own)->close_idle(); }) {
  if (connections == 0 || !how.valid())
    raise_error(error::bad_config);
  who_ = credentials::make(how);
}
pool::~pool() {
  // One that has been answered, or was given a connection, and has not run since, counts.
  if (calls_ != 0)
    panic("postgres: a call still waits for an answer while its database is destroyed: the "
          "database has to outlive the tasks that use it");
  while (line* const one = lines_.pop_front())
    one->orphan();
  who_->let_go();
  alloc::default_pool::deallocate(told_, most_told * sizeof(told));
}

// --- who gets which ---------------------------------------------------------------------------

bool pool::may_open() const noexcept {
  if (count_ >= most_ || (careful_ && opening_ != 0))
    return false;
  return count_ == 0 || loop_->now() >= refused_until_;
}
void pool::open_one() noexcept {
  ++opening_;
  std::array<std::byte, 8> random;
  if (!net_.random(net_.net, random)) {
    not_opened({.code = error::no_random_numbers});
    --opening_;
    return;
  }
  std::uint64_t names = 0;
  std::memcpy(&names, random.data(), sizeof names);
  line* const one = line::make(*this, *who_, names);
  if (one == nullptr) {
    not_opened({.code = error::no_memory});
    --opening_;
    return;
  }
  ++count_;
  lines_.push_back(*one);
  if (net_.open(net_.net, *one))
    return; // where it may have ended already
  not_opened({.code = error::no_memory});
  one->ended();
}

pool::survey pool::look_around() noexcept {
  survey out;
  for (line& one : lines_) {
    if (one.looking())
      ++out.coming;
    if (one.lent())
      continue;
    if (one.takes()) {
      ++out.there;
      out.idle += one.under_way() == 0 ? 1 : 0;
      out.room += static_cast<std::uint32_t>(most_on_one - std::min(most_on_one, one.under_way()));
      if (out.best == nullptr || one.under_way() < out.best->under_way() ||
          (one.under_way() == out.best->under_way() && one.front_since() > out.best->front_since()))
        out.best = &one;
    } else if (one.stale()) {
      ++out.there;
      out.stale = &one;
    }
  }
  out.coming += opening_;
  return out;
}

line* pool::choose() noexcept {
  const survey now = look_around();
  if (now.room == 0)
    return nullptr;
  // Behind others only when no other connection can come: else one slow statement holds up a call
  // that a new connection would serve.
  if (now.idle != 0 || !more_can_come(now))
    return now.best;
  return nullptr;
}
std::uint32_t pool::places() noexcept {
  const survey now = look_around();
  const std::uint32_t all = more_can_come(now) ? now.idle : now.room;
  return all - std::min(all, expected_);
}
line* pool::lendable() noexcept {
  const survey now = look_around();
  // The last one is kept for single statements. A transaction gets it nevertheless when no other
  // has a line and one more can come, so that it does not wait for a sign-in beside a line that has
  // nothing to do. Not a second one: the server may refuse the other, and then both can wait for
  // themselves.
  if (more_can_come(now)) {
    const bool first = std::ranges::none_of(lines_, [](const line& one) { return one.lent(); });
    return now.idle != 0 && (now.there >= 2 || first) ? now.best : nullptr;
  }
  // Where it is the only one and will be, it is lent.
  return now.there >= 2 || count_ == 1 ? now.best : nullptr;
}
void pool::keep_one() noexcept {
  const survey now = look_around();
  if (now.there == 0 && now.coming == 0 && may_open())
    open_one();
}

std::uint32_t pool::waiting() const noexcept {
  std::uint32_t out = 0;
  for (const waiters* const among : {&transactions_, &singles_})
    for (auto at = among->begin(); at != among->end() && out < most_; ++at)
      ++out;
  return out;
}

void pool::serve_in_turn() noexcept {
  std::uint32_t left = places();
  while (!nobody_waits()) {
    const bool transaction_first =
        !transactions_.empty() &&
        (singles_.empty() || transactions_.front().turn < singles_.front().turn);
    if (line* const one = transaction_first ? lendable() : nullptr; one != nullptr) {
      if (expected_ != 0)
        return; // places on it may be kept: the last of those that were woken comes back here
      waiter& first = *transactions_.pop_front();
      one->lend(nullptr);
      first.got = one;
      first.woken.set();
      keep_one();
      left = places();
      continue;
    }
    // A single statement also passes a transaction that no connection can be lent to now: that one
    // waits for a transaction to end, or for a connection to open, and not for statements.
    if (singles_.empty() || left == 0)
      return;
    waiter& first = *singles_.pop_front();
    first.expected = true;
    ++expected_;
    first.woken.set();
    --left;
  }
}

void pool::settle() noexcept {
  if (nobody_waits())
    return;
  serve_in_turn();
  // A transaction can have a line as soon as those that were woken have taken their places, in the
  // same moment: none is opened for it. The last of them comes back here, also when its caller
  // goes.
  if (expected_ != 0 && !transactions_.empty() && lendable() != nullptr)
    return;
  // One more for each who still waits.
  while (true) {
    const survey now = look_around();
    if (now.coming >= waiting())
      break;
    if (now.stale != nullptr)
      now.stale->look_alive();
    else if (may_open())
      open_one();
    else
      break;
  }
  serve_in_turn(); // when no more can come, there is room behind others
  if (waiting() != 0 && count_ < most_ && loop_->now() < refused_until_)
    retry_.arm(refused_until_); // else those that wait would do so until something else happens
}

void pool::close_idle() noexcept {
  while (true) {
    const auto next =
        std::ranges::find_if(lines_, [](const line& one) { return one.idle_for(idle_most); });
    if (next == lines_.end())
      break;
    (*next).close(); // it is not idle then
  }
  const time::instant now = loop_->now();
  time::instant due = now + idle_most;
  for (const line& one : lines_)
    if (one.idle_for(time::duration::zero()))
      due = std::min(due, one.heard() + idle_most);
  if (!lines_.empty())
    tidy_.arm(due);
}

void pool::opened(line& /*which*/) noexcept {
  if (!tidy_.armed())
    tidy_.arm(loop_->now() + idle_most);
  --opening_;
  careful_ = false;
  refused_until_ = {}; // what stood in the way is over
  ++stats_.opened;
  settle();
}
void pool::fail_all(waiters& among, const opening_failure& why) noexcept {
  while (waiter* const each = among.pop_front()) {
    each->failed = why;
    each->woken.set();
  }
}
void pool::not_opened(const opening_failure& why) noexcept {
  ++stats_.failed;
  careful_ = true;
  refused_until_ = loop_->now() + rest;
  if (opening_ > 1 || std::ranges::any_of(lines_, [](const line& one) { return one.is_ready(); }))
    return; // they do with what there is, or comes
  fail_all(singles_, why);
  fail_all(transactions_, why);
}
void pool::gone(line& which, bool was_opening) noexcept {
  intrusive_list<line>::erase(which);
  if (--count_ == 0)
    careful_ = true; // the server may have ended
  if (was_opening)
    --opening_;
  settle();
}

void pool::silent(line& which) noexcept {
  which.close();
  while (true) {
    const auto next = std::ranges::find_if(lines_, [](const line& one) { return one.stale(); });
    if (next == lines_.end())
      return;
    (*next).close(); // it is not stale then
  }
}

task<line*> pool::wait(waiters& among, std::uint64_t turn, time::instant end,
                       io::cancel_token stop) {
  const time::instant from = loop_->now();
  waiter me(*this, turn);
  if (among.empty() || among.back().turn < turn)
    among.push_back(me);
  else // it had its turn before those that came while it was served: few are older
    waiters::insert(*std::ranges::find_if(among, [&](waiter& each) { return each.turn > turn; }),
                    me);
  settle();
  if (!me.woken.is_set())
    (void)co_await io::within(*loop_, end - from, stop,
                              [&](io::cancel_token token) { return me.woken.wait(token); });
  stats_.waited_for += loop_->now() - from;
  me.resumed = true;
  me.leave_place(); // its caller takes it now, before anybody else runs
  if (me.failed)
    me.failed->raise();
  if (!me.woken.is_set() && !stop.requested()) {
    const auto lent = std::ranges::count_if(lines_, [](const line& one) { return one.lent(); });
    const std::uint32_t kept_back = &among == &transactions_ ? 1 : 0;
    const bool all_lent = lent != 0 && static_cast<std::uint32_t>(lent) + kept_back >= count_;
    raise_error(all_lent ? error::all_in_transactions : error::timed_out);
  }
  // A single statement chooses anew: between the call and now the line may have gone.
  co_return std::exchange(me.got, nullptr);
}

task<line*> pool::borrow(const char* begin, io::cancel_token stop) {
  const inside here(calls_);
  line* one = nobody_waits() && expected_ == 0 ? lendable() : nullptr;
  if (one != nullptr) {
    one->lend(begin);
    keep_one();
    co_return one;
  }
  ++stats_.waited;
  one = co_await wait(transactions_, ++turns_, loop_->now() + within_, stop);
  if (one != nullptr)
    one->loan().begin = begin;
  co_return one;
}

// --- a statement ------------------------------------------------------------------------------

// Looks whether the transaction can take one more statement.
void pool::look_at(line& in, std::uint32_t loan) {
  if (in.loan().number != loan)
    used_too_late();
  if (in.loan().failed)
    raise_error(error::transaction_failed);
  if (!in.is_ready()) {
    // Also when nothing was sent yet: a commit must not say that all is well.
    in.loan().failed = true;
    raise_error(error::connection_lost);
  }
}

// Puts it on the line. Throws: out_of_space (no_memory); invalid_argument (wrong_value).
asked pool::put(line& on, const question& what) {
  request* const made = request::make(*loop_);
  if (made == nullptr) {
    on.loan().failed = what.in != nullptr;
    settle(); // somebody else may have the place
    raise_error(error::no_memory);
  }
  made->said = what.said;
  made->values = what.values;
  made->wanted = what.wanted;
  made->one_row = what.one_row;
  made->commits = what.commits;
  const bool lent = what.in != nullptr;
  if (lent) {
    made->begins = on.loan().begin;
    // COMMIT is no statement of the loan: with its answer the transaction has to be over.
    made->loan = what.commits ? 0 : what.loan;
  }
  if (const auto wrong = on.send(*made)) {
    made->free();
    on.loan().failed = lent;
    settle();
    raise_error(*wrong);
  }
  if (lent)
    on.loan().begin = nullptr;
  if (what.commits)
    on.commit_sent(); // whoever comes next stands behind it
  return {on, *made};
}

error pool::why_no_use(const question& what, error why) noexcept {
  return undone(what) || only_reads(what) ? why : error::kept_unread;
}
void pool::rows_of_no_use(const question& what, error why) { raise_error(why_no_use(what, why)); }

// Why a statement gave nothing; empty when it is to be sent once more.
std::optional<error> pool::judge(const request& one, const question& what,
                                 bool may_repeat) noexcept {
  switch (one.how) {
  case request::end::answered:
    if (*one.failure == error::maybe_done) // it failed, and may have kept a part before
      return error::maybe_done;
    if (!one.nothing_done) // it ran
      return why_no_use(what, *one.failure);
    if (one.again && may_repeat)
      return std::nullopt;
    return *one.failure;
  case request::end::unsent:
    if (may_repeat)
      return std::nullopt; // nobody has seen it: it goes to another
    return error::connection_lost;
  case request::end::lost:
    break;
  }
  return undone(what) || only_reads(what) ? one.reason : error::maybe_done;
}

// Whether nothing will be kept of a statement that was sent: its transaction has not sent its
// COMMIT yet, and from here on it cannot.
bool pool::undone(const question& what) noexcept {
  if (what.commits || what.in == nullptr || what.in->loan().number != what.loan)
    return false;
  what.in->loan().failed = true;
  return true;
}

task<asked> pool::ask(question what, io::cancel_token stop) {
  missing_unless_made guard(what.in, what.loan);
  auto out = ask_now(what, stop);
  guard.made();
  return out;
}
// Nothing in it throws for want of memory once the statement is on the line: its caller would
// take it for one that was not sent.
task<asked> pool::ask_now(question what, io::cancel_token stop) {
  const inside here(calls_);
  // Of a transaction: what is not sent is missing in it, so it must not be kept.
  line* const in = what.in;
  if (in != nullptr) {
    look_at(*in, what.loan);
    in->loan().failed = what.said.wrong != nullptr || stop.requested();
  }
  if (what.said.wrong != nullptr) {
    tell(what.said.wrong);
    raise_error(error::wrong_statement);
  }
  const time::instant end = loop_->now() + within_;
  const std::uint64_t turn = ++turns_; // also when it is sent once more
  bool forgotten = false;              // the server had lost its plan, once
  while (true) {
    if (stop.requested())
      co_return asked();
    line* on = in;
    bool last_expected = false;
    if (on == nullptr) {
      // Those that wait come first, and so do those that were woken and have not run yet.
      if (singles_.empty() && expected_ == 0)
        on = choose();
      const bool waited = on == nullptr;
      if (waited)
        ++stats_.waited;
      while (on == nullptr) {
        co_await wait(singles_, turn, end, stop);
        const bool late = loop_->now() >= end;
        if (stop.requested() || late) {
          settle(); // it may have been woken, too: that is the next one's now
          if (stop.requested())
            co_return asked();
          raise_error(error::timed_out);
        }
        on = choose();
      }
      last_expected = waited && expected_ == 0;
    }
    asked one = put(*on, what);
    if (last_expected)
      settle(); // a transaction may have waited for that
    (void)co_await io::within(*loop_, end - loop_->now(), stop,
                              [&](io::cancel_token token) { return one->over.wait(token); });
    if (!one->over.is_set()) {
      const bool kept_nothing = undone(what);
      if (stop.requested() && !what.commits)
        co_return asked();
      raise_error(kept_nothing || only_reads(what) ? error::timed_out : error::maybe_done);
    }
    if (one->how == request::end::answered && !one->failure)
      co_return one;
    if (const auto why =
            judge(*one.operator->(), what, in == nullptr && (!one->again || !forgotten)))
      raise_error(*why);
    forgotten = forgotten || one->again;
    if (loop_->now() >= end)
      raise_error(error::timed_out);
  }
}

task<void> pool::commit(line& in, std::uint32_t loan) {
  if (in.loan().number != loan)
    used_too_late();
  if (in.loan().failed) {
    in.roll_back();
    raise_error(error::transaction_failed);
  }
  if (in.loan().begin != nullptr) { // nothing was asked in it
    in.commit_sent();
    co_return;
  }
  if (!in.is_ready()) {
    in.give_back();
    raise_error(error::connection_lost);
  }
  unless_kept guard(in, loan);
  const asked one = co_await ask({.said = {commit_text, hash_of(commit_text), 0, nullptr},
                                  .in = &in,
                                  .loan = loan,
                                  .commits = true},
                                 {});
  if (one->undone)
    raise_error(error::transaction_failed);
  guard.kept();
}

task<void> pool::undo(line& in, std::uint32_t loan) {
  const inside here(calls_);
  if (in.was_kept(loan))
    used_too_late();
  if (in.loan().number != loan)
    co_return;            // its commit() has failed: there is nothing left to undo
  in.give_up_abandoned(); // else it would wait for what nobody wants any more
  request* const last = in.send_rollback();
  if (last == nullptr) {
    in.give_back();
    co_return;
  }
  const asked one(in, *last);
  in.give_back();
  (void)co_await io::within(*loop_, within_, {},
                            [&](io::cancel_token token) { return one->over.wait(token); });
}

// --- what it tells ----------------------------------------------------------------------------

database_stats pool::stats() const noexcept {
  database_stats out = stats_;
  for (const line& one : lines_) {
    out.connections += one.is_ready() ? 1 : 0;
    out.lent += one.lent() ? 1 : 0;
  }
  return out;
}

std::uint32_t pool::tell(std::string_view words) noexcept {
  if (told_ == nullptr) {
    void* const at = alloc::default_pool::allocate(most_told * sizeof(told));
    if (at == nullptr)
      return 0;
    told_ = static_cast<told*>(at);
    for (std::size_t i = 0; i < most_told; ++i)
      ::new (told_ + i) told;
  }
  if (++told_count_ == 0)
    ++told_count_;
  told& place = told_[told_count_ % most_told];
  place.number = told_count_;
  place.size = static_cast<std::uint32_t>(std::min(words.size(), place.text.size()));
  std::copy_n(words.data(), place.size, place.text.data());
  return place.number;
}
std::string_view pool::last_words() const noexcept {
  if (told_ == nullptr)
    return {};
  const told& place = told_[told_count_ % most_told];
  return {place.text.data(), place.size};
}

} // namespace vtr::postgres::detail
