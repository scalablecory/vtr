// The first messages of a connection, without I/O: who we are, the sign-in, and everything until
// the server takes statements (PostgreSQL's documentation, "Start-up").
//
//   postgres::startup begin({.user = "shop", .password = secret, .database = "shop"}, kept, nonce);
//   send(begin.to_send());
//   for (;;) {
//     const auto message = receive();                    // whole, of at most `most_message`
//     switch (begin.take(message.kind, message.body)) {
//     case startup::next::receive: break;
//     case startup::next::work: while (!begin.derive(500)) {} [[fallthrough]];
//     case startup::next::send: send(begin.to_send()); break;
//     case startup::next::ready: return;                 // to a session
//     case startup::next::failed: throw_it(begin.why(), begin.words());
//     }
//   }
//
// The password is never sent, neither as text nor as MD5: a server that asks for that is
// refused. So is one that asks for nothing when there is a password, since it has not shown that
// it knows it (`identity::trusts_any_server` takes it), and one that begins to prove itself and
// does not finish. Without a password one that asks for nothing is taken.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/sign_in.hpp>

namespace vtr::postgres {

// Whom the server is to take us for. The names have at most 256 bytes each, and no 0.
struct identity {
  std::string_view user;
  std::string_view password; // may be empty, for a server that asks for none
  std::string_view database;
  std::string_view program = {}; // shown in the server's list of connections
  // Takes a server that asks for no password, though there is one here ("trust" in the server's
  // pg_hba.conf). It gives up the only proof that this is the server and not somebody between.
  bool trusts_any_server = false;
};

// The start of one connection. It does not move, and what `who` looks into outlives it.
class startup {
public:
  // No message of the start is longer; the driver refuses one that says so.
  static constexpr std::size_t most_message = 65536;
  static constexpr std::size_t most_name = sign_in::most_user;

  // Whether the names can be sent at all.
  static bool valid(const identity& who) noexcept;

  // `who` is valid (asserted). `kept` has what an earlier start derived from the same password.
  startup(const identity& who, scram_keys& kept, const sign_in::nonce& random) noexcept;
  startup(const startup&) = delete;
  startup& operator=(const startup&) = delete;

  // What its driver does next.
  enum class next : std::uint8_t {
    receive, // the next message
    send,    // to_send(), then receive
    work,    // derive() until it says true, then as send
    ready,   // the server takes statements
    failed,  // why()
  };
  next take(char kind, std::span<const std::byte> body) noexcept;

  // Does a part of the work, up to `rounds`; whether that was all.
  bool derive(std::uint32_t rounds) noexcept;

  // What is to be sent now, good until the next call. First the greeting.
  [[nodiscard]] std::span<const std::byte> to_send() const noexcept { return {out_.data(), size_}; }

  [[nodiscard]] error why() const noexcept { return why_; }
  // What the server said when it refused, looking into the last message; else empty.
  [[nodiscard]] const server_words& words() const noexcept { return words_; }

  // What asks the server, on another connection, to give up the statement that runs on this one:
  // the numbers that it named, or nothing when it named none.
  struct cancel_key {
    std::uint32_t process, secret;
  };
  [[nodiscard]] std::optional<cancel_key> key() const noexcept { return key_; }

private:
  next fail(error code) noexcept {
    why_ = code;
    return next::failed;
  }
  next authenticate(body_reader body) noexcept;

  // The greeting has three names; the longest answer is a proof, with the server's nonce.
  static constexpr std::size_t most_out = 2048;

  identity who_;
  sign_in in_;
  // How far the sign-in is. A server goes from left to right, or to `done` at once.
  enum class stage : std::uint8_t { nothing, asked, proven, trusted, done } stage_{};
  error why_ = error::broken_protocol;
  server_words words_{};
  std::optional<cancel_key> key_;
  std::size_t size_ = 0;
  std::array<std::byte, most_out> out_;
};

// The message that gives a statement up, sent first and alone on a connection of its own.
inline std::array<std::byte, 16> cancel_message(startup::cancel_key key) noexcept {
  std::array<std::byte, 16> out;
  message_writer writer(out);
  writer.begin();
  writer.four(80877102); // the protocol's number for it
  writer.four(key.process);
  writer.four(key.secret);
  writer.end();
  return out;
}

} // namespace vtr::postgres
