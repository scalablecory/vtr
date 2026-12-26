// What vtr throws (decision 0096 items 9 to 11): the code enum `errc`, the root
// `failure` and its eight kinds, and `raise`, the one helper library code throws through.
//
// A failure says what failed (`errc`, the kind) and, when a library has its own codes, which
// of them (its `error_domain` and the code as the detail). A library never derives its own
// exception: it declares an `enum class error`, and beside it one function that `raise` and
// `is` find by argument-dependent lookup, with each code's text:
//
//   constexpr auto errors_of(error) noexcept {
//     return vtr::list_errors<error>("png", {{error::not_png, "not a PNG file"},
//                                            {error::cut_short, "cut short"}});
//   }
//
// and throws `vtr::raise<vtr::malformed_data>(error::not_png)`. A handler matches with
// `catch (const vtr::malformed_data& e) { if (e.is(png::error::cut_short)) ... }`. A code that
// the list forgets does not compile where one of them is thrown, and the message names it. (Of
// an enum of 16 bits the values up to 255 are looked at.) A library that wants a `switch`
// writes a `describe` with one instead, and the two functions that say where it is:
//
//   constexpr const vtr::error_domain& domain_of(error) noexcept; // one object per library
//   constexpr vtr::errc to_errc(error e) noexcept;               // each value's errc
//
// Which failures throw and which stay values is decision 0096 item 4: outcomes, input a peer sends
// at line rate, exhaustion (answered at once, decision 0124) and cancellation stay values, so
// `errc` also names codes that are never thrown (`canceled`, `no_buffer_space`). The rules for
// using these are in .claude/rules/errors.md.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>
#include <type_traits>
#include <vtr/core/detail/enumerators.hpp>

