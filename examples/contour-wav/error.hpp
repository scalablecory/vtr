#pragma once
namespace wav_app {
enum class error {
  config,
  read,
  write,
  truncated,
  malformed_wav,
  unsupported_rate,
  storage,
  design,
  process,
  conversion,
  size_overflow,
  trailing_data
};
} // namespace wav_app
