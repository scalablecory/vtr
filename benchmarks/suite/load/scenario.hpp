// What a run asks for when it is more than one page: a scenario, which draws the call of each
// request, writes it, and knows what its answer has to be. make_scenario() has them by name.
//
// One scenario serves all threads of the tool. A request keeps its `call`, 16 bytes from which
// its text and its right answer are made again, so tens of thousands of requests on their way
// cost next to nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "cold.hpp"

namespace load {

// Random numbers (SplitMix64). The same seed gives the same ones.
class draws {
public:
  explicit constexpr draws(std::uint64_t seed) noexcept : state_(seed) {}
  constexpr std::uint64_t next() noexcept {
    std::uint64_t z = state_ += 0x9E3779B97F4A7C15U;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9U;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBU;
    return z ^ (z >> 31);
  }
  // One of 0 to `count` - 1. With the counts here, of 10,000 at most, none is likelier than
  // another by more than one part in 10^15.
  constexpr std::uint32_t below(std::uint32_t count) noexcept {
    return static_cast<std::uint32_t>(next() % count);
  }

private:
  std::uint64_t state_;
};

// One request of a scenario.
struct call {
  std::uint64_t drawn = 0;   // from which its details are made
  std::uint32_t session = 0; // which of the sessions it carries, from 1 on; 0: none
  std::uint8_t number = 0;   // which of scenario::calls() it is
  bool cold = false;         // its session is one that no cache can have
};
static_assert(sizeof(call) == 16);

// The words of a request. The strings are used again for the next one.
struct request_text {
  std::string_view method = "GET";
  std::string path;
  std::string token; // empty: none
  std::string body;  // JSON; empty: none
};

// The header fields that these words need, beside the ones that every request has, as
// `add(name, value)`. The value of one lies in `value`, which is used again.
template <class Add>
void fields_of(const request_text& words, std::string& value, Add&& add) {
  if (!words.token.empty()) {
    value = "Bearer ";
    value += words.token;
    add("authorization", value);
  }
  if (!words.body.empty())
    add("content-type", std::string_view("application/json"));
  if (words.method != "GET") {
    value = std::to_string(words.body.size());
    add("content-length", value);
  }
}

// For a wire's fill(), when all requests are the same.
struct no_calls {
  constexpr call operator()(std::size_t) const noexcept { return {}; }
};

class scenario {
public:
  // More bytes than any path, token and body have together.
  static constexpr std::size_t most_text = 512;
  // More bytes than any right answer has.
  static constexpr std::size_t most_content = 64 * 1024;

  scenario() = default;
  scenario(const scenario&) = delete;
  scenario& operator=(const scenario&) = delete;
  virtual ~scenario() = default;

  // The names of its calls, for the table: "GET /products". They live as long as the scenario.
  [[nodiscard]] virtual std::span<const std::string_view> calls() const noexcept = 0;
  // The next request, which any thread may ask for. One that `warms` the server brings every
  // session into its cache in turn, and none that is to stay out of it.
  [[nodiscard]] virtual call next(draws& random, bool warms) noexcept = 0;
  // One of the call `number`, for a first look at the server.
  [[nodiscard]] virtual call one_of(std::size_t number, draws& random) noexcept = 0;
  // Writes a request over the last one in `out`.
  virtual void write(const call& one, request_text& out) const = 0;
  // Whether this is the right answer: the status, and every byte that can be known beforehand.
  [[nodiscard]] virtual std::uint16_t right_status(const call& one) const noexcept = 0;
  [[nodiscard]] virtual bool is_right(const call& one, std::string_view content) const = 0;
  // Whether it does something each time that it is sent. It is never sent twice then, and on a
  // connection of HTTP/1.1 nothing is sent before its answer (RFC 9112 9.3.2).
  [[nodiscard]] virtual bool acts(const call& one) const noexcept = 0;

  // How many rows a right answer to the call `number` stands for, in the database: more, or fewer.
  struct new_rows {
    int orders = 0, sessions = 0;
  };
  [[nodiscard]] virtual new_rows leaves(std::size_t) const noexcept { return {}; }
  // Whether the call `number` carries a session, for which the server asks its cache.
  [[nodiscard]] virtual bool has_session(std::size_t) const noexcept { return false; }
  // The number of the customer who sends it.
  [[nodiscard]] virtual std::uint32_t customer_of(const call&) const noexcept { return 0; }

