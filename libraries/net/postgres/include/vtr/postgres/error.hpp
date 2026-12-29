// What can go wrong between a program and its PostgreSQL server: one list for the way there, the
// connection, the server's refusals and the rows. Each is thrown as one of vtr's kinds:
//
//   catch (const vtr::state_conflict& e) {
//     if (e.is(postgres::error::already_exists)) ... // that name is taken
//   }
//
//   state_conflict          the data or another transaction says no: already_exists,
//                           missing_reference, check_failed, not_null, serialization, deadlock,
//                           lock_unavailable, transaction_failed, too_many_rows, refused
//   invalid_argument        the program is wrong: bad_config, fewer_than_cores, bad_address,
//                           no_such_database, wrong_statement, wrong_value, not_allowed,
//                           unlike_struct, null_value, kept_unread
//   connection_failure      nobody_answers, all_places_taken, starting_up, connection_lost,
//                           maybe_done, timed_out, all_in_transactions
//   authentication_failure  wrong_password, sign_in_unsupported, server_unproven
//   protocol_failure        broken_protocol
//   out_of_space            no_memory
//   io_failure              no_random_numbers
//
// `worth_another_try` names those after which the same transaction can succeed as it is.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/core/failure.hpp>

namespace vtr::postgres {

// Each has its text below.
enum class error : std::uint8_t {
  // The way there.
  bad_config,
  fewer_than_cores, // connections, so that a core would have none
  bad_address,
  nobody_answers,
  all_places_taken, // the server has as many connections as it takes
  starting_up,      // or shutting down
  no_such_database,
  wrong_password,
  sign_in_unsupported,
  server_unproven, // it did not show that it knows the password
  no_random_numbers,
  // The connection.
  broken_protocol,
  // Nothing is kept: the statement had not been sent, or only reads (statement.hpp says what the
  // compiler sees of that), or its transaction is undone.
  connection_lost,
  // It was lost, or given up, when the server may have done what was asked. Also of a `call` or
  // `do` outside of a transaction that failed: it can have committed a part before.
  maybe_done,
  timed_out, // and nothing is kept, as with connection_lost
  // As timed_out, of a call that waited for a connection while transactions had them all. One that
  // asks the database, and not the transaction that it has itself, waits for itself.
  all_in_transactions,
  no_memory,
  // What the server says of a statement.
  already_exists,
  missing_reference,
  check_failed,
  not_null,
  serialization,
  deadlock,
  lock_unavailable,
  transaction_failed, // a statement in it failed, and all of it is undone
  wrong_statement,
  not_allowed,
  wrong_value,
  refused, // anything else
  // The rows, and what the program takes them for.
  unlike_struct,
  null_value,
  too_many_rows,
  // One of the three above, or no_memory, for a statement that changes something: it ran and is
  // kept, and only its rows cannot be given to the program. Asking again would do it twice.
  kept_unread,
};

constexpr error_list<error, 33> errors_of(error) noexcept {
  using enum error;
  return {"postgres",
          {{bad_config, "a database needs at least one connection, and time for its answers"},
           {fewer_than_cores, "there are fewer connections than cores, and each core needs one: "
                              "configure more connections, or run on fewer cores"},
           {bad_address, "that is not a database's address: user@host/database, or "
                         "user@host:port/database"},
           {nobody_answers, "no database server answers there"},
           {all_places_taken, "the server has no place for another connection"},
           {starting_up, "the server is starting or shutting down"},
           {no_such_database, "the server has no database of that name"},
           {wrong_password, "the server does not know this user, or not this password"},
           {sign_in_unsupported, "the server asks for a sign-in that this client does not do: it "
                                 "knows SCRAM-SHA-256, and none"},
           {server_unproven, "the server did not show that it knows the password: it asked for "
                             "none, or its proof is wrong"},
           {no_random_numbers, "this machine gives no random numbers"},
           {broken_protocol, "what the server sent is not PostgreSQL's protocol as this client "
                             "understands it"},
           {connection_lost, "the connection to the server was lost, and nothing is kept"},
           {maybe_done, "there is no answer, and the server may have done what was asked, or not: "
                        "look before you ask again"},
           {timed_out, "it took too long"},
           {all_in_transactions, "transactions had every connection until the time was over: a "
                                 "statement inside of one goes to the transaction, not to the "
                                 "database"},
           {no_memory, "there is no memory left for it"},
           {already_exists, "there is one already, and there may be only one"},
           {missing_reference, "a row that another one names is not there"},
           {check_failed, "a value breaks a rule of its table"},
           {not_null, "a value is missing in a column that needs one"},
           {serialization, "another transaction came in between: run this one again"},
           {deadlock, "two transactions waited for each other: run this one again"},
           {lock_unavailable, "another transaction holds the lock"},
           {transaction_failed, "a statement of the transaction failed, so all of it is undone"},
           {wrong_statement, "the server does not understand the statement"},
           {not_allowed, "the server's user may not do that"},
           {wrong_value, "the server does not take a value for its type"},
           {refused, "the server refused the statement"},
           {unlike_struct, "the columns of the answer do not fit the type that takes them"},
           {null_value, "a column has no value (NULL): its member needs to be a std::optional"},
           {too_many_rows, "there is more than one row where one was asked for"},
           {kept_unread, "the statement was done and is kept, but the program cannot take the "
                         "rows that it gave: do not ask again"}}};
}
constexpr errc to_errc(error code) noexcept {
  using enum error;
  switch (code) {
  case nobody_answers:
    return errc::host_unreachable;
  case all_places_taken:
  case starting_up:
    return errc::connection_refused;
  case connection_lost:
  case maybe_done:
    return errc::connection_reset;
  case timed_out:
  case all_in_transactions:
    return errc::timed_out;
  case no_such_database:
  case missing_reference:
    return errc::not_found;
  case wrong_password:
  case sign_in_unsupported:
  case server_unproven:
    return errc::authentication;
  case no_random_numbers:
    return errc::io_failure;
  case broken_protocol:
    return errc::protocol_violation;
  case no_memory:
    return errc::no_space;
  case already_exists:
    return errc::exists;
  case serialization:
  case deadlock:
  case lock_unavailable:
  case transaction_failed:
    return errc::canceled;
  case refused:
    return errc::unsupported;
  default:
    return errc::invalid_argument;
  }
}

// Whether the same transaction can succeed when it is run again as it is: another one was in
// its way. After `maybe_done` it may have succeeded already.
constexpr bool worth_another_try(error code) noexcept {
  return code == error::serialization || code == error::deadlock || code == error::lock_unavailable;
}

// What a refusal means that the server gives this code: five letters and digits, SQLSTATE.
error meaning_of(std::string_view sqlstate) noexcept;

// Throws `code` as the kind that the top of this file names.
[[noreturn]] void raise_error(error code);

} // namespace vtr::postgres
