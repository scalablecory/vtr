#pragma once
namespace wav_app {
enum class error {
  config,
  read,
  write,
  truncated,
  malformed_wav,
  unsupported_rate,
  movement_channels, // a movement, for more channels than `most_moving_channels`
  storage,
  design,
  process,
  conversion,
  size_overflow,
  trailing_data
};
} // namespace wav_app
