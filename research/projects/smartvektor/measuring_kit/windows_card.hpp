// The computer's sound card through Windows' own interface (WASAPI), in shared mode and at the rate
// that Windows runs it at. It reads the volume and changes no setting. The headers of vtr come
// first: windows.h defines `small`, `near` and `far`.
#pragma once
#include "card.hpp"
#include "windows_song.hpp"

#include <audioclient.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <propsys.h>

namespace kit {
class windows_card : public sound_card {
public:
  windows_card() {
    started_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    LARGE_INTEGER each;
    QueryPerformanceFrequency(&each);
    ticks_ = static_cast<double>(each.QuadPart);
  }
  windows_card(const windows_card&) = delete;
  ~windows_card() override {
    close();
    all_ = {};
    if (started_)
      CoUninitialize();
  }

  std::expected<chosen, mishap> defaults() override {
    chosen out;
    if (!all() || !describe(eRender, out.output))
      return std::unexpected(mishap::no_output);
    if (!describe(eCapture, out.input))
      return std::unexpected(mishap::no_input);
    return out;
  }

  std::expected<opened, mishap> open(const chosen& which) override {
    close();
    opened out;
    if (!all())
      return std::unexpected(mishap::no_output);
    reference<IMMDevice> output, input;
    if (!there(which.output, output))
      return std::unexpected(mishap::no_output);
    if (!there(which.input, input))
      return std::unexpected(mishap::no_input);
    if (const auto got = begin(*output, play_, out.raw_output); FAILED(got))
      return std::unexpected(meant(got, mishap::unfit));
    if (const auto got = begin(*input, record_, out.raw_input); FAILED(got))
      return std::unexpected(meant(got, mishap::unfit));
    if (play_.channels < 2)
      return std::unexpected(mishap::unfit);
    HRESULT got = play_.client->GetService(__uuidof(IAudioRenderClient), render_.any());
    if (SUCCEEDED(got))
      got = record_.client->GetService(__uuidof(IAudioCaptureClient), capture_.any());
    if (SUCCEEDED(got))
      got = play_.client->GetBufferSize(&room_);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::unfit));
    out.play_rate = play_.rate;
    out.record_rate = record_.rate;
    out.record_channels = record_.channels;
    reference<IAudioEndpointVolume> volume;
    float level = 0;
    BOOL muted = FALSE;
    if (SUCCEEDED(
            output->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, volume.any())) &&
        SUCCEEDED(volume->GetMasterVolumeLevel(&level)) && SUCCEEDED(volume->GetMute(&muted))) {
      out.volume_db = level;
      out.muted = muted != FALSE;
    }
    return out;
  }

  std::expected<void, mishap> start() override {
    // The input first, so that the beginning of the signal is on the recording.
    HRESULT got = record_.client->Start();
    if (SUCCEEDED(got))
      got = play_.client->Start();
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::gone));
    return {};
  }

  std::expected<std::size_t, mishap> play(std::span<const float> sound) override {
    UINT32 waiting = 0;
    HRESULT got = play_.client->GetCurrentPadding(&waiting);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::gone));
    const std::size_t much = std::min<std::size_t>(room_ - waiting, sound.size() / 2);
    if (much == 0)
      return 0;
    BYTE* bytes = nullptr;
    got = render_->GetBuffer(static_cast<UINT32>(much), &bytes);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::gone));
    auto* to = reinterpret_cast<float*>(bytes);
    for (std::size_t i = 0; i < much; ++i)
      for (unsigned c = 0; c < play_.channels; ++c) // front left and right, and the rest silent
        *to++ = c < 2 ? sound[2 * i + c] : 0;
    got = render_->ReleaseBuffer(static_cast<UINT32>(much), 0);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::gone));
    return much;
  }

  std::expected<void, mishap> record(std::vector<float>& to) override {
    while (true) {
      UINT32 next = 0, much = 0;
      DWORD flags = 0;
      BYTE* bytes = nullptr;
      HRESULT got = capture_->GetNextPacketSize(&next);
      if (SUCCEEDED(got) && next == 0)
        return {};
      if (SUCCEEDED(got))
        got = capture_->GetBuffer(&bytes, &much, &flags, nullptr, nullptr);
      if (got == AUDCLNT_S_BUFFER_EMPTY)
        return {};
      if (FAILED(got))
        return std::unexpected(meant(got, mishap::gone));
      const std::size_t samples = std::size_t(much) * record_.channels;
      if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) {
        to.resize(to.size() + samples);
      } else {
        const auto* from = reinterpret_cast<const float*>(bytes);
        to.insert(to.end(), from, from + samples);
      }
      if (got = capture_->ReleaseBuffer(much); FAILED(got))
        return std::unexpected(meant(got, mishap::gone));
    }
  }

  void wait() override { Sleep(10); }
  [[nodiscard]] double seconds() const override {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / ticks_;
  }
  void close() noexcept override {
    if (play_.client)
      play_.client->Stop();
    if (record_.client)
      record_.client->Stop();
    render_ = {};
    capture_ = {};
    play_ = {};
    record_ = {};
  }

