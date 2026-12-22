# Changelog: http3

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0125 items 4 to 7 and 10): RFC 9114's frames, settings and
  error codes, and a sans-I/O server connection over `quic::connection`: the control
  and QPACK streams, request streams decoded through `qpack` into `http::request_head`,
  responses encoded, every connection and stream error with its code, 413, 431 and 503
  answered without the caller, GOAWAY. Server only, no push.
