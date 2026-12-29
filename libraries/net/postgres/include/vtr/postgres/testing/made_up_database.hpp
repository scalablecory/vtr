// A PostgreSQL server that a test makes up: it says what the test tells it to, in the server's
// own messages, and keeps to the server's order: transactions that fail, statements that it was
// not told of, a password that it checks. It knows no SQL.
//
//   postgres::testing::made_up_database shop;
//   shop.on("select name from products where id = $1", {{"name", 25}},
//           [](const auto& values) { return reply::of({{values.whole(0) == 7 ? "lamp" : "?"}}); });
//
//   postgres::testing::server_side line(shop);        // one connection of a client
//   send(line.take(bytes_of_the_client));
//
// Without I/O, so that a test decides what is cut where and what is lost. Hosted only.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/postgres/message.hpp>

namespace vtr::postgres::testing {

// A number in the binary form of an integer of that many bytes.
inline std::string whole_number(std::int64_t value, int bytes = 8) {
  std::string out;
  for (int at = bytes - 1; at >= 0; --at)
    out.push_back(static_cast<char>(static_cast<std::uint64_t>(value) >> (8 * at)));
  return out;
}

// A column of a statement's rows.
struct column_type {
  std::string name;
  std::uint32_t type; // vtr/postgres/value.hpp has the numbers
};

// The values that came with a statement.
struct given_values {
  // One of them, as it came.
  struct one {
    std::optional<std::string> bytes; // nothing: NULL
    bool binary;
  };
  std::vector<one> all;

  // The integer at a place, from its binary form or its text.
  [[nodiscard]] std::int64_t whole(std::size_t at) const {
    const std::string& bytes = all.at(at).bytes.value(); // NOLINT(value-call)
    if (!all[at].binary)
      return std::stoll(bytes);
    std::uint64_t value = (bytes.empty() || (bytes[0] & 0x80) == 0) ? 0 : ~std::uint64_t{0};
    for (const char byte : bytes)
      value = value << 8 | static_cast<unsigned char>(byte);
    return static_cast<std::int64_t>(value);
  }
  [[nodiscard]] const std::string& text(std::size_t at) const {
    return all.at(at).bytes.value(); // NOLINT(value-call)
  }
};

// What the server answers to one statement.
struct reply {
  using row = std::vector<std::optional<std::string>>;
  std::vector<row> rows = {};
  std::string tag = {}; // empty: "SELECT" with the number of rows
  // An error, when `code` is not empty: a SQLSTATE and what is said with it.
  std::string code = {};
  std::string message = {};
  std::string constraint = {};

  static reply of(std::vector<row> rows) { return {.rows = std::move(rows)}; }
  static reply done(std::string tag) { return {.tag = std::move(tag)}; }
  static reply refuse(std::string code, std::string message, std::string constraint = {}) {
    return {.code = std::move(code),
            .message = std::move(message),
            .constraint = std::move(constraint)};
  }
};

// What a server knows, for all its connections.
class made_up_database {
public:
  // A statement that it knows, and what happens when it runs.
  struct statement {
    std::vector<column_type> columns; // none: it gives no rows
    std::function<reply(const given_values&)> run;
  };

  void on(std::string text, std::vector<column_type> columns,
          std::function<reply(const given_values&)> run) {
    known_[std::move(text)] = {std::move(columns), std::move(run)};
  }
  [[nodiscard]] const statement* find(const std::string& text) const {
    const auto found = known_.find(text);
    return found == known_.end() ? nullptr : &found->second;
  }

  // Who may sign in; with an empty password nobody is asked for one.
  std::string user = {}, password = {};
  std::uint32_t rounds = 4096;
  std::vector<std::string> log; // the text of each statement that ran, in all connections

private:
  std::map<std::string, statement> known_;
};

// One connection of a client to such a server.
class server_side {
public:
  explicit server_side(made_up_database& knows) : knows_(&knows) {}

  // Takes what the client sent and gives what the server says to it.
  std::string take(std::string_view bytes) {
    came_ += bytes;
    said_.clear();
    while (!ended_ && take_message()) {
    }
    return std::exchange(said_, {});
  }
  // Whether the server has closed the connection, behind what it said.
  [[nodiscard]] bool ended() const { return ended_; }
  // The transaction's state: 'I' none, 'T' open, 'E' failed.
  [[nodiscard]] char status() const { return status_; }

  // Forgets the prepared statements, as a server behind a pool of connections seems to.
  void forget_statements() { prepared_.clear(); }

