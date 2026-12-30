#include <algorithm>
#include <new>
#include <vtr/core/panic.hpp>
#include <vtr/postgres/detail/line.hpp>
#include <vtr/postgres/detail/pool.hpp>

namespace vtr::postgres::detail {

namespace {
// How long an abandoned statement may go on before the server is asked to give it up.
constexpr time::duration patience = time::seconds(1);
// How long a connection on which nothing comes is taken for one whose server is there, and how
// long the server has to say that it is.
constexpr time::duration trusted_for = time::seconds(30);
constexpr time::duration alive_within = time::seconds(2);
// The words of a failure that are kept.
constexpr std::size_t most_words = 500;
} // namespace

// --- request ----------------------------------------------------------------------------------

request* request::make(exec::executor& loop) noexcept {
  void* const at = alloc::default_pool::allocate(sizeof(request));
  return at == nullptr ? nullptr : ::new (at) request(loop);
}
void request::free() noexcept {
  this->~request();
  alloc::default_pool::deallocate(this, sizeof(request));
}

void opening_failure::raise() const {
  if (domain == nullptr)
    raise_error(code);
  if (general == errc::no_space)
    throw out_of_space(general, domain, detail);
  throw connection_failure(general, domain, detail);
}

// --- out_bytes --------------------------------------------------------------------------------

std::span<std::byte> out_bytes::more(std::size_t count) noexcept {
  if (room_ - size_ < count) {
    const std::size_t room = std::max({size_ + count, room_ * 2, std::size_t{4096}});
    auto* const bytes = static_cast<std::byte*>(alloc::default_pool::allocate(room));
    if (bytes == nullptr)
      return {};
    std::copy_n(bytes_, size_, bytes);
    alloc::default_pool::deallocate(bytes_, room_);
    bytes_ = bytes;
    room_ = room;
  }
  return {bytes_ + size_, count};
}
void out_bytes::clear() noexcept {
  size_ = 0;
  if (room_ > kept)
    drop();
}
void out_bytes::drop() noexcept {
  alloc::default_pool::deallocate(bytes_, room_);
  bytes_ = nullptr;
  size_ = room_ = 0;
}

// --- line -------------------------------------------------------------------------------------

line* line::make(pool& of, credentials& who, std::uint64_t names) noexcept {
  void* const at = alloc::default_pool::allocate(sizeof(line));
  return at == nullptr ? nullptr : ::new (at) line(of, who, names);
}
line::line(pool& of, credentials& who, std::uint64_t names) noexcept
    : pool_(&of), loop_(&of.loop()), who_(&who), session_(names) {
  ++who.users;
  watch_.of = this;
  watch_.on_fire = &time_came;
}
line::~line() {
  loop_->disarm(watch_);
  who_->let_go();
}
void line::let_go() noexcept {
  if (--holders_ != 0)
    return;
  this->~line();
  alloc::default_pool::deallocate(this, sizeof(line));
}

std::span<std::byte> line::room() noexcept {
  const auto room = in.room([&](block&, block& more) {
    // An answer that goes on there has a share of it, so that its rows hang together.
    auto* const front = static_cast<request*>(session_.front());
    if (front != nullptr && !front->abandoned && front->came.count != 0)
      front->came.blocks.add(more);
  });
  if (room.empty())
    reason_ = error::no_memory;
  return room;
}

bool line::ready(std::optional<startup::cancel_key> key) noexcept {
  if (closing())
    return false;
  state_ = state::ready;
  heard_ = loop_->now();
  key_ = key;
  pool_->opened(*this);
  return true;
}
void line::not_ready(opening_failure why, const server_words& told) noexcept {
  if (std::exchange(refused_, true) || pool_ == nullptr)
    return;
  if (!told.message.empty())
    why.told = tell(told);
  pool_->not_opened(why);
}

bool line::idle_for(time::duration time) const noexcept {
  return state_ == state::ready && !lent_ && !looking_ && !canceling_ && under_way() == 0 &&
         loop_->now() - heard_ >= time;
}
bool line::stale() const noexcept { return idle_for(trusted_for); }
void line::look_alive() noexcept {
  heard_ = loop_->now(); // without memory it is trusted once more
  request* const question = request::make(*loop_);
  if (question == nullptr)
    return;
  question->only_sync = true;
  if (send(*question))
    return question->free();
  looking_ = true;
  leave(*question);
  // A call with little time has to have some left for another connection.
  loop_->disarm(watch_);
  loop_->arm(watch_, loop_->now() + std::min(alive_within, pool_->within() / 2));
}

bool line::take_messages() noexcept {
  heard_ = loop_->now();
  while (true) {
    const auto message = in.next(session::most_message * 2 - 1);
    if (!message) {
      reason_ = error::broken_protocol;
      return false;
    }
    if (message->kind == '\0')
      return true;
    if (!take(message->kind, message->body, message->at))
      return false;
  }
}

bool line::take(char kind, std::span<const std::byte> body, std::size_t at) noexcept {
  const auto got = session_.take(kind, body);
  auto* const whose = static_cast<request*>(got.whose);
  switch (got.what) {
  case session::event::nothing:
    return true;
  case session::event::row:
    if (whose->came.count++ == 0)
      whose->came.at = at;
    whose->came.blocks.add(in.current());
    return true;
  case session::event::failed:
    words_of(*whose);
    return true;
  case session::event::finished: {
    // A single statement that leaves a transaction open would put the next ones into it, and is
    // undone with it. One in a transaction after which there is none has run on its own, or those
    // behind it do: BEGIN was refused, or a function has ended it. The connection ends in both
    // cases, and what became of those that are on their way nobody knows.
    const bool open = session_.in_transaction();
    const bool lent = whose->loan != 0;
    const bool left = lent != open;
    if (lent && whose->loan == loan_.number)
      loan_.failed = loan_.failed || !open || session_.transaction_failed();
    if (left)
      whose->reason = reason_ = error::maybe_done;
    finish(*whose, left && !whose->nothing_done ? request::end::lost : request::end::answered);
    if (pool_ == nullptr)
      return !left;
    if (left)
      pool_->count_left();
    else if (!closing())
      pool_->answered(under_way());
    return !left;
  }
  case session::event::notice:
    if (pool_ != nullptr)
      pool_->count_notice();
    return true;
  case session::event::ended:
    if (whose != nullptr)
      words_of(*whose);
    return false;
  case session::event::broken:
    reason_ = error::broken_protocol;
    return false;
  }
  return false;
}

void line::words_of(request& one) noexcept {
  if (pool_ == nullptr || one.abandoned)
    return;
  if (!session_.misfit()) {
    one.told = tell(session_.words());
    return;
  }
  std::array<char, most_words> room;
  one.told = pool_->tell(explain(*session_.misfit(), room));
}
std::uint32_t line::tell(const server_words& words) noexcept {
  std::array<char, most_words> room;
  std::size_t size = 0;
  const auto add = [&](std::string_view before, std::string_view text) {
    if (text.empty())
      return;
    for (const std::string_view part : {before, text}) {
      const std::size_t fits = std::min(part.size(), room.size() - size);
      std::copy_n(part.data(), fits, room.data() + size);
      size += fits;
    }
  };
  add("", words.message);
  add("; ", words.detail);
  add("; ", words.hint);
  add("; constraint ", words.constraint);
  add("; SQLSTATE ", words.code);
  return pool_->tell({room.data(), size});
}

void line::finish(request& one, request::end how) noexcept {
  ++finished_;
  front_since_ = heard_;
  if (!one.abandoned) {
    one.how = how;
    one.over.set();
    return;
  }
  --abandoned_;
  looking_ = false; // while it does, there is no other
  one.free();
  if (!stuck_ && abandoned_ != 0)
    return;
  loop_->disarm(watch_);
  if (abandoned_ != 0) {
    seen_ = finished_;
    loop_->arm(watch_, loop_->now() + patience);
  }
  if (std::exchange(stuck_, false) && pool_ != nullptr)
    pool_->settle();
}

std::optional<error> line::add(request& one, bool follows) noexcept {
  const std::uint64_t size = session_.size_of(one);
  if (size > session::most_message)
    return error::wrong_value;
  const auto room = gathers_.more(static_cast<std::size_t>(size));
  if (room.empty())
    return error::no_memory;
  // Statements that go out together, or in one transaction, do not stand behind anybody else's.
  const bool same_loan = lent_ && sent_in_ == loan_.number;
  sent_in_ = lent_ ? loan_.number : 0;
  if (under_way() == 0)
    front_since_ = loop_->now();
  else if (pool_ != nullptr && !same_loan && !follows)
    pool_->count_behind();
  one.at = added_;
  message_writer out(room);
  session_.send(one, out);
  added_ += size;
  gathers_.added(static_cast<std::size_t>(size));
  return std::nullopt;
}
std::optional<error> line::send(request& one) noexcept {
  const auto wrong = add(one, false);
  if (!wrong)
    bell.ring();
  return wrong;
}
std::span<std::byte> line::to_send() noexcept {
  if (closing() || canceling_) // the cancel request must not hit what would go out now
    return {};
  going_.swap(gathers_);
  given_ = added_;
  return going_.all();
}

void line::leave(request& one) noexcept {
  one.abandoned = true;
  if (one.loan != 0 && one.loan == loan_.number)
    loan_.failed = true; // whether it was done nobody will hear
  one.forget_rows();
  one.came = {};
  ++abandoned_;
  if (!watch_.armed() && !closing()) {
    seen_ = finished_;
    loop_->arm(watch_, loop_->now() + patience);
  }
}

void line::time_came(exec::timer* self) noexcept { static_cast<watch*>(self)->of->look(); }

// So much of a batch is left, and nobody waits for any of it, that no statement can go behind it.
// Then the line ends: a cancel request ends one statement alone.
bool line::all_for_nobody() const noexcept {
  return under_way() == abandoned_ && abandoned_ > pool::most_on_one;
}
// Somebody left a second ago, or the server was asked to give a statement up and did not. As
// long as answers come, or somebody waits for the first one, the line is left alone: a late
// caller does not end the statements of others.
void line::look() noexcept {
  if (abandoned_ == 0 || closing())
    return;
  if (looking_ && seen_ == finished_)
    return pool_->silent(*this);
  if (stuck_ && seen_ == finished_)
    return close();
  if (all_for_nobody() && seen_ != finished_) // else what runs for long is given up first
    return close();
  if (seen_ != finished_ || !static_cast<const request*>(session_.front())->abandoned) {
    seen_ = finished_;
    loop_->arm(watch_, loop_->now() + patience);
    return;
  }
  stuck_ = true;
  loop_->arm(watch_, loop_->now() + pool_->within());
  give_up_abandoned();
}
void line::give_up_abandoned() noexcept {
  if (abandoned_ == 0 || under_way() != abandoned_) // it could hit one that somebody waits for
    return;
  if (!key_ || canceling_ || looking_ || closing())
    return;
  canceling_ = true;
  hold();
  if (!pool_->cancel(*this))
    cancel_ended(false);
}
void line::cancel_ended(bool in_doubt) noexcept {
  canceling_ = false;
  // It may still come, and hit whatever runs here by then; or it ended one of very many.
  if ((in_doubt || all_for_nobody()) && !closing())
    close();
  if (!gathers_.empty())
    bell.ring();
  if (pool_ != nullptr)
    pool_->settle();
  let_go();
}

void line::close() noexcept {
  state_ = state::closing;
  loop_->disarm(watch_);
  over_.request_cancel();
  bell.ring_later(*loop_);
}
void line::ended() noexcept {
  const bool was_opening = state_ == state::opening;
  state_ = state::closing;
  loop_->disarm(watch_);
  while (auto* const one = static_cast<request*>(session_.give_up())) {
    one->reason = reason_;
    // A refusal that came before the end is an answer.
    finish(*one, one->nothing_done   ? request::end::answered
                 : one->at >= given_ ? request::end::unsent
                                     : request::end::lost);
  }
  loop_->disarm(watch_);
  if (pool_ != nullptr)
    std::exchange(pool_, nullptr)->gone(*this, was_opening);
  let_go();
}
void line::orphan() noexcept {
  if (lent_)
    panic("postgres: a transaction outlives its database: end it first");
  pool_ = nullptr;
  close();
}

// --- the loan ---------------------------------------------------------------------------------

void line::lend(const char* begin) noexcept {
  VTR_ASSERT(!lent_);
  lent_ = true;
  if (++loans_ == 0)
    ++loans_;
  loan_ = {loans_, begin, false};
  hold();
}
void line::give_back() noexcept {
  lent_ = false;
  loan_ = {};
  if (pool_ != nullptr)
    pool_->settle();
}
void line::commit_sent() noexcept {
  kept_ = loan_.number;
  give_back();
}
request* line::send_rollback() noexcept {
  if (loan_.begin != nullptr || closing())
    return nullptr;
  constexpr std::string_view text = "rollback";
  request* const last = request::make(*loop_);
  if (last != nullptr) {
    last->said = {text, hash_of(text), 0, nullptr};
    if (!send(*last))
      return last;
    last->free();
  }
  close(); // which rolls it back, too
  return nullptr;
}
void line::roll_back() noexcept {
  if (request* const last = send_rollback())
    leave(*last);
  give_back();
}

} // namespace vtr::postgres::detail
