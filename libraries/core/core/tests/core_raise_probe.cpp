// core_raise_footprint's object: vtr::raise's two forms, instantiated beside a copy of
// their bodies as they must stay (the throw and nothing else: decision 0105, strict
// pay-for-use), compiled with the preset's flags. The gate holds each instantiation to its
// copy's size, so code added to `raise` (an observer's test and call) fails it on every
// preset. A change to raise's throw changes the copies below with it.
#include <cstdint>
#include <vtr/core/failure.hpp>

// A library's codes, in a named namespace so the probe's arrays below have linkage.
namespace raise_probe {

enum class probe_error : std::uint16_t { stuck = 7 };
constexpr const char* describe_probe(std::uint16_t) noexcept { return "stuck"; }
inline constexpr vtr::error_domain probe_domain{"probe", describe_probe};
constexpr const vtr::error_domain& domain_of(probe_error) noexcept { return probe_domain; }
constexpr vtr::errc to_errc(probe_error) noexcept { return vtr::errc::io_failure; }

} // namespace raise_probe
using raise_probe::probe_error;

// The copies: failure.hpp's raise bodies, under another name.
template <vtr::failure_kind Kind>
[[noreturn, gnu::cold, gnu::noinline]] void bare_raise(vtr::errc code) {
  throw Kind(code, nullptr, 0);
}
template <vtr::failure_kind Kind, vtr::library_error E>
[[noreturn, gnu::cold, gnu::noinline]] void bare_raise(E code) {
  throw Kind(to_errc(code), &domain_of(code), static_cast<std::uint16_t>(code));
}

// Each form once, and its copy, so the object holds all four (external, so kept).
extern void (*const probe_raises[2])(vtr::errc);
void (*const probe_raises[2])(vtr::errc) = {&vtr::raise<vtr::state_conflict>,
                                            &bare_raise<vtr::state_conflict>};
extern void (*const probe_domain_raises[2])(probe_error);
void (*const probe_domain_raises[2])(probe_error) = {&vtr::raise<vtr::io_failure, probe_error>,
                                                     &bare_raise<vtr::io_failure, probe_error>};

// And the form for a code that `errors_of` lists.
namespace raise_probe {
enum class listed_code : std::uint16_t { stuck = 7 };
constexpr vtr::error_list<listed_code, 1> errors_of(listed_code) noexcept {
  return {"listed", {{listed_code::stuck, "stuck"}}};
}
} // namespace raise_probe
using raise_probe::listed_code;
template <vtr::failure_kind Kind, vtr::listed_error E>
[[noreturn, gnu::cold, gnu::noinline]] void bare_raise(E code) {
  throw Kind(vtr::core_detail::listed_errc<Kind>(code), &vtr::core_detail::listed_domain<E>,
             static_cast<std::uint16_t>(code));
}
extern void (*const probe_listed_raises[2])(listed_code);
void (*const probe_listed_raises[2])(listed_code) = {&vtr::raise<vtr::io_failure, listed_code>,
                                                     &bare_raise<vtr::io_failure, listed_code>};
