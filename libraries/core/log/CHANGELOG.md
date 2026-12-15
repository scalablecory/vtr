# Changelog: log

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: records with typed fields and compile-time message templates, per-core
  rings with counted and reported drops, `noexcept` logging, compile-time filtering by
  level, category and sink (gated by `log_call_site_footprint`), static fan-out, the
  drain task with writing and sending sinks, the console sink and the recording sink
  (decision 0108 items 20 to 23). `write_timestamp` and `category_columns` public, so
  text-grid's display sink draws the console's line.
