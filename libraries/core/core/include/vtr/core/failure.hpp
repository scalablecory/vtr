// What vtr throws (decision 0096 items 9 to 11): the code enum `errc`, the root
// `failure` and its eight kinds, and `raise`, the one helper library code throws through.
//
// A failure says what failed (`errc`, the kind) and, when a library has its own codes, which
// of them (its `error_domain` and the code as the detail). A library never derives its own
// exception: it declares an `enum class error`, an `error_domain`, and beside them the two
// functions `raise` and `is` find by argument-dependent lookup:
//
//   constexpr const vtr::error_domain& domain_of(error) noexcept; // one object per library
//   constexpr vtr::errc to_errc(error e) noexcept;               // each value's errc
//
// and throws `vtr::raise<vtr::state_conflict>(error::exists)`. A handler matches with
// `catch (const vtr::state_conflict& e) { if (e.is(fat::error::exists)) ... }`.
//
// Which failures throw and which stay values is decision 0096 item 4: outcomes, input a peer
// sends at line rate, exhaustion the caller can wait out and cancellation stay values, so
// `errc` also names codes that are never thrown (`canceled`, `no_buffer_space`). The rules
// for using these are in .claude/rules/errors.md.
//
// `raise` tells an observer of throws, when the program links one, what it is about to
// throw: `vtr_failure_raised`, a weak function no library defines. Without it the call is
// a test of a null address; throw-trace (decision 0105) defines it, and only an
// application that asks for a failure's stack trace links throw-trace's definition.
#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <string_view>
#include <type_traits>
#include <typeinfo>

namespace vtr {
enum class errc : std::uint8_t;
struct error_domain;
} // namespace vtr

// Called by `vtr::raise` just before it throws (on the throwing core, never from an
// interrupt handler): the kind's type, its code, its domain (nullptr without one) and the
// detail. Must not throw. Weak and undefined unless throw-trace is linked (decision 0105).
extern "C" [[gnu::weak]] void vtr_failure_raised(const std::type_info& kind, vtr::errc code,
                                                 const vtr::error_domain* domain,
                                                 std::uint16_t detail) noexcept;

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
// code, and a library's domain and detail when it has them; `raise` builds them.

// A device, firmware or the kernel failed.
class io_failure final : public failure {
public:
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
  explicit protocol_failure(errc code, const error_domain* domain = nullptr,
                            std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// Stored, firmware or device input is corrupt.
class malformed_data final : public failure {
public:
  explicit malformed_data(errc code, const error_domain* domain = nullptr,
                          std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// A signature, MAC, certificate chain or name did not verify.
class authentication_failure final : public failure {
public:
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
  explicit invalid_argument(errc code, const error_domain* domain = nullptr,
                            std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};
// A bound the caller cannot wait out (a full volume, a table that must hold what was
// loaded). Exhaustion the caller can wait out is a value, not this.
class out_of_space final : public failure {
public:
  explicit out_of_space(errc code, const error_domain* domain = nullptr,
                        std::uint16_t detail = 0) noexcept
      : failure(code, domain, detail) {}
};

// What a kind must be to be thrown: one of the eight, nothing it owns, and small enough
// for one slot of the no-OS exception pool with room to spare (decision 0096 item 9).
template <class Kind>
concept failure_kind =
    std::derived_from<Kind, failure> && std::is_final_v<Kind> &&
    std::is_nothrow_copy_constructible_v<Kind> && std::is_nothrow_destructible_v<Kind> &&
    sizeof(Kind) <= 32 && std::is_constructible_v<Kind, errc, const error_domain*, std::uint16_t>;

// Throws `Kind` with `code`. The one way library code throws (decision 0096 item 11):
// out of line and cold, so the throw's code stays off the caller's path.
// Throws: `Kind` (`code`).
template <failure_kind Kind>
[[noreturn, gnu::cold, gnu::noinline]] void raise(errc code) {
  if (&vtr_failure_raised != nullptr)
    vtr_failure_raised(typeid(Kind), code, nullptr, 0);
  throw Kind(code, nullptr, 0);
}
// Throws `Kind` with a library's code: its errc (`to_errc`), its domain and the value.
// Throws: `Kind` (`to_errc(code)`, detail `code`).
template <failure_kind Kind, library_error E>
[[noreturn, gnu::cold, gnu::noinline]] void raise(E code) {
  if (&vtr_failure_raised != nullptr)
    vtr_failure_raised(typeid(Kind), to_errc(code), &domain_of(code),
                       static_cast<std::uint16_t>(code));
  throw Kind(to_errc(code), &domain_of(code), static_cast<std::uint16_t>(code));
}

} // namespace vtr
