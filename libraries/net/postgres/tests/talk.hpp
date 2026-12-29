// A session and a made-up server that talk without a network, for the tests of the session.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/statement.hpp>
#include <vtr/postgres/testing/made_up_database.hpp>
#include <vtr/testing/testing.hpp>

namespace talk {

using namespace vtr;
using postgres::exchange;
using postgres::session;

inline postgres::statement_text text(std::string_view literal, std::size_t values) {
  return {literal, postgres::detail::hash_of(literal), static_cast<std::uint16_t>(values), nullptr};
}

// A statement of the test, and what came of it.
template <class T>
struct asked : exchange {
  std::vector<std::string> bodies; // of its rows
  std::string words;               // that the server said when it failed
  bool over = false;

  template <class... V>
  asked(std::string_view literal, const std::tuple<V...>& given) {
    const auto kept = std::make_shared<const std::tuple<V...>>(given);
    said = text(literal, sizeof...(V));
    values = postgres::view_of(*kept);
    given_ = kept;
    if constexpr (!std::is_void_v<T>)
      wanted = postgres::detail::wanted_by<T>;
  }
  [[nodiscard]] std::vector<T> as_rows() const {
    std::array<postgres::detail::column_place, postgres::detail::wanted_by<T>.size()> where;
    std::copy_n(places().begin(), where.size(), where.begin());
    std::vector<T> out;
    for (const std::string& body : bodies)
      out.push_back(postgres::detail::row_as<T>(std::as_bytes(std::span(body)), where));
    return out;
  }

private:
  std::shared_ptr<const void> given_; // the values, which `values` looks at
};

// The body of the last message that hear() gave to a session, whose words look into it.
inline std::vector<std::byte> last_body;

// The bytes of one statement, which are as many as the session said.
inline std::string sent(session& line, exchange& one) {
  std::string bytes(line.size_of(one), '\0');
  postgres::message_writer out(std::as_writable_bytes(std::span(bytes)));
  line.send(one, out);
  CHECK_EQ(out.size(), bytes.size());
  return bytes;
}

// Gives the session what a server said, message by message. The first event that ends the
// connection is returned; `on` gets each of the others.
template <class On>
std::optional<session::event> hear(session& line, std::string_view bytes, On on) {
  while (!bytes.empty()) {
    const auto all = std::as_bytes(std::span(bytes));
    const auto head = postgres::read_head(all);
    REQUIRE(head.has_value() && head->size != 0 && head->size <= all.size());
    // As a copy of its own size, so that a sanitizer sees a read behind its end.
    std::vector<std::byte>& body = last_body;
    body = std::vector<std::byte>(all.begin() + 5, all.begin() + head->size);
    const auto got = line.take(head->kind, body);
    if (got.what == session::event::ended || got.what == session::event::broken)
      return got.what;
    on(got, std::string_view(reinterpret_cast<const char*>(body.data()), body.size()));
    bytes.remove_prefix(head->size);
  }
  return std::nullopt;
}

// The start of a connection to a server that asks for no password.
inline void greet(postgres::testing::server_side& server) {
  std::string body = postgres::testing::whole_number(0x0003'0000, 4) + "user";
  body += '\0';
  body += "a";
  body += '\0';
  body += '\0';
  server.take(postgres::testing::whole_number(static_cast<std::int64_t>(body.size()) + 4, 4) +
              body);
}

// Hears a whole answer to statements of one type T.
template <class T>
std::optional<session::event> hear_all(session& line, std::string_view bytes) {
  return hear(line, bytes, [&](session::taken got, std::string_view body) {
    if (got.whose == nullptr)
      return;
    auto& mine = static_cast<asked<T>&>(*got.whose);
    if (got.what == session::event::row)
      mine.bodies.emplace_back(body);
    if (got.what == session::event::failed)
      mine.words = line.words().message;
    if (got.what == session::event::finished)
      mine.over = true;
  });
}

} // namespace talk
