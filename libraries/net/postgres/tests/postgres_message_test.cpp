// Messages as bytes and back (message.hpp), and what a server's code means (error.hpp).
#include "server_bytes.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using std::string_view_literals::operator""sv;
using postgres::error;

TEST_CASE("postgres: a message's head needs five bytes and a length that can be") {
  server::body head;
  head.number('Z', 1).number(5, 4).number('I', 1);
  const std::span<const std::byte> all = head;
  CHECK(!postgres::read_head(all.first(4)));
  const auto ready = postgres::read_head(all.first(5));
  REQUIRE(ready.has_value());
  CHECK_EQ(ready->kind, 'Z');
  CHECK_EQ(ready->size, 6u);

  const auto size_for = [](std::uint32_t length) {
    server::body one;
    one.number('D', 1).number(length, 4);
    return postgres::read_head(one)->size;
  };
  CHECK_EQ(size_for(3), 0u);
  CHECK_EQ(size_for(4), 5u);
  CHECK_EQ(size_for(0x7fff'fffe), 0x7fff'ffffu);
  CHECK_EQ(size_for(0x7fff'ffff), 0u);
  CHECK_EQ(size_for(0xffff'ffff), 0u);
}

TEST_CASE("postgres: what stands behind a body's end reads as zeros, and is told") {
  server::body body;
  body.number(7, 2).text("ab").number(1, 1);
  postgres::body_reader reader(body);
  CHECK_EQ(reader.two(), 7);
  CHECK_EQ(reader.text(), "ab"sv);
  CHECK(!reader.ended());
  CHECK_EQ(reader.four(), 0u);
  CHECK(!reader.whole());
  CHECK_EQ(reader.byte(), 0);
  CHECK(!reader.ended());

  server::body open;
  open.raw("no end");
  postgres::body_reader text(open);
  CHECK(text.text().empty());
  CHECK(!text.whole());
}

TEST_CASE("postgres: an error's fields are read, those of later servers passed over") {
  server::body body;
  body.raw("S").text("FEHLER").raw("V").text("ERROR").raw("C").text("23505");
  body.raw("M").text("duplicate key").raw("D").text("Key (id)=(1)").raw("H").text("another");
  body.raw("P").text("14").raw("t").text("orders").raw("c").text("id").raw("n").text("orders_pkey");
  body.raw("?").text("of a later version").number(0, 1);
  const auto words = postgres::read_words(body);
  REQUIRE(words.has_value());
  CHECK_EQ(words->severity, "ERROR"sv);
  CHECK_EQ(words->code, "23505"sv);
  CHECK_EQ(words->message, "duplicate key"sv);
  CHECK_EQ(words->detail, "Key (id)=(1)"sv);
  CHECK_EQ(words->hint, "another"sv);
  CHECK_EQ(words->position, "14"sv);
  CHECK_EQ(words->table, "orders"sv);
  CHECK_EQ(words->column, "id"sv);
  CHECK_EQ(words->constraint, "orders_pkey"sv);

  // Without its last 0, without a code, and with something behind the end.
  const std::span<const std::byte> all = body;
  CHECK(!postgres::read_words(all.first(all.size() - 1)));
  server::body no_code;
  no_code.raw("M").text("something").number(0, 1);
  CHECK(!postgres::read_words(no_code));
  body.number(0, 1);
  CHECK(!postgres::read_words(body));
  CHECK(!postgres::read_words({}));
}

TEST_CASE("postgres: columns and values end where their message ends") {
  auto described = server::row_description({{"id", 20}, {"name", 25}});
  postgres::columns_reader columns(described);
  CHECK_EQ(columns.left(), 2u);
  const auto first = columns.next();
  REQUIRE(first.has_value());
  CHECK_EQ(first->name, "id"sv);
  CHECK_EQ(first->type, 20u);
  CHECK(!columns.ended());
  CHECK_EQ(columns.next()->type, 25u);
  CHECK(columns.ended());
  CHECK(!columns.next());
  const std::span<const std::byte> cut = std::span(described.bytes).first(20);
  postgres::columns_reader broken(cut);
  CHECK(!broken.next());
  CHECK(!broken.ended());

  const auto row = server::data_row({"abc", std::nullopt, ""});
  postgres::values_reader values(row);
  CHECK_EQ(values.left(), 3u);
  CHECK_EQ(values.next().size(), 3u);
  CHECK(values.next().data() == nullptr);
  const auto empty = values.next();
  CHECK(empty.data() != nullptr);
  CHECK(empty.empty());
  CHECK(values.ended());
  CHECK(values.next().data() == nullptr);

  server::body long_value;
  long_value.number(1, 2).number(4, 4).raw("abc");
  postgres::values_reader short_row(long_value);
  CHECK(short_row.next().data() == nullptr);
  CHECK(!short_row.ended());
}

TEST_CASE("postgres: a command's tag says how many rows it touched") {
  CHECK_EQ(postgres::rows_of("INSERT 0 5"), 5u);
  CHECK_EQ(postgres::rows_of("SELECT 1234567890123"), 1234567890123u);
  CHECK_EQ(postgres::rows_of("CREATE TABLE"), 0u);
  CHECK_EQ(postgres::rows_of("ROLLBACK"), 0u);
  CHECK_EQ(postgres::rows_of("UPDATE "), 0u);
  CHECK_EQ(postgres::rows_of("UPDATE 99999999999999999999"), 0u);
  CHECK_EQ(postgres::rows_of(""), 0u);
}

TEST_CASE("postgres: written messages have their lengths, and the first one no kind") {
  std::array<std::byte, 64> room;
  postgres::message_writer out(room);
  out.begin();
  out.four(0x0003'0000);
  out.text("user");
  out.end();
  out.begin('Q');
  out.two(0x0102);
  out.end();
  server::body expected;
  expected.number(13, 4).number(0x0003'0000, 4).text("user");
  expected.number('Q', 1).number(6, 4).number(0x0102, 2);
  REQUIRE(out.size() == expected.bytes.size());
  CHECK(std::ranges::equal(out.written(), expected.bytes));
}

TEST_CASE("postgres: a server's code is told by what the program can do about it") {
  using postgres::meaning_of;
  CHECK(meaning_of("23505") == error::already_exists);
  CHECK(meaning_of("23503") == error::missing_reference);
  CHECK(meaning_of("23502") == error::not_null);
  CHECK(meaning_of("23514") == error::check_failed);
  CHECK(meaning_of("40001") == error::serialization);
  CHECK(meaning_of("40P01") == error::deadlock);
  CHECK(meaning_of("55P03") == error::lock_unavailable);
  CHECK(meaning_of("25P02") == error::transaction_failed);
  CHECK(meaning_of("42501") == error::not_allowed);
  CHECK(meaning_of("42P01") == error::wrong_statement);
  CHECK(meaning_of("22P02") == error::wrong_value);
  CHECK(meaning_of("28P01") == error::wrong_password);
  CHECK(meaning_of("3D000") == error::no_such_database);
  CHECK(meaning_of("53300") == error::all_places_taken);
  CHECK(meaning_of("57P03") == error::starting_up);
  CHECK(meaning_of("57014") == error::refused);
  CHECK(meaning_of("") == error::refused);
  CHECK(postgres::worth_another_try(error::deadlock));
  CHECK(!postgres::worth_another_try(error::maybe_done));
}

namespace {
template <class Kind>
bool raised_as(error code) {
  void (*volatile const raise)(error) = &postgres::raise_error;
  try {
    raise(code);
  } catch (const Kind& e) {
    return e.is(code);
  } catch (...) {
    return false;
  }
  return false;
}
} // namespace

TEST_CASE("postgres: each error is thrown as the kind that its header names") {
  for (const error code :
       {error::bad_config, error::fewer_than_cores, error::bad_address, error::no_such_database,
        error::wrong_statement, error::wrong_value, error::not_allowed, error::unlike_struct,
        error::null_value, error::kept_unread})
    CHECK(raised_as<invalid_argument>(code));
  for (const error code :
       {error::nobody_answers, error::all_places_taken, error::starting_up, error::connection_lost,
        error::maybe_done, error::timed_out, error::all_in_transactions})
    CHECK(raised_as<connection_failure>(code));
  for (const error code :
       {error::wrong_password, error::sign_in_unsupported, error::server_unproven})
    CHECK(raised_as<authentication_failure>(code));
  for (const error code :
       {error::already_exists, error::missing_reference, error::check_failed, error::not_null,
        error::serialization, error::deadlock, error::lock_unavailable, error::transaction_failed,
        error::refused, error::too_many_rows})
    CHECK(raised_as<state_conflict>(code));
  CHECK(raised_as<protocol_failure>(error::broken_protocol));
  CHECK(raised_as<out_of_space>(error::no_memory));
  CHECK(raised_as<io_failure>(error::no_random_numbers));
}