namespace vtr {

// What failed, for every library: io::error is this type (async-io's alias). The first
// values are the I/O codes, the rest the codes the kinds need besides them.
enum class errc : std::uint8_t {
  canceled = 1,     // cancellation was requested and the operation stopped
  connection_reset, // peer aborted (RST, ECONNRESET, EPIPE)
  connection_refused,
  connection_aborted,
  timed_out,
  not_connected,
  already_connected,
  address_in_use,
  address_unavailable,
  network_unreachable,
  host_unreachable,
  no_buffer_space, // a bounded resource (slots, queue, pool) is exhausted
  message_too_long,
  invalid_argument,
  closed, // the object was closed locally
  unsupported,
  io_failure,         // device or kernel failure without a more specific code
  malformed,          // stored, firmware or device input is corrupt
  protocol_violation, // the peer broke the protocol
  authentication,     // a signature, MAC, certificate chain or name did not verify
  not_found,
  exists,
  not_empty,
  read_only,
  no_space,     // a bound the caller cannot wait out (a full volume or table)
  out_of_range, // an offset, index or count beyond what the object holds
  // The process or system has no descriptor free (EMFILE, ENFILE): an accept keeps it as a
  // value and waits for one of its own connections to end (async-io's accept_gate).
  no_descriptors,
};

// The code's name, a static string ("unknown" for a value outside the enum).
constexpr const char* errc_name(errc code) noexcept {
  switch (code) {
  case errc::canceled:
    return "canceled";
  case errc::connection_reset:
    return "connection reset";
  case errc::connection_refused:
    return "connection refused";
  case errc::connection_aborted:
    return "connection aborted";
  case errc::timed_out:
    return "timed out";
  case errc::not_connected:
    return "not connected";
  case errc::already_connected:
    return "already connected";
  case errc::address_in_use:
    return "address in use";
  case errc::address_unavailable:
    return "address unavailable";
  case errc::network_unreachable:
    return "network unreachable";
  case errc::host_unreachable:
    return "host unreachable";
  case errc::no_buffer_space:
    return "no buffer space";
  case errc::message_too_long:
    return "message too long";
  case errc::invalid_argument:
    return "invalid argument";
  case errc::closed:
    return "closed";
  case errc::unsupported:
    return "unsupported";
  case errc::io_failure:
    return "I/O failure";
  case errc::malformed:
    return "malformed data";
  case errc::protocol_violation:
    return "protocol violation";
  case errc::authentication:
    return "authentication failed";
  case errc::not_found:
    return "not found";
  case errc::exists:
    return "exists";
  case errc::not_empty:
    return "not empty";
  case errc::read_only:
    return "read-only";
  case errc::no_space:
    return "no space";
  case errc::out_of_range:
    return "out of range";
  case errc::no_descriptors:
    return "no descriptors";
  }
  return "unknown";
}
constexpr std::string_view to_string(errc code) noexcept { return errc_name(code); }

// A library's own codes: its name, and the description of each code (static strings
// only: what() returns it). One object per library, which `domain_of` returns, so a
// domain is matched by address.
struct error_domain {
  const char* name; // "fat", "tls", "x509"
  const char* (*describe)(std::uint16_t detail) noexcept;
};

// A library's error enum: `domain_of` and `to_errc` found for it by argument-dependent
// lookup, its values fitting the 16-bit detail.
template <class E>
concept library_error = std::is_enum_v<E> && !std::same_as<E, errc> && requires(E e) {
  { domain_of(e) } -> std::same_as<const error_domain&>;
  { to_errc(e) } -> std::same_as<errc>;
} && sizeof(E) <= sizeof(std::uint16_t);

// One code, and what `what()` says of it.
template <class E>
struct error_entry {
  E code;
  const char* text;
};
// A library's `N` codes with their texts, which `errors_of(error)` returns: the short way to
// what `domain_of` and `to_errc` say. The texts are string literals. A value without a name
// reads "unknown error"; a named one that is not in the list does not compile, nor does an `N`
// larger than the list.
template <class E, std::size_t N>
struct error_list {
  using entry = error_entry<E>;
  const char* name; // the library's: "png"
  entry entries[N];
};
// Makes the list, and counts the codes: `list_errors<error>("png", {{error::torn, "torn"}})`.
template <class E, std::size_t N>
consteval error_list<E, N> list_errors(const char* name, const error_entry<E> (&entries)[N]) {
  error_list<E, N> out{name, {}};
  for (std::size_t i = 0; i < N; ++i)
    out.entries[i] = entries[i];
  return out;
}

// An error enum whose codes `errors_of` lists, found by argument-dependent lookup. Its `errc`
// is the usual one of the kind that is thrown, or `to_errc(error)` where there is one.
template <class E>
concept listed_error = std::is_enum_v<E> && !library_error<E> && requires(E e) {
  { errors_of(e).name } -> std::convertible_to<const char*>;
  { errors_of(e).entries[0].code } -> std::convertible_to<E>;
};

namespace core_detail {
template <class E>
consteval bool every_code_has_a_text() {
  for (const auto& one : errors_of(E{}).entries)
    if (one.text == nullptr)
      return false;
  return true;
}
// The first value of E that has a name and is not in the list, or -1.
template <class E>
consteval int forgotten_code() {
  for (std::size_t value = 0; value < values_looked_at; ++value) {
    if (!named_values_of<E>.named[value])
      continue;
    bool listed = false;
    for (const auto& one : errors_of(E{}).entries)
      listed = listed || one.code == value_from<E>(value);
    if (!listed)
      return static_cast<int>(value);
  }
  return -1;
}
// Instantiated for a forgotten code, so that the message names it.
template <auto Code>
consteval bool is_listed() {
  static_assert(sizeof Code == 0, "errors_of lists no text for this code");
  return true;
}
template <class E>
constexpr const char* listed_text(std::uint16_t detail) noexcept {
  static_assert(sizeof(E) <= sizeof detail, "give the enum 16 bits at most: enum class error : "
                                            "std::uint8_t");
  static_assert(every_code_has_a_text<E>(), "error_list<error, N>: N is not the number of codes");
  if constexpr (constexpr int forgotten = forgotten_code<E>(); forgotten >= 0)
    static_assert(is_listed<value_from<E>(static_cast<std::size_t>(forgotten))>());
  static constexpr auto list = errors_of(E{});
  for (const auto& one : list.entries)
    if (static_cast<std::uint16_t>(one.code) == detail)
      return one.text;
  return "unknown error";
}
// The one domain of `E`'s library: the same object in every source file.
template <class E>
inline constexpr error_domain listed_domain{errors_of(E{}).name, &listed_text<E>};

template <class Kind>
consteval errc usual_errc() {
  static_assert(
      requires { Kind::usual; }, "this kind has no usual code: raise<Kind>(errc::...), "
                                 "or a to_errc(error) beside errors_of");
  if constexpr (requires { Kind::usual; })
    return Kind::usual;
}
// The errc that goes with a listed code thrown as `Kind`.
template <class Kind, class E>
constexpr errc listed_errc(E code) noexcept {
  if constexpr (requires { to_errc(code); })
    return to_errc(code);
  else
    return usual_errc<Kind>();
}
} // namespace core_detail

// The root of every vtr exception. It owns nothing (no lease, string or pointer into a
// frame or an arena): copying and destroying it cannot fail, and it outlives whatever
// arena the code that threw it used. Constructed only as one of the kinds below.
class failure : public std::exception {
public:
  [[nodiscard]] errc code() const noexcept { return code_; }
  // The library's domain, or nullptr when `code()` says it all.
  [[nodiscard]] const error_domain* domain() const noexcept { return domain_; }
  // The library's code in its domain (0 without a domain).
  [[nodiscard]] std::uint16_t detail() const noexcept { return detail_; }
  // Whether this failure is `code`: the code itself for an `errc`, the domain and the detail
  // for a library's code.
  [[nodiscard]] bool is(errc code) const noexcept { return code_ == code; }
  template <library_error E>
  [[nodiscard]] bool is(E code) const noexcept {
    return domain_ == &domain_of(code) && detail_ == static_cast<std::uint16_t>(code);
  }
  template <listed_error E>
  [[nodiscard]] bool is(E code) const noexcept {
    return domain_ == &core_detail::listed_domain<E> && detail_ == static_cast<std::uint16_t>(code);
  }
  // A static string: the domain's description of the detail, else the code's name. Never
  // written to a peer (decision 0096 item 19).
  [[nodiscard]] const char* what() const noexcept override {
    return domain_ != nullptr ? domain_->describe(detail_) : errc_name(code_);
  }

protected:
  failure(errc code, const error_domain* domain, std::uint16_t detail) noexcept
      : domain_(domain), code_(code), detail_(detail) {}

private:
  const error_domain* domain_;
  errc code_;
  std::uint16_t detail_;
};

// The kinds, by what failed and not by library (decision 0096 item 10). Each takes the
// code, and a library's domain and detail when it has them; `raise` builds them. `usual` is
// the code of a kind that has one which says no more than the kind does: `raise` takes it
// when it is given none.

// A device, firmware or the kernel failed.
class io_failure final : public failure {
public:
  static constexpr errc usual = errc::io_failure;
  explicit io_failure(errc code, const error_domain* domain = nullptr,
                      std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// The connection was reset, refused, aborted, timed out or unreachable.
class connection_failure final : public failure {
public:
  explicit connection_failure(errc code, const error_domain* domain = nullptr,
                              std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// The peer broke the protocol (the detail: the wire code).
class protocol_failure final : public failure {
public:
  static constexpr errc usual = errc::protocol_violation;
  explicit protocol_failure(errc code, const error_domain* domain = nullptr,
                            std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// Stored, firmware or device input is corrupt.
class malformed_data final : public failure {
public:
  static constexpr errc usual = errc::malformed;
  explicit malformed_data(errc code, const error_domain* domain = nullptr,
                          std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// A signature, MAC, certificate chain or name did not verify.
class authentication_failure final : public failure {
public:
  static constexpr errc usual = errc::authentication;
  explicit authentication_failure(errc code, const error_domain* domain = nullptr,
                                  std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// The object's state refuses the operation: exists, not empty, read-only, closed, not
// connected, busy.
class state_conflict final : public failure {
public:
  explicit state_conflict(errc code, const error_domain* domain = nullptr,
                          std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// An argument or configuration was refused, or is not supported.
class invalid_argument final : public failure {
public:
  static constexpr errc usual = errc::invalid_argument;
  explicit invalid_argument(errc code, const error_domain* domain = nullptr,
                            std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// A bound that holds for the object's life (a full volume, a table that must hold what was
// loaded), and a coroutine frame its allocator refused (`no_space`, coro/frame.hpp: the
// call cannot return a value, so the spawn or connection it belongs to fails, decision
// 0124). Running out of memory for one operation otherwise is a value, not this.
class out_of_space final : public failure {
public:
  static constexpr errc usual = errc::no_space;
  explicit out_of_space(errc code, const error_domain* domain = nullptr,
                        std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};

// What a kind must be to be thrown: one of the eight, nothing it owns, and at most 24 bytes
// beside its std::exception (a vtable pointer, but in Microsoft's library), so that it
// fits an image's exception slot, which is there when no memory is (decision 0257 item 18).
template <class Kind>
concept failure_kind =
    std::derived_from<Kind, failure> && std::is_final_v<Kind> &&
    std::is_nothrow_copy_constructible_v<Kind> && std::is_nothrow_destructible_v<Kind> &&
    sizeof(Kind) <= sizeof(std::exception) + 24 &&
    std::is_constructible_v<Kind, errc, const error_domain*, std::uint16_t>;

// Throws `Kind` with `code`, or with the kind's usual one: `raise<malformed_data>()`. A
// `state_conflict` and a `connection_failure` have no usual code, so there it must be given.
// The one way library code throws (decision 0096 item 11): out of line and cold, so the
// throw's code stays off the caller's path.
// Throws: `Kind` (`code`).
template <failure_kind Kind>
[[noreturn, gnu::cold, gnu::noinline]] void raise(errc code = core_detail::usual_errc<Kind>()) {
  throw Kind(code, nullptr, 0);
}
// Throws `Kind` with a code that `errors_of` lists.
// Throws: `Kind` (its usual errc or `to_errc(code)`, detail `code`).
template <failure_kind Kind, listed_error E>
[[noreturn, gnu::cold, gnu::noinline]] void raise(E code) {
  throw Kind(core_detail::listed_errc<Kind>(code), &core_detail::listed_domain<E>,
             static_cast<std::uint16_t>(code));
}
// Throws `Kind` with a library's code: its errc (`to_errc`), its domain and the value.
// Throws: `Kind` (`to_errc(code)`, detail `code`).
template <failure_kind Kind, library_error E>
[[noreturn, gnu::cold, gnu::noinline]] void raise(E code) {
  throw Kind(to_errc(code), &domain_of(code), static_cast<std::uint16_t>(code));
}

} // namespace vtr
