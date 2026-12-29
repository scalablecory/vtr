#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/session.hpp>

namespace vtr::postgres {
namespace detail {

// A statement that a connection knows by a name. It stays as long as the connection, since its
// text is a literal: there are as many as the program has.
struct plan {
  std::uint64_t hash; // of the text and the types
  std::string_view text;
  std::span<const std::uint32_t> types;
  std::uint32_t number = 0; // of its name; 0: the server does not know it, or no more
  std::uint32_t stale = 0;  // a name that the server still has and nobody uses
  // The body of its RowDescription, once there was one.
  std::byte* columns = nullptr;
  std::uint32_t columns_size = 0;
  bool gives_rows = false;
  // The type that the columns were compared with last, and where they go there.
  const wanted_column* compared = nullptr;
  std::array<column_place, members::most_members> places{};
};

} // namespace detail

namespace {

using detail::mismatch;
using detail::plan;
using detail::row_check;

constexpr std::size_t name_size = 17; // 'v' and sixteen digits; none for 0

// The name of a prepared statement on its connection. It is counted from a random number: a
// pooler between us and the server lends one server's connection to several clients, and a Bind
// must not find the statement that another one prepared there.
struct plan_name {
  std::array<char, name_size> digits;
  std::size_t size = 0;
  plan_name(std::uint64_t from, std::uint32_t number) noexcept : digits{} {
    if (number == 0)
      return;
    const std::uint64_t name = from + number;
    digits[0] = 'v';
    for (std::size_t i = 1; i < name_size; ++i)
      digits[i] = "0123456789abcdef"[name >> (4 * (name_size - 1 - i)) & 15];
    size = name_size;
  }
  [[nodiscard]] std::string_view text() const noexcept { return {digits.data(), size}; }
};
constexpr std::size_t named(std::uint32_t number) noexcept {
  return (number == 0 ? 0 : name_size) + 1;
}

constexpr std::uint64_t head = message_head::bytes;
constexpr std::uint64_t run_size = head + 1 + 4;

void put_run(message_writer& out) noexcept {
  out.begin('E');
  out.text(""); // the portal without a name
  out.four(0);  // all rows
  out.end();
}

std::uint64_t key_of(const exchange& one) noexcept {
  std::uint64_t hash = one.said.hash;
  for (const std::uint32_t type : one.values.types)
    hash = (hash ^ type) * 0x100'0000'01b3;
  return hash;
}

} // namespace

session::~session() {
  VTR_ASSERT(first_ == nullptr); // whoever sent it waits for it
  for (std::uint32_t at = 0; at < places_; ++at) {
    plan* const one = plans_[at];
    if (one == nullptr)
      continue;
    alloc::default_pool::deallocate(one->columns, one->columns_size);
    alloc::default_pool::deallocate(one, sizeof(plan));
  }
  alloc::default_pool::deallocate(plans_, places_ * sizeof(plan*));
}

bool session::grow() noexcept {
  const std::uint32_t more = places_ == 0 ? 32 : places_ * 2;
  auto* const room = static_cast<plan**>(alloc::default_pool::allocate(more * sizeof(plan*)));
  if (room == nullptr)
    return false;
  std::fill_n(room, more, nullptr);
  for (std::uint32_t at = 0; at < places_; ++at) {
    if (plans_[at] == nullptr)
      continue;
    std::uint32_t to = static_cast<std::uint32_t>(plans_[at]->hash) & (more - 1);
    while (room[to] != nullptr)
      to = (to + 1) & (more - 1);
    room[to] = plans_[at];
  }
  alloc::default_pool::deallocate(plans_, places_ * sizeof(plan*));
  plans_ = room;
  places_ = more;
  return true;
}

// The plan of a statement, made when it is new; null without memory for it.
plan* session::find(const exchange& one) noexcept {
  if (kept_ * 2 >= places_ && !grow())
    return nullptr;
  const std::uint64_t hash = key_of(one);
  std::uint32_t at = static_cast<std::uint32_t>(hash) & (places_ - 1);
  for (; plans_[at] != nullptr; at = (at + 1) & (places_ - 1)) {
    const plan& there = *plans_[at];
    if (there.hash == hash && there.text == one.said.text &&
        std::ranges::equal(there.types, one.values.types))
      return plans_[at];
  }
  void* const room = alloc::default_pool::allocate(sizeof(plan));
  if (room == nullptr)
    return nullptr;
  plans_[at] = ::new (room) plan{.hash = hash, .text = one.said.text, .types = one.values.types};
  ++kept_;
  return plans_[at];
}

std::uint64_t session::size_of(exchange& one) noexcept {
  if (one.only_sync)
    return head;
  one.plan_ = one.said.hash != 0 ? find(one) : nullptr;
  one.prepares_ = one.plan_ == nullptr || one.plan_->number == 0;
  one.closes_ = one.plan_ != nullptr && one.prepares_ ? one.plan_->stale : 0;
  one.number_ = one.plan_ == nullptr ? 0 : one.prepares_ ? names_ + 1 : one.plan_->number;
  const std::uint64_t values = one.values.types.size();
  const std::uint64_t name = named(one.number_);
  std::uint64_t size = head + 1 + name + 2 + 2 * values + 2 + one.values.size + 2 + 2; // Bind
  size += run_size + head;                                                             // Sync
  if (one.begins != nullptr)
    size += head + 1 + std::string_view(one.begins).size() + 1 + 2 + // Parse
            head + 1 + 1 + 2 + 2 + 2 + run_size;                     // Bind
  if (one.closes_ != 0)
    size += head + 1 + named(one.closes_);
  if (one.prepares_)
    size += head + name + one.said.text.size() + 1 + 2 + 4 * values + // Parse
            head + 1 + name;                                          // Describe
  return size;
}

void session::send(exchange& one, message_writer& out) noexcept {
  // What became of it when it was sent before is no answer to this time.
  one.failure.reset();
  one.rows = 0;
  one.touched = 0;
  one.nothing_done = one.undone = one.again = false;
  if (one.only_sync) {
    out.begin('S');
    out.end();
    one.plan_ = nullptr;
    one.prepares_ = false;
    one.closes_ = 0;
    one.at_ = step::ready;
    return append(one);
  }
  if (one.begins != nullptr) {
    out.begin('P');
    out.text("");
    out.text(one.begins);
    out.two(0);
    out.end();
    out.begin('B');
    out.text("");
    out.text("");
    out.two(0);
    out.two(0);
    out.two(0);
    out.end();
    put_run(out);
  }
  const auto count = static_cast<std::uint16_t>(one.values.types.size());
  const plan_name name(first_name_, one.number_);
  if (one.closes_ != 0) {
    out.begin('C');
    out.byte('S');
    out.text(plan_name(first_name_, one.closes_).text());
    out.end();
    one.plan_->stale = 0;
  }
  if (one.prepares_) {
    if (one.plan_ != nullptr)
      one.plan_->number = ++names_;
    out.begin('P');
    out.text(name.text());
    out.text(one.said.text);
    out.two(count);
    for (const std::uint32_t type : one.values.types)
      out.four(type);
    out.end();
    out.begin('D');
    out.byte('S');
    out.text(name.text());
    out.end();
  }
  out.begin('B');
  out.text("");
  out.text(name.text());
  out.two(count);
  for (const std::uint16_t format : one.values.formats)
    out.two(format);
  out.two(count);
  if (count != 0)
    one.values.put(out, one.values.of);
  out.two(1); // all columns in the binary form
  out.two(1);
  out.end();
  put_run(out);
  out.begin('S');
  out.end();

  one.at_ = one.begins != nullptr ? step::begin_parsed : step::begun;
  if (one.begins == nullptr)
    go_on(one);
  append(one);
}
void session::append(exchange& one) noexcept {
  one.next_ = nullptr;
  (last_ == nullptr ? first_ : last_->next_) = &one;
  last_ = &one;
  ++count_;
}

// To the next answer that the server owes for it.
void session::go_on(exchange& one) noexcept {
  switch (one.at_) {
  case step::begun:
    one.at_ = one.closes_ != 0 ? step::closed : one.prepares_ ? step::parsed : step::bound;
    break;
  case step::closed:
    one.at_ = one.prepares_ ? step::parsed : step::bound;
    break;
  default:
    one.at_ = static_cast<step>(static_cast<std::uint8_t>(one.at_) + 1);
    break;
  }
}

exchange* session::give_up() noexcept {
  exchange* const one = first_;
  if (one == nullptr)
    return nullptr;
  first_ = one->next_;
  if (first_ == nullptr)
    last_ = nullptr;
  --count_;
  return one;
}

session::taken session::fail(exchange& one, error code) noexcept {
  one.failure = code;
  return {event::failed, &one};
}

session::taken session::take(char kind, std::span<const std::byte> body) noexcept {
  words_ = {};
  misfit_.reset();
  switch (kind) {
  case 'S': // a setting has changed
    return {leaves_texts_alone(body) ? event::nothing : event::broken};
  case 'A': // a notification: nobody here listens, but a function may have asked for them
    return {event::nothing};
  case 'N': {
    const auto said = read_words(body);
    if (!said)
      return {event::broken};
    words_ = *said;
    return {event::notice};
  }
  case 'E':
    return take_error(body);
  default:
    break;
  }
  if (first_ == nullptr)
    return {event::broken};
  exchange& one = *first_;
  const auto owed = [&](step this_one) {
    if (one.at_ != this_one || !body.empty())
      return taken{event::broken};
    go_on(one);
    return taken{event::nothing};
  };
  switch (kind) {
  case '1':
    return owed(one.at_ == step::begin_parsed ? step::begin_parsed : step::parsed);
  case '2':
    if (one.at_ == step::begin_bound)
      return owed(step::begin_bound);
    return one.at_ == step::bound && body.empty() ? bind(one) : taken{event::broken};
  case '3':
    return owed(step::closed);
  case 't': // the types of the values, which were said with them or are texts
    if (one.at_ != step::described)
      return {event::broken};
    go_on(one);
    return {event::nothing};
  case 'T':
  case 'n':
    if (one.at_ != step::columns || (kind == 'n' && !body.empty()))
      return {event::broken};
    return take_columns(one, body, kind == 'T');
  case 'D':
    return one.at_ == step::rows ? take_row(one, body) : taken{event::broken};
  case 'I': // there was no statement in the text
    return owed(step::rows);
  case 'C': {
    body_reader reader(body);
    const std::string_view tag = reader.text();
    if ((one.at_ != step::rows && one.at_ != step::begun) || !reader.ended())
      return {event::broken};
    if (one.at_ == step::rows) {
      one.touched = rows_of(tag);
      one.undone = one.commits && tag == "ROLLBACK";
    }
    go_on(one);
    return {event::nothing};
  }
  case 'Z':
    return finish(body);
  default: // COPY among them, which a function cannot start
    return {event::broken};
  }
}

session::taken session::finish(std::span<const std::byte> body) noexcept {
  exchange& one = *first_;
  const char status = body.size() == 1 ? static_cast<char>(body[0]) : '\0';
  if (one.at_ != step::ready || (status != 'I' && status != 'T' && status != 'E'))
    return {event::broken};
  status_ = status;
  return {event::finished, give_up()};
}

session::taken session::take_error(std::span<const std::byte> body) noexcept {
  const auto said = read_words(body);
  if (!said)
    return {event::broken};
  words_ = *said;
  if (first_ == nullptr)
    return {event::ended};
  exchange& one = *first_;
  // One that commits as it goes had begun, outside of a transaction: a part of it may be kept.
  const bool in_part = one.said.effect == statement_effect::may_commit && one.at_ == step::rows &&
                       one.begins == nullptr && status_ == 'I';
  // The severity says whether the connection ends: a function may raise any code as an ERROR.
  if (said->severity == "FATAL" || said->severity == "PANIC") {
    if (one.nothing_done)
      return {event::ended, &one}; // that was said before
    // Whether it is kept nobody knows, but where the server's administrator ended a statement that
    // had not come to its end: COMMIT may have done its work by then, and so may the end of a
    // statement of its own, behind its tag.
    if (said->code == "57P01" && one.at_ != step::ready && !one.commits && !in_part) {
      one.failure = meaning_of(said->code);
      one.nothing_done = true;
    } else {
      one.failure.reset();
    }
    return {event::ended, &one};
  }

  if (one.closes_ != 0 && one.at_ <= step::closed && one.plan_->stale == 0)
    one.plan_->stale = one.closes_; // the server passed over it
  plan* const known =
      one.plan_ != nullptr && one.plan_->number == one.number_ ? one.plan_ : nullptr;
  if (one.prepares_ && one.at_ < step::bound) {
    if (known != nullptr)
      known->number = 0;
  } else if (!one.prepares_ && one.at_ == step::bound &&
             (said->code == "26000" || said->code == "0A000")) {
    // A name that the server has no more, or whose columns have changed with their table.
    if (known != nullptr) {
      known->number = 0;
      known->stale = said->code == "0A000" ? one.number_ : 0;
    }
    one.again = one.begins == nullptr;
  }
  one.failure = in_part ? error::maybe_done : meaning_of(said->code);
  one.nothing_done = !in_part;
  one.at_ = step::ready;
  return {event::failed, &one};
}

// The columns of a statement that was prepared with this exchange.
session::taken session::take_columns(exchange& one, std::span<const std::byte> body,
                                     bool any) noexcept {
  go_on(one);
  if (plan* const mine = one.plan_; mine != nullptr && mine->number == one.number_) {
    alloc::default_pool::deallocate(mine->columns, mine->columns_size);
    mine->columns_size = 0;
    mine->compared = nullptr;
    mine->gives_rows = any;
    mine->columns = static_cast<std::byte*>(alloc::default_pool::allocate(body.size() + 1));
    if (mine->columns == nullptr) {
      mine->number = 0; // so it is prepared again, with its columns
    } else {
      mine->columns_size = static_cast<std::uint32_t>(body.size() + 1);
      std::ranges::copy(body, mine->columns);
    }
  }
  if (one.wanted.empty() || one.failure)
    return {event::nothing};
  if (any)
    misfit_ = detail::match(body, one.wanted, std::span(one.places_).first(one.wanted.size()));
  else
    misfit_ = mismatch{mismatch::what::no_rows, {}, {}, nullptr, 0};
  if (!misfit_)
    return {event::nothing};
  if (misfit_->why == mismatch::what::broken_message)
    return {event::broken};
  return fail(one, error::unlike_struct);
}

// BindComplete: from here on come the rows, whose columns are compared now if this exchange has
// not asked for them itself.
session::taken session::bind(exchange& one) noexcept {
  go_on(one);
  if (one.prepares_ || one.wanted.empty() || one.failure)
    return {event::nothing};
  plan& mine = *one.plan_;
  if (mine.columns == nullptr || mine.columns_size == 0)
    return fail(one, error::no_memory); // there was none to keep them
  if (mine.compared != one.wanted.data()) {
    const auto columns = std::span<const std::byte>(mine.columns, mine.columns_size - 1);
    const auto places = std::span(mine.places).first(one.wanted.size());
    if (mine.gives_rows)
      misfit_ = detail::match(columns, one.wanted, places);
    else
      misfit_ = mismatch{mismatch::what::no_rows, {}, {}, nullptr, 0};
    if (misfit_) {
      mine.compared = nullptr;
      return fail(one, error::unlike_struct);
    }
    mine.compared = one.wanted.data();
  }
  one.places_ = mine.places;
  return {event::nothing};
}

session::taken session::take_row(exchange& one, std::span<const std::byte> body) noexcept {
  if (one.wanted.empty() || one.failure)
    return {event::nothing};
  if (one.one_row && one.rows == 1)
    return fail(one, error::too_many_rows);
  const auto places = std::span<const detail::column_place>(one.places_).first(one.wanted.size());
  const auto found = detail::check_row(body, one.wanted, places);
  switch (found.what) {
  case row_check::good:
    ++one.rows;
    return {event::row, &one};
  case row_check::null_value:
    misfit_ = mismatch{mismatch::what::null_value, {}, found.member, nullptr, 0};
    return fail(one, error::null_value);
  case row_check::wrong_value:
    misfit_ = mismatch{mismatch::what::wrong_value, {}, found.member, nullptr, 0};
    return fail(one, error::wrong_value);
  case row_check::broken_message:
    break;
  }
  return {event::broken};
}

} // namespace vtr::postgres
