// Addresses put together and taken apart as `std::string`s, for a program with a heap
// (decision 0255 items 12 to 18). The calls that write into an arena are in the headers that
// this one includes; no other header of the library includes this one.
//
//   const std::string link = uri::with_query("https://shop.example/login", {{"next", page}});
//
//   const uri::form sent(parts->ref.query);
//   const auto next = uri::resolve_same_origin(home, sent.text("next").value_or(""));
#pragma once

#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/uri/encode.hpp>
#include <vtr/uri/mistake.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/origin.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

// `text` as one part of an address: a name in a path, a value in a query (encode.hpp).
[[nodiscard]] std::string encode(std::string_view text, plus mode = plus::literal);

// `text` decoded (percent.hpp); std::nullopt for a '%' without two hex digits behind it.
[[nodiscard]] std::optional<std::string> decode(std::string_view text, plus mode = plus::literal);

// `link` in its normal form, and `link` put together with `base` (normalize.hpp).
// std::nullopt when one of them is no address, or `base` has no scheme.
[[nodiscard]] std::optional<std::string> normalize(std::string_view link);
[[nodiscard]] std::optional<std::string> resolve(std::string_view base, std::string_view link);

// The redirect that stays: `link` as a whole address on `home`'s site, or std::nullopt when it
// leads elsewhere, is no address, or has a name and password (origin.hpp). Send what this
// returns, never `link`.
[[nodiscard]] std::optional<std::string> resolve_same_origin(std::string_view home,
                                                             std::string_view link);

// A parameter of a query, as it is before it is encoded.
struct parameter {
  std::string_view name, value;
};

// `address` with its query's parameters set: those that have one of these names go, the new
// ones follow at the end in their order (a name may be given twice), and the others stay byte
// for byte. Names and values are encoded, a space as "%20", which every reader of a query
// takes. A "#place" stays at the end.
// Throws: `malformed_data` (`malformed`) when `address` is no address. For one that a stranger
// wrote, ask `parse` first.
[[nodiscard]] std::string with_query(std::string_view address,
                                     std::span<const parameter> parameters);
[[nodiscard]] inline std::string with_query(std::string_view address,
                                            std::initializer_list<parameter> parameters) {
  return with_query(address, std::span(parameters.begin(), parameters.size()));
}

// `address` with `names` behind its path, each one step of it: a "/" in a name is "%2F". The
// query and the "#place" stay.
// Throws: `malformed_data` (`malformed`) when `address` is no address; `invalid_argument`
// (`invalid_argument`) for a name that is empty, "." or "..": a browser takes "%2E%2E" as a
// step up too, so no address can hold it.
[[nodiscard]] std::string with_path(std::string_view address,
                                    std::span<const std::string_view> names);
[[nodiscard]] inline std::string with_path(std::string_view address,
                                           std::initializer_list<std::string_view> names) {
  return with_path(address, std::span(names.begin(), names.size()));
}

// The parameters of a query, or of a body that a browser's form sent, with their values
// decoded: a '+' is a space.
class form : public query_params {
public:
  using query_params::query_params;
  // The value of the first parameter with this name, "" for one without a '='. std::nullopt
  // when there is none, and when its value has a '%' without two hex digits behind it.
  [[nodiscard]] std::optional<std::string> text(std::string_view name) const;
};

// What is wrong with an address that `parse` refused, for a person:
// "a space after https://example.com/my". At most 40 bytes of the address are repeated, all of
// which may stand in one, so nothing speaks to a terminal; and a name and password never are:
// whatever stands before an '@' is "***". "nothing" for an address that `parse` takes.
[[nodiscard]] std::string explain(std::string_view link);

} // namespace vtr::uri

#include <vtr/uri/detail/text_impl.hpp>
