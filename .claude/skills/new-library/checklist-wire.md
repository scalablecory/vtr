# Checklist: wire protocols and text framing

For HTTP, DNS, DHCP, NTP and anything with lengths. Walk it before the review does:
fresh reviews found each of these in work that had passed its own tests (review
2026-12-09). Each line is a test case, not a reading exercise.

- Every length and count field at 0, 1, its maximum and maximum + 1.
- Duplicated and conflicting framing fields: Content-Length with Transfer-Encoding, two
  Content-Lengths, two of any field that sets a size.
- CR, LF and NUL in any value the code writes into a header or a name (response
  splitting, header injection).
- A value that crosses a buffer boundary: the field split across two reads, the length
  ending one byte past the buffer.
- Replies from a source that was not asked: spoofed sources, broadcast and multicast
  sources, a reply to a transaction already finished.
- A peer whose clock or counter steps backwards, or wraps.
- The sans-I/O shape: the state machine takes time as an argument and returns what to
  send (`.claude/rules/protocols.md`, with `libraries/net/ntp/include/vtr/ntp/engine.hpp`
  as the example).
