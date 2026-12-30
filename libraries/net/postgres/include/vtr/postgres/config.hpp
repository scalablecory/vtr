// How a database is reached and used, and what it did so far.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/time/time.hpp>

namespace vtr::postgres {

// Where a database is, who asks it, and how much of it one program takes.
struct database_config {
  // "user@host/database" or "user@host:port/database"; an IPv6 address stands in [ ].
  std::string_view address = {};
  std::string_view password = {}; // copied, and wiped when the last connection has ended
  // The most connections of the whole program, never exceeded; without a number 16, or two for each
  // core when that is more. PostgreSQL's own limit is 100 for all its clients.
  //
  // A program that runs on several cores divides them. With one on a core its statements wait
  // while a transaction is open there; the program's console is told of it. Fewer connections than
  // cores are refused (fewer_than_cores).
  std::optional<std::uint32_t> connections = {};
  // What a call takes at most, its wait for a connection included.
  time::duration within = time::seconds(30);
  // What the server's administrator sees in its list of connections.
  std::string_view program = "vtr";
  // Takes a server that asks for no password though one is given here, as with "trust" in its
  // pg_hba.conf. Without it such a server is refused (server_unproven): the password is what
  // shows that this is the server, and not somebody in between who reads and answers everything.
  bool trusts_any_server = false;

  // Whether the numbers make sense; the address is looked at when the database is made.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return connections != 0 && within > time::duration::zero();
  }
};

// What a database did so far.
struct database_stats {
  std::uint32_t connections = 0; // that take statements now
  std::uint32_t lent = 0;        // of them, to transactions
  std::uint64_t opened = 0;
  std::uint64_t failed = 0; // to be opened
  // Statements sent while their connection still owed an answer to somebody else, also when nobody
  // waits for that answer any more. Those of one transaction do not count behind each other.
  std::uint64_t behind = 0;
  std::uint64_t waited = 0;    // calls for which no connection was free at once
  time::duration waited_for{}; // the time of all of them together
  std::uint64_t notices = 0;   // that the server sent, which nobody reads
  // Connections closed since a statement began or ended a transaction behind the library's back.
  std::uint64_t left_in_transaction = 0;
  // Statements that were added to a batch and never sent, since it went without a run() that was
  // awaited (batch.hpp). Those that an exception took along are not counted.
  std::uint64_t unsent = 0;
};

} // namespace vtr::postgres
