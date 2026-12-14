# Changelog: uri

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version: RFC 3986 parsing of URI references into their five components, the
  authority's parts with every host kind (IPv4, IPv6 by the ABNF, IPvFuture, reg-name),
  HTTP's request-target forms (RFC 9112 3.2), recomposition; percent-decoding that
  refuses invalid escapes and borrows text without one; path segments and form-encoded
  query parameters split before decoding; dot-segment removal, strict reference
  resolution and syntax-based normalization (with http's and https's scheme-based
  rules), each writing into the caller's arena. Every outcome is a value
  (`uri::outcome`). Tested against every example of RFC 3986 5.4 and Go's
  `net/url` resolution table; fuzzed by `uri_fuzz`; benchmarked by `uri_bench`.