  // Of the sessions that are used once: the number of the next one, how many there are, and
  // whether there were too few, so that the run was not what it should be.
  struct cold_use {
    std::uint32_t next = 1;
    std::uint32_t last = 0;
    bool too_few = false;
  };
  // Nothing: this scenario has none.
  [[nodiscard]] virtual std::optional<cold_use> cold() const noexcept { return std::nullopt; }
};

// What stands beside a scenario's name on the command line.
struct scenario_choice {
  std::string name;
  std::uint32_t count = 0; // rows, for the calls that take a number; 0: as many as usual
};

struct scenario_line {
  std::string_view name, what;
  std::uint32_t usual_count = 0; // 0: it takes no --count
  bool shop = false;             // it needs the shop's database, and signs in by itself
  bool uses_database = shop;     // each request asks PostgreSQL, so what that computed is told
};
// All names, with a few words for each.
[[nodiscard]] std::span<const scenario_line> scenarios() noexcept;
[[nodiscard]] const scenario_line* find_scenario(std::string_view name) noexcept;

// None when there is no such name. The shop takes its cold sessions from `cold`, which outlives it;
// without one they are those of a fresh database, and nobody else knows of it.
// Throws: std::bad_alloc.
[[nodiscard]] std::unique_ptr<scenario> make_scenario(const scenario_choice& what,
                                                      cold_line* cold = nullptr);

// The parts of it (shop.cpp, web_tests.cpp).
[[nodiscard]] std::unique_ptr<scenario> make_shop(std::string_view name, cold_line* cold);
[[nodiscard]] std::unique_ptr<scenario> make_web_test(std::string_view name, std::uint32_t count);

// Goes through a text that has to be this and nothing else.
class content_check {
public:
  explicit content_check(std::string_view all) noexcept : left_(all) {}
  // The next bytes are these.
  content_check& is(std::string_view text) noexcept {
    good_ = good_ && left_.starts_with(text);
    if (good_)
      left_.remove_prefix(text.size());
    return *this;
  }
  // A whole number without a zero before it, of up to 15 digits: 0 when there is none.
  std::uint64_t number() noexcept {
    std::uint64_t out = 0;
    std::size_t digits = 0;
    for (; digits < left_.size() && digits < 16; ++digits) {
      const char c = left_[digits];
      if (c < '0' || c > '9')
        break;
      out = out * 10 + static_cast<std::uint64_t>(c - '0');
    }
    good_ = good_ && digits != 0 && digits < 16 && (digits == 1 || left_.front() != '0');
    if (!good_)
      return 0;
    left_.remove_prefix(digits);
    return out;
  }
  content_check& is(std::uint64_t value) noexcept {
    good_ = number() == value && good_;
    return *this;
  }
  // As many bytes, each of which `fits`.
  template <class Fits>
  std::string_view bytes(std::size_t count, Fits fits) noexcept {
    good_ = good_ && left_.size() >= count;
    for (std::size_t i = 0; good_ && i < count; ++i)
      good_ = fits(left_[i]);
    if (!good_)
      return {};
    const std::string_view out = left_.substr(0, count);
    left_.remove_prefix(count);
    return out;
  }
  // Up to `end`, which is not taken; at least one byte.
  void some_until(char end) noexcept {
    const std::size_t at = left_.find(end);
    good_ = good_ && at != 0 && at != std::string_view::npos;
    if (good_)
      left_.remove_prefix(at);
  }
  // "2026-12-28T17:47:27Z", in quotes, and of a day that there is: in seconds since 1970 began.
  std::int64_t time() noexcept;
  void need(bool so) noexcept { good_ = good_ && so; }

  [[nodiscard]] bool next_is(std::string_view text) const noexcept {
    return good_ && left_.starts_with(text);
  }
  [[nodiscard]] bool good() const noexcept { return good_; }
  // All was right, and nothing is behind it.
  [[nodiscard]] bool whole() const noexcept { return good_ && left_.empty(); }

private:
  std::string_view left_;
  bool good_ = true;
};

} // namespace load
