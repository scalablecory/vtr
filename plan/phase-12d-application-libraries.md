# Phase 12d: Application libraries

Split from phase 12 (the owner, 2026-12-13). It is not part of M5. `web`'s static files
are the first application that uses phase 12's storage.

- [ ] `compress`: inflate first (a client must accept what servers send), deflate
      after, Zstandard later. It is streaming, bounded and freestanding, fuzzed, and
      benchmarked against zlib-ng and libdeflate. HTTP content coding and WebSocket
      permessage-deflate are separate adapter targets. The area needs a decision record
      (GAP-9).
- [ ] `json`: a streaming reader and writer that don't allocate (RFC 8259), useful
      without HTTP, benchmarked (GAP-10).
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle). Each of
      these is a separate target (GAP-10):
  - static files on `fat`, with conditional (RFC 9110 13) and range (RFC 9110 14)
    requests. These come first: they are the first application that uses storage;
  - URI parsing and normalization as a public API (RFC 3986);
  - server-sent events;
  - multipart form data (RFC 7578);
  - in the client, redirects and cookies (RFC 6265);
  - HTTP caching (RFC 9111), last.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37): JSONTestSuite for
      `json`; the Canterbury and Silesia corpora for `compress`; a headless-browser
      harness, which GAP-4's discovery and the Bluetooth page need.
