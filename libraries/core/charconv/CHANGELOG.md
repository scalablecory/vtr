# Changelog: charconv

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: number to and from text for every component, freestanding. Moved from
  `json` (decision 0109's numbers): `to_integer` exact for every integer type up to 64
  bits, `to_double` correctly rounded and `format_double` shortest, by exact decimal
  arithmetic, with their tests, fuzz target and benchmark cases. The grammar is no
  longer JSON's: leading zeros are allowed, a point may have digits on one side only
  ("1.", ".5"), and an unsigned type takes no sign; `json` checks RFC 8259's grammar
  before it calls these.
