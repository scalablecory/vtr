#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/postgres/error.hpp>

namespace vtr::postgres {

error meaning_of(std::string_view sqlstate) noexcept {
  struct meaning {
    std::string_view code; // or the class, its first two characters
    error what;
  };
  // The codes before the classes that they are in.
  static constexpr meaning meanings[] = {
      {"23505", error::already_exists},
      {"23P01", error::already_exists}, // an exclusion constraint: another row is in its way
      {"23503", error::missing_reference},
      {"23001", error::missing_reference},
      {"23502", error::not_null},
      {"23", error::check_failed},
      {"44", error::check_failed},
      {"40001", error::serialization},
      {"40P01", error::deadlock},
      {"55P03", error::lock_unavailable},
      {"25P02", error::transaction_failed},
      {"42501", error::not_allowed},
      {"42", error::wrong_statement},
      {"22", error::wrong_value},
      {"3D000", error::no_such_database},
      {"28", error::wrong_password},
      {"53300", error::all_places_taken},
      {"57P01", error::starting_up},
      {"57P02", error::starting_up},
      {"57P03", error::starting_up},
  };
  for (const auto& one : meanings)
    if (sqlstate.starts_with(one.code))
      return one.what;
  return error::refused;
}

void raise_error(error code) {
  using enum error;
  switch (code) {
  case bad_config:
  case fewer_than_cores:
  case bad_address:
  case no_such_database:
  case wrong_statement:
  case wrong_value:
  case not_allowed:
  case unlike_struct:
  case null_value:
  case kept_unread:
    raise<invalid_argument>(code);
  case nobody_answers:
  case all_places_taken:
  case starting_up:
  case connection_lost:
  case maybe_done:
  case timed_out:
  case all_in_transactions:
    raise<connection_failure>(code);
  case wrong_password:
  case sign_in_unsupported:
  case server_unproven:
    raise<authentication_failure>(code);
  case broken_protocol:
    raise<protocol_failure>(code);
  case no_memory:
    raise<out_of_space>(code);
  case no_random_numbers:
    raise<io_failure>(code);
  case already_exists:
  case missing_reference:
  case check_failed:
  case not_null:
  case serialization:
  case deadlock:
  case lock_unavailable:
  case transaction_failed:
  case refused:
  case too_many_rows:
    break;
  }
  raise<state_conflict>(code);
}

} // namespace vtr::postgres
