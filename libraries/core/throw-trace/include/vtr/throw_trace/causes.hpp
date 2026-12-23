// An exception's cause (decision 0107 item 8): the exception it was thrown in place of,
// when it was thrown by `std::throw_with_nested` from a handler, which keeps the handled
// exception in the new one's `std::nested_exception` base.
//
// A printer walks the nest from the outermost exception inward, printing each cause and
// its own trace (`find` on the cause: its record lives as long as the cause, which the
// nest keeps alive):
//
//   for (auto c = vtr::throw_trace::cause_of(e); c.nested && c.exception != nullptr;
//        c = vtr::throw_trace::cause_of(*c.exception))
//     print("caused by", *c.exception, vtr::throw_trace::find(*c.exception));
//
// Needs no capture: a program that only names causes links none of the capture's code.
//
// What it costs: a nest of N levels holds N exceptions in the C++ runtime (in an image, N
// of the core's exception pool slots) for as long as the outermost lives, and `cause_of`
// takes one more for its own duration (it reaches the cause by rethrowing it, the one
// standard way to see a `std::exception_ptr`'s object); a full pool panics there as at
// any throw. Who may wrap, and why library code does not, is `.claude/rules/errors.md`.
//
// A `final` class cannot be a nest's outer exception: `std::throw_with_nested` throws such
// an object as it is, with no cause. vtr's failure kinds are final, so a wrap is always an
// application's own type around a vtr kind, never a vtr kind around anything.
#pragma once

#include <exception>
#include <typeinfo>

namespace vtr::throw_trace {

// The cause `cause_of` found.
struct cause {
  // Whether the exception has a cause at all: it derives from `std::nested_exception` and
  // that base holds an exception (one made outside any handler holds none).
  bool nested = false;
  // The cause, or null when it is not derived from `std::exception` (or there is none).
  // Valid as long as the exception it was asked of lives.
  const std::exception* exception = nullptr;
};

// `thrown`'s cause (the header comment). Called on the core (hosted: any thread) that holds
// `thrown`; never throws.
[[nodiscard]] cause cause_of(const std::exception& thrown) noexcept;

// The class `thrown` names to a reader: for a nest `std::throw_with_nested` threw, the class
// it was given (libstdc++ throws `std::_Nested_exception<T>`, derived from T and
// `std::nested_exception`: T, read from that type-info's first base, Itanium C++ ABI
// 2.9.5; Microsoft's `std::_With_nested<T&&, T>` likewise, from its run-time type data);
// for any other exception its own dynamic type.
[[nodiscard]] const std::type_info& made_around(const std::exception& thrown) noexcept;

} // namespace vtr::throw_trace
