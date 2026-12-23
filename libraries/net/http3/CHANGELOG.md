# Changelog: http3

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `server_stats::protocol_answers`: the requests the connections answered without the
  handler (413, 431, 503) or reset for a stream error, added after each connection's turn
  and when its state goes (decision 0116 amendment A6 shows it in `/metrics`).

- First version (decision 0125 items 4 to 7 and 10): RFC 9114's frames, settings and
  error codes, and a sans-I/O server connection over `quic::connection`: the control
  and QPACK streams, request streams decoded through `qpack` into `http::request_head`,
  responses encoded, every connection and stream error with its code, 413, 431 and 503
  answered without the caller, GOAWAY. Server only, no push.
- Responses in steps (`respond_head`, `respond_data`, `pending_output`, `reset`,
  `release`); a request `poll` offers stays claimed until released, its reset reported as
  `event_kind::reset`.
- `server` (decision 0125 item 8): `http`'s handler kinds over `quic::driver`, and
  `testing::client`, a hosted HTTP/3 client for tests and twins.