private:
  struct stream {
    reference<IAudioClient> client;
    unsigned channels = 0;
    double rate = 0;
  };

  bool all() {
    return all_ || SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                              __uuidof(IMMDeviceEnumerator), all_.any()));
  }
  bool describe(EDataFlow way, endpoint& out) {
    reference<IMMDevice> device;
    LPWSTR id = nullptr;
    if (FAILED(all_->GetDefaultAudioEndpoint(way, eConsole, device.out())) ||
        FAILED(device->GetId(&id)))
      return false;
    out.id = utf8(id);
    CoTaskMemFree(id);
    // PKEY_Device_FriendlyName, which the SDK only declares.
    constexpr PROPERTYKEY its_name{
        {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    reference<IPropertyStore> properties;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, properties.out())) &&
        SUCCEEDED(properties->GetValue(its_name, &value)) && value.vt == VT_LPWSTR)
      out.name = utf8(value.pwszVal);
    else
      out.name = "(a device without a name)";
    PropVariantClear(&value);
    return true;
  }
  bool there(const endpoint& which, reference<IMMDevice>& out) {
    DWORD state = 0;
    return SUCCEEDED(all_->GetDevice(wide(which.id).c_str(), out.out())) &&
           SUCCEEDED(out->GetState(&state)) && state == DEVICE_STATE_ACTIVE;
  }

  // Past the driver's effects when it lets us, or else as every program.
  static HRESULT begin(IMMDevice& device, stream& out, bool& raw) {
    HRESULT got = E_FAIL;
    for (const bool past : {true, false}) {
      out = {};
      got = device.Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, out.client.any());
      if (FAILED(got))
        return got;
      if (past) {
        reference<IAudioClient2> newer;
        AudioClientProperties how{};
        how.cbSize = sizeof how;
        how.eCategory = AudioCategory_Other;
        how.Options = AUDCLNT_STREAMOPTIONS_RAW;
        if (FAILED(out.client->QueryInterface(__uuidof(IAudioClient2), newer.any())) ||
            FAILED(newer->SetClientProperties(&how)))
          continue;
      }
      WAVEFORMATEX* format = nullptr;
      if (got = out.client->GetMixFormat(&format); FAILED(got))
        continue;
      const bool fits = is_float(*format);
      out.channels = format->nChannels;
      out.rate = format->nSamplesPerSec;
      constexpr REFERENCE_TIME half_a_second = 5'000'000;
      got = fits ? out.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, half_a_second, 0, format,
                                          nullptr)
                 : AUDCLNT_E_UNSUPPORTED_FORMAT;
      CoTaskMemFree(format);
      if (SUCCEEDED(got)) {
        raw = past;
        return got;
      }
      if (got == E_ACCESSDENIED)
        return got;
    }
    return got;
  }
  static bool is_float(const WAVEFORMATEX& format) {
    if (format.wBitsPerSample != 32)
      return false;
    if (format.wFormatTag != WAVE_FORMAT_EXTENSIBLE)
      return format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    constexpr GUID floats{
        0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
    return IsEqualGUID(reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format).SubFormat, floats) !=
           0;
  }
  static mishap meant(HRESULT got, mishap otherwise) {
    switch (got) {
    case E_ACCESSDENIED:
      return mishap::refused;
    case AUDCLNT_E_DEVICE_IN_USE:
    case AUDCLNT_E_EXCLUSIVE_MODE_ONLY:
      return mishap::in_use;
    case AUDCLNT_E_DEVICE_INVALIDATED:
    case AUDCLNT_E_RESOURCES_INVALIDATED:
    case AUDCLNT_E_SERVICE_NOT_RUNNING:
      return mishap::gone;
    default:
      return otherwise;
    }
  }

  bool started_ = false;
  double ticks_ = 1;
  reference<IMMDeviceEnumerator> all_;
  stream play_, record_;
  reference<IAudioRenderClient> render_;
  reference<IAudioCaptureClient> capture_;
  UINT32 room_ = 0; // frames in the output's buffer
};
} // namespace kit
