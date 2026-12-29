// Fuzzes what a server can send. The input's first byte says to whom, the rest is what comes:
//   0: to the start of a connection, with its sign-in, whose work is done as asked;
//   1: to a session with six statements on their way, of several types;
//   2: to the readers of a sign-in's two messages, each up to the first 0;
//   3: a statement's text, read as one made at run time is.
// Beside "no crash, no read outside" it checks that a session gives its statements back in the
// order in which they were sent, each once and with an outcome; that a row it calls good can be
// taken apart, with its texts inside the message; and that a statement with n values has $1 to
// $n in it.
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
#include <vtr/postgres/session.hpp>
#include <vtr/postgres/startup.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr;
using postgres::exchange;
using postgres::session;
using postgres::startup;

namespace {

void check(bool good) {
  if (!good)
    __builtin_trap();
}

// Goes through the whole messages in `bytes`, each body as a heap block of its own size, until
// `take` says no.
template <class Take>
void each_message(std::span<const std::byte> bytes, Take take) {
  while (true) {
    const auto head = postgres::read_head(bytes);
    if (!head || head->size == 0 || head->size > bytes.size())
      return;
    const std::size_t size = head->size - postgres::message_head::bytes;
    const std::unique_ptr<std::byte[]> body(new std::byte[size]);
    std::copy_n(bytes.data() + postgres::message_head::bytes, size, body.get());
    if (!take(head->kind, std::span<const std::byte>(body.get(), size)))
      return;
    bytes = bytes.subspan(head->size);
  }
}

void start(std::span<const std::byte> bytes) {
  postgres::scram_keys keys;
  startup begin({.user = "user", .password = "pencil", .database = "goods"}, keys, {});
  std::uint32_t worked = 0;
  each_message(bytes, [&](char kind, std::span<const std::byte> body) {
    switch (begin.take(kind, body)) {
    case startup::next::receive:
      check(begin.to_send().empty());
      return true;
    case startup::next::send:
      check(!begin.to_send().empty());
      return true;
    case startup::next::work:
      while (!begin.derive(100))
        if (++worked == 100) // a server may ask for millions of rounds
          return false;
      check(!begin.to_send().empty());
      return true;
    case startup::next::ready:
    case startup::next::failed:
      return false;
    }
    return false;
  });
}

struct product {
  std::int64_t id;
  std::string_view name;
  std::optional<double> price;
  std::optional<timebase::utc_time> since;
};

bool inside(std::string_view text, std::span<const std::byte> body) {
  const auto* const from = reinterpret_cast<const char*>(body.data());
  return text.empty() || (text.data() >= from && text.data() + text.size() <= from + body.size());
}

template <class T>
T taken_apart(const exchange& one, std::span<const std::byte> body) {
  std::array<postgres::detail::column_place, postgres::detail::wanted_by<T>.size()> places;
  std::copy_n(one.places().begin(), places.size(), places.begin());
  return postgres::detail::row_as<T>(body, places);
}

void talk(std::span<const std::byte> bytes) {
  session line(1);
  const std::tuple<std::int64_t, std::string_view> values(7, "seven");
  std::array<exchange, 6> all;
  std::array<std::byte, 2048> room;
  postgres::message_writer out(room);
  for (std::size_t i = 0; i < all.size(); ++i) {
    exchange& one = all[i];
    // The first two are one statement, whose plan the second takes from the first.
    const std::string_view text = i < 2 ? "select $1, $2" : i < 4 ? "select $2, $1" : "commit";
    one.said = {text, i == 5 ? 0 : postgres::detail::hash_of(text), 2, nullptr};
    if (i < 4)
      one.values = postgres::view_of(values);
    if (i < 3)
      one.wanted = postgres::detail::wanted_by<product>;
    else if (i == 3)
      one.wanted = postgres::detail::wanted_by<std::string_view>;
    one.one_row = i == 1;
    one.begins = i == 2 ? "begin" : nullptr;
    one.commits = i == 5;
    const std::uint64_t size = line.size_of(one);
    const std::size_t before = out.size();
    line.send(one, out);
    check(out.size() - before == size);
  }
  std::size_t next = 0;
  each_message(bytes, [&](char kind, std::span<const std::byte> body) {
    const auto got = line.take(kind, body);
    switch (got.what) {
    case session::event::row:
      check(got.whose == &all[next] && !got.whose->failure && got.whose->rows != 0);
      if (next < 3)
        check(inside(taken_apart<product>(*got.whose, body).name, body));
      else
        check(inside(taken_apart<std::string_view>(*got.whose, body), body));
      return true;
    case session::event::failed:
      check(got.whose == &all[next] && got.whose->failure.has_value());
      return true;
    case session::event::finished:
      check(got.whose == &all[next]);
      ++next;
      return true;
    case session::event::ended:
    case session::event::broken:
      return false;
    case session::event::nothing:
    case session::event::notice:
      return true;
    }
    return false;
  });
  check(line.under_way() == all.size() - next);
  for (; next < all.size(); ++next)
    check(line.give_up() == &all[next]);
  check(line.give_up() == nullptr);
}

void sign_in(std::string_view text) {
  const std::size_t end = std::min(text.find('\0'), text.size());
  postgres::scram_keys keys;
  postgres::sign_in in("user", "pencil", keys, {});
  // The nonce of zeros that this sign-in has, so that a challenge can be an answer to it.
  std::string challenge("r=AAAAAAAAAAAAAAAAAAAA");
  challenge += text.substr(0, end);
  if (!in.take_challenge(challenge))
    return;
  for (int steps = 0; !in.derive(100); ++steps)
    if (steps == 100)
      return;
  check(in.proof().starts_with("c=biws,r=AAAAAAAAAAAAAAAAAAAA"));
  (void)in.is_the_server(text.substr(std::min(end + 1, text.size())));
}

void statement(std::string_view text) {
  for (const auto where : {postgres::runs_in::shared_connection, postgres::runs_in::transaction}) {
    const auto found = postgres::detail::check_statement(text, where);
    if (found.wrong != nullptr)
      continue;
    check(found.values <= 65535);
    for (std::size_t i = 1; i <= std::min<std::size_t>(found.values, 256); ++i)
      check(text.contains("$" + std::to_string(i)) || text.contains("$0"));
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::unique_ptr<std::byte[]> own(new std::byte[size - 1]);
  std::copy_n(reinterpret_cast<const std::byte*>(data) + 1, size - 1, own.get());
  const std::span<const std::byte> bytes(own.get(), size - 1);
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  switch (data[0] % 4) {
  case 0:
    start(bytes);
    break;
  case 1:
    talk(bytes);
    break;
  case 2:
    sign_in(text);
    break;
  default:
    statement(text);
    break;
  }
  return 0;
}