  // Messages for a test that says them itself.
  static std::string message(char kind, std::string_view body) {
    std::string out(1, kind);
    put(out, static_cast<std::int64_t>(body.size()) + 4, 4);
    out += body;
    return out;
  }
  static std::string error_message(std::string_view code, std::string_view text,
                                   std::string_view constraint = {},
                                   std::string_view severity = "ERROR", char kind = 'E') {
    std::string body;
    const auto field = [&](char name, std::string_view value) {
      if (value.empty())
        return;
      body += name;
      body += value;
      body += '\0';
    };
    field('S', severity);
    field('V', severity);
    field('C', code);
    field('M', text);
    field('n', constraint);
    body += '\0';
    return message(kind, body);
  }

private:
  using hmac = crypto::hmac<crypto::sha256>;
  using digest = std::array<std::byte, 32>;
  struct portal {
    std::string text;
    given_values values;
  };

  static void put(std::string& out, std::int64_t value, int bytes) {
    out += whole_number(value, bytes);
  }
  void say(char kind, std::string_view body = {}) { said_ += message(kind, body); }

  // Whether there was a whole message.
  bool take_message() {
    const auto bytes = std::as_bytes(std::span(came_.data(), came_.size()));
    if (!greeted_) {
      if (bytes.size() < 4 || bytes.size() < load_be32(bytes.data()))
        return false;
      const std::string whole = came_.substr(4, load_be32(bytes.data()) - 4);
      came_.erase(0, whole.size() + 4);
      greet(whole);
      return true;
    }
    const auto head = read_head(bytes);
    if (!head || head->size == 0 || bytes.size() < head->size)
      return false;
    const std::string body = came_.substr(message_head::bytes, head->size - message_head::bytes);
    came_.erase(0, head->size);
    if (!signed_in_)
      sign_in(head->kind, body);
    else if (!skips_ || head->kind == 'S')
      take(head->kind, body);
    return true;
  }

  void refuse(std::string_view code, std::string_view text, std::string_view constraint = {}) {
    said_ += error_message(code, text, constraint);
    skips_ = true;
    if (status_ == 'T')
      status_ = 'E';
  }
  void end(std::string_view code, std::string_view text) {
    said_ += error_message(code, text, {}, "FATAL");
    ended_ = true;
  }

  void greet(const std::string& body) {
    greeted_ = true;
    body_reader reader(std::as_bytes(std::span(body.data(), body.size())));
    if (reader.four() == 80877102) { // it wants a statement to be given up
      ended_ = true;
      return;
    }
    for (std::string_view name = reader.text(); !name.empty(); name = reader.text()) {
      const std::string_view value = reader.text();
      if (name == "user" && !knows_->user.empty() && value != knows_->user) {
        end("28000", "there is no such user");
        return;
      }
    }
    if (!knows_->password.empty()) {
      std::string asks;
      put(asks, 10, 4);
      asks += "SCRAM-SHA-256-PLUS";
      asks += '\0';
      asks += "SCRAM-SHA-256";
      asks += '\0';
      asks += '\0';
      say('R', asks);
      return;
    }
    welcome();
  }
  void welcome() {
    signed_in_ = true;
    say('R', whole_number(0, 4));
    say('S', std::string("server_version\0"
                         "16.0\0",
                         20));
    say('K', whole_number(1234, 4) + whole_number(5678, 4));
    say('Z', "I");
  }

  // SCRAM from the server's side: a salt that never changes, as for one user.
  void sign_in(char kind, const std::string& body) {
    if (kind != 'p') {
      end("08P01", "that is no answer to the sign-in");
      return;
    }
    if (server_first_.empty()) {
      const std::size_t at = body.find("n,,");
      client_first_ = body.substr(at + 3);
      const std::string nonce = client_first_.substr(client_first_.find(",r=") + 3) + "theirs";
      server_first_ = "r=" + nonce + ",s=c2FsdHNhbHQ=,i=" + std::to_string(knows_->rounds);
      say('R', whole_number(11, 4) + server_first_);
      return;
    }
    const std::size_t proof_at = body.rfind(",p=");
    const std::string signed_part =
        client_first_ + "," + server_first_ + "," + body.substr(0, proof_at);
    digest salted{};
    constexpr std::string_view salt = "saltsalt";
    crypto::pbkdf2<crypto::sha256>(salted, knows_->password, salt, knows_->rounds);
    const auto keyed = [](const digest& key, std::string_view text) {
      hmac with(key);
      with.update(std::as_bytes(std::span(text.data(), text.size())));
      return with.finish();
    };
    const digest client = keyed(salted, "Client Key");
    digest proof = keyed(crypto::sha256::hash(client), signed_part);
    for (std::size_t i = 0; i < proof.size(); ++i)
      proof[i] ^= client[i];
    if (body.substr(proof_at + 3) != base64(proof)) {
      end("28P01", "password authentication failed");
      return;
    }
    say('R', whole_number(12, 4) + "v=" + base64(keyed(keyed(salted, "Server Key"), signed_part)));
    welcome();
  }
  static std::string base64(const digest& bytes) {
    constexpr std::string_view digits =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
      std::uint32_t three = 0;
      for (std::size_t i = 0; i < 3; ++i)
        three = three << 8 |
                (at + i < bytes.size() ? std::to_integer<std::uint32_t>(bytes[at + i]) : 0);
      for (std::size_t i = 0; i < 4; ++i)
        out += at + i > bytes.size() ? '=' : digits[three >> (18 - 6 * i) & 63];
    }
    return out;
  }

