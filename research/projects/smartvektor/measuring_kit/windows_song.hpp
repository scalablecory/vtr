// A song from any file that Windows can read (Media Foundation), and what the kit's Windows sources
// share. It opens no sound device.
#pragma once
#include <algorithm>
#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "card.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Behind windows.h:
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmreg.h>
#include <objbase.h>

// COM's ways: `__uuidof` names an interface's id, and an interface has virtual functions without a
// virtual destructor, as an object deletes itself.
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
#pragma clang diagnostic ignored "-Wnon-virtual-dtor"
// The sources name the libraries of Windows themselves, so that tools/probe.py builds them too.
#pragma comment(lib, "ole32")
#pragma comment(lib, "mfplat")
#pragma comment(lib, "mfreadwrite")
#pragma comment(lib, "mfuuid")

namespace kit {
// A reference to a COM object, given back when it goes.
template <class Face>
class reference {
public:
  reference() = default;
  reference(reference&& from) noexcept : to_(std::exchange(from.to_, nullptr)) {}
  reference& operator=(reference&& from) noexcept {
    std::swap(to_, from.to_);
    return *this;
  }
  ~reference() {
    if (to_ != nullptr)
      to_->Release();
  }
  // Where a function puts the reference that it hands out; what was here is given back.
  Face** out() noexcept {
    *this = reference();
    return &to_;
  }
  void** any() noexcept { return reinterpret_cast<void**>(out()); }
  Face* get() const noexcept { return to_; }
  Face* operator->() const noexcept { return to_; }
  explicit operator bool() const noexcept { return to_ != nullptr; }
  Face& operator*() const noexcept { return *to_; }

private:
  Face* to_ = nullptr;
};

inline std::string utf8(const wchar_t* text) {
  const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(std::max(length, 1)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
  out.pop_back();
  return out;
}
inline std::wstring wide(const std::string& text) {
  const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  std::wstring out(static_cast<std::size_t>(std::max(length, 1)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), length);
  out.pop_back();
  return out;
}

// Its first quarter of an hour, in stereo at 48 kHz.
inline std::expected<stereo, std::string> song_from(const std::string& path) {
  struct running {
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    bool on = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    running() = default;
    running(const running&) = delete;
    ~running() {
      if (on)
        MFShutdown();
      if (com)
        CoUninitialize();
    }
  } const media;
  if (!media.on)
    return std::unexpected("this Windows has no media features. Take a WAV file.");
  reference<IMFSourceReader> reader;
  if (FAILED(MFCreateSourceReaderFromURL(wide(path).c_str(), nullptr, reader.out())))
    return std::unexpected("Windows cannot open it as a sound.");
  constexpr auto sound = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
  constexpr auto every = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
  reference<IMFMediaType> wanted, given;
  UINT32 channels = 0, per_second = 0;
  if (FAILED(reader->SetStreamSelection(every, FALSE)) ||
      FAILED(reader->SetStreamSelection(sound, TRUE)) || FAILED(MFCreateMediaType(wanted.out())) ||
      FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
      FAILED(wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) ||
      FAILED(reader->SetCurrentMediaType(sound, nullptr, wanted.get())) ||
      FAILED(reader->GetCurrentMediaType(sound, given.out())) ||
      FAILED(given->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
      FAILED(given->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &per_second)) || channels == 0 ||
      per_second < 8000 || per_second > 384000)
    return std::unexpected("Windows finds no sound in it that it can read.");
  std::vector<float> both; // left and right in turn
  const std::size_t most = std::size_t(2) * 900 * per_second;
  while (both.size() < most) {
    DWORD flags = 0;
    reference<IMFSample> sample;
    if (FAILED(reader->ReadSample(sound, 0, nullptr, &flags, nullptr, sample.out())))
      return std::unexpected("the file is damaged.");
    if ((flags & static_cast<DWORD>(MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) != 0)
      return std::unexpected("the file changes its kind of sound in the middle.");
    if (sample) {
      reference<IMFMediaBuffer> buffer;
      BYTE* bytes = nullptr;
      DWORD length = 0; // in bytes
      if (FAILED(sample->ConvertToContiguousBuffer(buffer.out())) ||
          FAILED(buffer->Lock(&bytes, nullptr, &length)))
        return std::unexpected("Windows gives no memory for it.");
      const std::span from(reinterpret_cast<const float*>(bytes), length / sizeof(float));
      for (std::size_t i = 0; i + channels <= from.size(); i += channels)
        both.push_back(from[i]), both.push_back(from[i + (channels > 1 ? 1 : 0)]);
      buffer->Unlock();
    }
    if ((flags & static_cast<DWORD>(MF_SOURCE_READERF_ENDOFSTREAM)) != 0)
      break;
  }
  if (both.empty())
    return std::unexpected("it is empty.");
  const auto at_48k = for_rate(both, per_second, rate);
  stereo out;
  for (std::size_t i = 0; i < at_48k.size(); ++i)
    out[i % 2].push_back(at_48k[i]);
  return out;
}
} // namespace kit
