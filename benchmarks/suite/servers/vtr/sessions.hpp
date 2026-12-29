// Who a token stands for: from memcached, else from PostgreSQL. Neither has the token, only its
// SHA-256, so who reads them cannot sign in.
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/base64.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/web/filters.hpp>
#include <vtr/web/handler_task.hpp>

#include "models.hpp"
#include "services.hpp"
#include "store.hpp"

namespace shop {

using store::token_hash;

// What the filter below gives to every call that needs a token.
struct signed_in {
  customer who;
  token_hash token;
};

namespace sessions {

inline constexpr std::int64_t lifetime_s = 30 * 24 * 60 * 60;

inline token_hash hash_of(std::string_view token) {
  return crypto::sha256::hash(std::as_bytes(std::span(token)));
}
inline std::string key_of(const token_hash& token) {
  return "session:" + std::string(crypto::hex(token).view());
}
inline std::int64_t now_s(const services& with) {
  return static_cast<std::int64_t>(with.clock.unix_ms() / 1000);
}

// For another time each, so that sessions which came together do not end together.
inline time::duration time_in_cache(const services& with, std::int64_t expires_s) {
  std::array<std::byte, 1> drawn;
  if (!with.chance.fill(drawn))
    raise<io_failure>();
  const std::int64_t seconds = 150 + std::to_integer<int>(drawn[0]) * 151 / 256;
  return time::seconds(std::min(seconds, expires_s - now_s(with)));
}

// The four lines that memcached has for a session: id, end in Unix seconds, email, name.
struct kept {
  customer who;
  std::int64_t expires_s;

  [[nodiscard]] std::string text() const {
    return std::to_string(who.id) + '\n' + std::to_string(expires_s) + '\n' +
           std::string(who.email) + '\n' + std::string(who.name);
  }
  static std::optional<kept> from(std::string_view text) {
    const auto line = [&] {
      const std::string_view one = text.substr(0, text.find('\n'));
      text.remove_prefix(std::min(one.size() + 1, text.size()));
      return one;
    };
    const auto number = [](std::string_view digits) {
      std::int64_t value = 0;
      std::from_chars(digits.data(), digits.data() + digits.size(), value);
      return value;
    };
    const std::int64_t id = number(line()), end = number(line());
    const std::string_view email = line();
    if (id == 0)
      return std::nullopt;
    return kept{{.id = id, .name = text, .email = email}, end};
  }
};

// The same customer with texts that live as long as the request: those of an answer go with it.
inline customer in(alloc::arena& arena, const customer& who) {
  const auto name = arena.copy(who.name), email = arena.copy(who.email);
  if (!name || !email)
    raise<out_of_space>();
  return {.id = who.id, .name = *name, .email = *email};
}

// The token of a new session, for who has shown the right password.
inline task<login_answer> begin(services& with, alloc::arena& arena, const customer& who) {
  std::array<std::byte, 32> secret;
  if (!with.chance.fill(secret))
    raise<io_failure>();
  const auto token = arena.copy(crypto::base64url(secret));
  if (!token)
    raise<out_of_space>();
  const token_hash hash = hash_of(*token);
  const std::int64_t end = now_s(with) + lifetime_s;
  const timebase::utc_time expires_at{.posix = end};
  co_await store::sign_in(with.database, hash, who.id, expires_at);

  const auto none = co_await with.sessions.get(key_of(hash));
  const std::string text = kept{who, end}.text();
  (void)co_await with.sessions.fill(none, text, time_in_cache(with, end));
  co_return login_answer{.token = *token, .expires_at = at(expires_at)};
}

// First where it is true, then where it is copied.
inline task<void> end(services& with, const token_hash& token) {
  co_await store::sign_out(with.database, token);
  (void)co_await with.sessions.remove(key_of(token));
}

} // namespace sessions

using not_signed_in = web::unauthorized_t<"Bearer", "not_signed_in">;

// Runs before every call but the login.
inline web::handler_task<web::result<signed_in, not_signed_in>>
who_asks(services& with, web::field<"authorization"> given, web::arena& arena) {
  constexpr std::string_view scheme = "Bearer ";
  if (!http::iequal(given.value.substr(0, scheme.size()), scheme)) // RFC 9110 11.1: in any case
    co_return not_signed_in{};
  const token_hash token = sessions::hash_of(given.value.substr(scheme.size()));
  const std::string key = sessions::key_of(token);

  const auto copy = co_await with.sessions.get(key);
  if (copy)
    if (const auto one = sessions::kept::from(copy.text());
        one && one->expires_s > sessions::now_s(with))
      co_return signed_in{sessions::in(arena, one->who), token};

  const auto row = co_await store::session_of(with.database, arena, token);
  if (!row)
    co_return not_signed_in{};
  const customer who{.id = row->id, .name = row->name, .email = row->email};
  const std::string text = sessions::kept{who, row->expires_at.posix}.text();
  (void)co_await with.sessions.fill(copy, text,
                                    sessions::time_in_cache(with, row->expires_at.posix));
  co_return signed_in{who, token};
}

} // namespace shop
