// URI references (RFC 3986): parsing into components, the authority's parts, HTTP's
// request-target forms (RFC 9112 3.2), and recomposition (RFC 3986 5.3).
//
// parse() checks a whole URI-reference against the grammar of RFC 3986 (Appendix A),
// percent-encodings included, and splits it into scheme, authority, path, query and
// fragment as Appendix B does. Every view it returns borrows from the parsed text: nothing
// is copied and nothing allocates. Input that does not match the grammar is std::nullopt,
// never an exception: a URI comes from a peer, who chooses how often it is malformed
// (decision 0096 item 4.3).
//
// Decoding, path segments and query parameters are in percent.hpp; dot-segment removal,
// normalization and reference resolution, which write into a caller's arena, in
// normalize.hpp. `outcome` is shared by those that produce text.
//
// Sources: RFC 3986 (STD 66), January 2005; RFC 9112 3.2 for request targets.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::uri {

// Why an operation that writes text produced none. Each is a value (decision 0096 item 4):
// `malformed` and `invalid_escape` are input a peer sends at line rate; `no_room` is an
// arena the caller sized, which the caller answers (a server's 500).
enum class outcome : std::uint8_t {
  malformed,      // not a URI reference (or not the kind the operation needs)
  invalid_escape, // a '%' not followed by two hex digits (decoding only: parse refuses it)
  no_room,        // the arena could not hold the result
};

// A URI reference split into its five components (RFC 3986 3, 4.1), each borrowed from the
// text parsed and without its delimiter. A component that is absent differs from one that
// is empty ("a:" has no authority, "a://" an empty one): the has_ flags say which; the path
// is always defined, possibly empty.
struct reference {
  std::string_view scheme, authority, path, query, fragment;
  bool has_scheme = false, has_authority = false, has_query = false, has_fragment = false;

  // A URI (scheme present) rather than a relative reference (4.1, 4.2).
  [[nodiscard]] constexpr bool is_uri() const noexcept { return has_scheme; }
  // An absolute-URI: a scheme and no fragment (4.3).
  [[nodiscard]] constexpr bool is_absolute() const noexcept { return has_scheme && !has_fragment; }
  // The parts of the authority, for one that parse() returned: the host as it is written,
  // "" without an authority; what stands before an '@', a name and perhaps a password, "" when
  // nothing does; and the port that is written, else the scheme's usual one (origin.hpp's
  // usual_port), std::nullopt when there is neither or it is over 65535. Each call takes the
  // authority apart again: parse_authority gives all of it at once.
  [[nodiscard]] std::string_view host() const noexcept;
  [[nodiscard]] std::string_view userinfo() const noexcept;
  [[nodiscard]] std::optional<std::uint16_t> port() const noexcept;
  // The length of the recomposed reference (5.3).
  [[nodiscard]] std::size_t size() const noexcept;
  // Writes the recomposed reference (5.3) to the front of `out`, which holds at least
  // size() bytes, and returns its length. For a reference parse() returned, it is the text
  // parsed, byte for byte.
  std::size_t write(std::span<char> out) const noexcept;
};

// Parses a URI-reference (RFC 3986 4.1): a URI, or a relative reference. std::nullopt when
// `text` does not match the grammar, a malformed or truncated percent-encoding included.
[[nodiscard]] std::optional<reference> parse(std::string_view text) noexcept;

// `address` up to its "#place" (3.5), which a browser keeps to itself: a view of the text given,
// all of it when there is no '#'. It takes any text, and checks nothing.
[[nodiscard]] constexpr std::string_view without_fragment(std::string_view address) noexcept {
  return address.substr(0, address.find('#'));
}

// The kinds of host (3.2.2).
enum class host_kind : std::uint8_t { reg_name, ipv4, ipv6, ipv_future };

// An authority's parts (3.2), borrowed from the text parsed. `host` is as written: an IP
// literal keeps its brackets (host_kind ipv6 or ipv_future), and a reg-name its case and
// percent-encodings.
struct authority {
  std::string_view userinfo, host, port;
  bool has_userinfo = false, has_port = false;
  host_kind kind = host_kind::reg_name;

  // The port as a number: std::nullopt when absent, empty or over 65535.
  [[nodiscard]] std::optional<std::uint16_t> port_number() const noexcept;
};

// Parses an authority (3.2): [ userinfo "@" ] host [ ":" port ]. std::nullopt when it does
// not match the grammar. An empty host is a valid reg-name (as in "file:///etc").
[[nodiscard]] std::optional<authority> parse_authority(std::string_view text) noexcept;

// Whether `text` is an IPv4address (3.2.2: four decimal octets, no leading zeros) or an
// IPv6address (3.2.2's ABNF, without brackets; zone identifiers are not part of it).
[[nodiscard]] bool is_ipv4(std::string_view text) noexcept;
[[nodiscard]] bool is_ipv6(std::string_view text) noexcept;

// The four forms of an HTTP request-target (RFC 9112 3.2).
enum class target_form : std::uint8_t { origin, absolute, authority, asterisk };

// A request-target split by form. Origin-form fills `ref.path` and the query; absolute-form
// all of `ref` but the fragment; authority-form `ref.authority` (with `has_authority` set)
// and nothing else; asterisk-form none. For authority-form `ref` is not a reference to
// recompose (its write() gives "//" and the target, a network-path reference):
// recompose the target with this type's own size() and write().
struct request_target {
  target_form form = target_form::origin;
  reference ref;

  // The length of the target recomposed.
  [[nodiscard]] std::size_t size() const noexcept;
  // Writes the target recomposed to the front of `out`, which holds at least size() bytes,
  // and returns its length. For a target parse_target() returned, it is the text parsed.
  std::size_t write(std::span<char> out) const noexcept;
};

// Parses a request-target for `method` (RFC 9112 3.2): CONNECT takes authority-form only
// (uri-host ":" port, no userinfo, the host and the port non-empty: RFC 9110 9.3.6); "*" is
// asterisk-form, for OPTIONS only; a target starting with '/' is origin-form (absolute-path
// [ "?" query ], so "//a" is a path, not an authority); anything else must be absolute-form
// (an absolute-URI: no fragment), and one whose scheme is http or https (any case) needs an
// authority with a non-empty host (RFC 9110 4.2.1, 4.2.2). std::nullopt when the target does
// not match its form. Whether a port is in range (CONNECT's above 0), and whether userinfo
// in an http URI is an error (RFC 9110 4.2.4), are the caller's questions.
[[nodiscard]] std::optional<request_target> parse_target(std::string_view target,
                                                         std::string_view method) noexcept;

// The path and query of an absolute-form request-target, borrowed from it: what an origin
// server routes by (RFC 9112 3.2.2). `path` is empty or starts with '/'.
struct origin_parts {
  std::string_view path, query;
  bool has_query = false;
};

// Splits an absolute-form request-target that has an authority (scheme "://" authority
// path-abempty [ "?" query ], RFC 9112 3.2.2) into its path and query, for a server that
// routes it and never resolves its host: the light form of parse_target(target, "GET"),
// which takes no part of parse_authority or parse. It checks all that parse_target checks
// (the scheme, the userinfo, the host of every kind, the port's digits, the path and the
// query, no fragment, a non-empty host for http and https), so it takes exactly the targets
// parse_target takes as absolute-form with an authority, and gives the same path and query.
// std::nullopt for anything else, a URI without an authority ("urn:x", "example.com:80")
// included.
[[nodiscard]] std::optional<origin_parts> split_absolute_target(std::string_view target) noexcept;

} // namespace vtr::uri
