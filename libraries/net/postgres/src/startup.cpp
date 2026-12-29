#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/startup.hpp>

namespace vtr::postgres {
namespace {
std::string_view as_text(std::span<const std::byte> bytes) noexcept {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
} // namespace

bool startup::valid(const identity& who) noexcept {
  const auto good = [](std::string_view name) {
    return name.size() <= most_name && !name.contains('\0');
  };
  return !who.user.empty() && !who.database.empty() && good(who.user) && good(who.database) &&
         good(who.program);
}

startup::startup(const identity& who, scram_keys& kept, const sign_in::nonce& random) noexcept
    : who_(who), in_(who.user, who.password, kept, random) {
  VTR_ASSERT(valid(who));
  message_writer out(out_);
  out.begin();
  out.four(0x0003'0000); // protocol 3.0
  out.text("user");
  out.text(who.user);
  out.text("database");
  out.text(who.database);
  if (!who.program.empty()) {
    out.text("application_name");
    out.text(who.program);
  }
  // How the server reads our texts, whatever its administrator chose: see leaves_texts_alone().
  out.text("client_encoding");
  out.text("UTF8");
  out.text("standard_conforming_strings");
  out.text("on");
  out.byte(0);
  out.end();
  size_ = out.size();
}

startup::next startup::take(char kind, std::span<const std::byte> body) noexcept {
  size_ = 0;
  switch (kind) {
  case 'R':
    return authenticate(body_reader(body));
  case 'S': // a setting, as its version
    return leaves_texts_alone(body) ? next::receive : fail(error::broken_protocol);
  case 'N': // a notice
  case 'v': // it would like another version of the protocol, and takes this one
    return next::receive;
  case 'E': {
    const auto said = read_words(body);
    if (!said)
      return fail(error::broken_protocol);
    words_ = *said;
    return fail(meaning_of(said->code));
  }
  case 'K': {
    if (stage_ != stage::done || body.size() != 8)
      return fail(error::broken_protocol);
    body_reader reader(body);
    const std::uint32_t process = reader.four();
    key_ = cancel_key{process, reader.four()};
    return next::receive;
  }
  case 'Z':
    if (stage_ != stage::done || body.size() != 1 || body[0] != std::byte{'I'})
      return fail(error::broken_protocol);
    return next::ready;
  default:
    return fail(error::broken_protocol);
  }
}

startup::next startup::authenticate(body_reader body) noexcept {
  enum asks : std::uint32_t { good = 0, scram = 10, scram_goes_on = 11, scram_ends = 12 };
  const std::uint32_t what = body.four();
  if (!body.whole())
    return fail(error::broken_protocol);
  switch (what) {
  case good:
    if (!body.ended())
      return fail(error::broken_protocol);
    // One that asked for SCRAM and then takes us without its end may not know the password.
    if (stage_ != stage::nothing && stage_ != stage::trusted)
      return fail(stage_ == stage::done ? error::broken_protocol : error::server_unproven);
    // Nor may one that asks for nothing, though we have a password: whoever sits between us and
    // the server could say so, and would then read and answer everything.
    if (stage_ == stage::nothing && !who_.password.empty() && !who_.trusts_any_server)
      return fail(error::server_unproven);
    stage_ = stage::done;
    return next::receive;
  case scram: {
    if (stage_ != stage::nothing)
      return fail(error::broken_protocol);
    bool known = false;
    for (std::string_view name = body.text(); !name.empty(); name = body.text())
      known = known || name == scram_mechanism;
    if (!body.ended())
      return fail(error::broken_protocol);
    if (!known)
      return fail(error::sign_in_unsupported);
    if (who_.password.empty())
      return fail(error::wrong_password);
    message_writer out(out_);
    const std::string_view first = in_.first();
    out.begin('p');
    out.text(scram_mechanism);
    out.four(static_cast<std::uint32_t>(first.size()));
    out.bytes(first);
    out.end();
    size_ = out.size();
    stage_ = stage::asked;
    return next::send;
  }
  case scram_goes_on:
    if (stage_ != stage::asked || !in_.take_challenge(as_text(body.left())))
      return fail(error::broken_protocol);
    stage_ = stage::proven;
    return next::work;
  case scram_ends:
    if (stage_ != stage::proven)
      return fail(error::broken_protocol);
    if (!in_.is_the_server(as_text(body.left())))
      return fail(error::server_unproven);
    stage_ = stage::trusted;
    return next::receive;
  default: // the password as it is, MD5, Kerberos, ...
    return fail(error::sign_in_unsupported);
  }
}

bool startup::derive(std::uint32_t rounds) noexcept {
  VTR_ASSERT(stage_ == stage::proven && size_ == 0);
  if (!in_.derive(rounds))
    return false;
  message_writer out(out_);
  out.begin('p');
  out.bytes(in_.proof());
  out.end();
  size_ = out.size();
  return true;
}

} // namespace vtr::postgres
