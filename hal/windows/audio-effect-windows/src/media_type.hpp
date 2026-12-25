// A sound's format as Windows' audio engine asks for it and is told it.
#pragma once
#include "windows.hpp"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>

namespace vtr::audio_effect::windows {
// What an engine's format says, or nothing when it describes no sound that could play.
inline std::optional<wave_format> read_media_type(IAudioMediaType* type) noexcept {
  const WAVEFORMATEX* wave = type != nullptr ? type->GetAudioFormat() : nullptr;
  if (wave == nullptr)
    return std::nullopt;
  const auto* bytes = reinterpret_cast<const std::byte*>(wave);
  const std::span<const std::byte, wave_format_bytes> head(bytes, wave_format_bytes);
  return read_wave_format({bytes, wave_format_size(head)});
}

// 32-bit floats of the rate and channels of another format: what an effect offers instead of
// one that it does not take. Lives on the heap, by its count, and the DLL as long as it does.
class float_media_type final : public IAudioMediaType, public counts_as_alive {
public:
  explicit float_media_type(const wave_format& like) noexcept {
    const auto bytes = float32_format(like);
    std::memcpy(&wave_, bytes.data(), bytes.size());
  }
  virtual ~float_media_type() = default;

  STDMETHODIMP QueryInterface(REFIID iid, void** out) noexcept override {
    if (out == nullptr)
      return E_POINTER;
    const bool mine = iid == __uuidof(IUnknown) || iid == __uuidof(IAudioMediaType);
    *out = mine ? this : nullptr;
    if (!mine)
      return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() noexcept override { return ++count_; }
  STDMETHODIMP_(ULONG) Release() noexcept override {
    const ULONG left = --count_;
    if (left == 0)
      delete this;
    return left;
  }
  STDMETHODIMP IsCompressedFormat(BOOL* out) noexcept override {
    if (out == nullptr)
      return E_POINTER;
    *out = FALSE;
    return S_OK;
  }
  STDMETHODIMP IsEqual(IAudioMediaType* other, DWORD* flags) noexcept override {
    if (other == nullptr || flags == nullptr)
      return E_POINTER;
    const bool same = read_media_type(other) == read_media_type(this);
    *flags = same ? AUDIOMEDIATYPE_EQUAL_FORMAT_TYPES | AUDIOMEDIATYPE_EQUAL_FORMAT_DATA |
                        AUDIOMEDIATYPE_EQUAL_FORMAT_USER_DATA
                  : 0;
    return same ? S_OK : S_FALSE;
  }
  STDMETHODIMP_(const WAVEFORMATEX*) GetAudioFormat() noexcept override { return &wave_.Format; }
  STDMETHODIMP GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT* out) noexcept override {
    if (out == nullptr)
      return E_POINTER;
    *out = {.guidFormatType = wave_.SubFormat,
            .dwSamplesPerFrame = wave_.Format.nChannels,
            .dwBytesPerSampleContainer = 4,
            .dwValidBitsPerSample = 32,
            .fFramesPerSecond = static_cast<float>(wave_.Format.nSamplesPerSec),
            .dwChannelMask = wave_.dwChannelMask};
    return S_OK;
  }

private:
  WAVEFORMATEXTENSIBLE wave_{};
  std::atomic<ULONG> count_{1};
};
static_assert(sizeof(WAVEFORMATEXTENSIBLE) == wave_format_most_bytes);
static_assert(sizeof(WAVEFORMATEX) == wave_format_bytes);
} // namespace vtr::audio_effect::windows