  void take(char kind, const std::string& body) {
    body_reader reader(std::as_bytes(std::span(body.data(), body.size())));
    switch (kind) {
    case 'P': {
      const std::string name(reader.text());
      const std::string text(reader.text());
      if (!name.empty() && prepared_.contains(name))
        return refuse("42P05", "that name is taken");
      if (!is_known(text))
        return refuse("42601", "the made-up database was not told of: " + text);
      prepared_[name] = text;
      return say('1');
    }
    case 'D': {
      reader.byte();
      const auto* const known = knows_->find(prepared_[std::string(reader.text())]);
      say('t', whole_number(0, 2));
      if (known == nullptr || known->columns.empty())
        return say('n');
      std::string columns = whole_number(static_cast<std::int64_t>(known->columns.size()), 2);
      for (const column_type& one : known->columns) {
        columns += one.name + '\0' + std::string(6, '\0') + whole_number(one.type, 4) +
                   std::string(8, '\0');
      }
      return say('T', columns);
    }
    case 'C':
      reader.byte();
      prepared_.erase(std::string(reader.text()));
      return say('3');
    case 'B': {
      reader.text();
      const auto found = prepared_.find(std::string(reader.text()));
      if (found == prepared_.end())
        return refuse("26000", "that prepared statement does not exist");
      portal_ = {found->second, {}};
      std::vector<bool> binary(reader.two());
      for (std::size_t at = 0; at < binary.size(); ++at)
        binary[at] = reader.two() == 1;
      const std::size_t count = reader.two();
      for (std::size_t at = 0; at < count; ++at) {
        const std::uint32_t size = reader.four();
        if (size == 0xffff'ffff) {
          portal_.values.all.push_back({std::nullopt, at < binary.size() && binary[at]});
          continue;
        }
        const auto value = reader.take(size);
        portal_.values.all.push_back(
            {std::string(reinterpret_cast<const char*>(value.data()), value.size()),
             at < binary.size() && binary[at]});
      }
      return say('2');
    }
    case 'E':
      return run();
    case 'S':
      skips_ = false;
      return say('Z', std::string_view(&status_, 1));
    case 'X':
      ended_ = true;
      return;
    default:
      return end("08P01", "the made-up database does not know that message");
    }
  }

  static bool begins(const std::string& text) { return text.starts_with("begin"); }
  [[nodiscard]] bool is_known(const std::string& text) const {
    return begins(text) || text == "commit" || text == "rollback" || knows_->find(text) != nullptr;
  }

  void run() {
    knows_->log.push_back(portal_.text);
    const auto complete = [&](std::string tag) { say('C', tag + '\0'); };
    if (portal_.text == "commit" || portal_.text == "rollback") {
      const bool failed = status_ == 'E' || portal_.text == "rollback";
      status_ = 'I';
      return complete(failed ? "ROLLBACK" : "COMMIT");
    }
    if (status_ == 'E')
      return refuse("25P02", "current transaction is aborted");
    if (begins(portal_.text)) {
      status_ = 'T';
      return complete("BEGIN");
    }
    const reply made = knows_->find(portal_.text)->run(portal_.values);
    for (const auto& row : made.rows) {
      std::string body = whole_number(static_cast<std::int64_t>(row.size()), 2);
      for (const auto& value : row)
        body += value ? whole_number(static_cast<std::int64_t>(value->size()), 4) + *value
                      : whole_number(-1, 4);
      say('D', body);
    }
    if (!made.code.empty())
      return refuse(made.code, made.message, made.constraint);
    complete(made.tag.empty() ? "SELECT " + std::to_string(made.rows.size()) : made.tag);
  }

  made_up_database* knows_;
  std::string came_, said_;
  bool greeted_ = false, signed_in_ = false, ended_ = false;
  bool skips_ = false; // behind an error, to the next Sync
  char status_ = 'I';
  std::string client_first_, server_first_; // of SCRAM
  std::map<std::string, std::string> prepared_;
  portal portal_;
};

} // namespace vtr::postgres::testing
