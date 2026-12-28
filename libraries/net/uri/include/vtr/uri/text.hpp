// Addresses put together and taken apart as `std::string`s, for a program with a heap
// (decision 0255 items 12 to 18). The calls that write into an arena are in the headers that
// this one includes; no other header of the library includes this one.
//
//   const std::string link = uri::with_query("https://shop.example/login", {{"next", page}});
//
//   const uri::site home("https://shop.example/"); // once, when the program starts
//   const uri::form sent(parts->ref.query);
//   const auto next = home.within(sent.text("next").value_or(""));
#pragma once

#include <cstdint>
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

// Why an address is no site's.
enum class site_error : std::uint8_t {
  malformed, // no address: `explain` says where it goes wrong
  no_scheme, // "shop.example/": nothing, or not http, https, ws, wss or ftp, in front
  no_server, // "https:/shop.example/"
  has_name,  // "https://ann@shop.example/", a name and password before the host
  bad_port,  // over 65535
};
constexpr auto errors_of(site_error) noexcept {
  using enum site_error;
  return vtr::list_errors<site_error>(
      "uri",
      {{malformed, "the site's address is none: it holds a character that no address has there"},
       {no_scheme, "the site's address has to begin with https:// or http://"},
       {no_server, "the site's address names no server: are there two slashes behind https: ?"},
       {has_name, "the site's address has a name or password before its host, and may not"},
       {bad_port, "the site's address has a port over 65535"}});
}

// The site that a program calls its own, checked once: a misspelled address stops the program
// when it starts, where `resolve_same_origin` would refuse every link and not say why.
class site {
public:
  // `address`, whole, of the site or of one of its pages.
  // Throws: `invalid_argument` with a `site_error` when no link could stay there, and
  // std::bad_alloc. Make it in `main`: what a global throws before it, nobody catches.
  explicit site(std::string_view address);

  // The address in its normal form, without a "#place".
  [[nodiscard]] const std::string& address() const noexcept { return address_; }
  // `link`, which a stranger may have written, as a whole address within this site: what
  // resolve_same_origin gives. A link without a server means what it means on the page that
  // `address()` names. Throws: std::bad_alloc.
  [[nodiscard]] std::optional<std::string> within(std::string_view link) const {
    return resolve_same_origin(address_, link);
  }

private:
  std::string address_;
};

// `address` at another server: "https://shop.example/a.png" with "cdn.example" is
// "https://cdn.example/a.png". The old port, name and password go with the old host: another
// port is written with the new one, "cdn.example:8080". The rest stays byte for byte.
// Throws: `malformed_data` (`malformed`) when `address` is none, or names no server that could
// be exchanged; `invalid_argument` (`invalid_argument`) when `host` is no host, has a name
// before it, or a port over 65535; std::bad_alloc.
[[nodiscard]] std::string with_host(std::string_view address, std::string_view host);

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
