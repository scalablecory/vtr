// The computer's sound card through Windows' own interface (WASAPI), in shared mode and at the rate
// that Windows runs it at. It reads the volume and changes no setting, and asks Windows to keep
// nothing of the program's own volume for its next start (AUDCLNT_STREAMFLAGS_NOPERSIST). The
// headers of vtr come first: windows.h defines `small`, `near` and `far`.
#pragma once
#include <array>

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
    held_ = {};
    all_ = {};
    if (started_)
      CoUninitialize();
  }

  std::expected<devices, mishap> look() override {
    devices out;
    if (!all() || !list(eRender, out.outputs))
      return std::unexpected(mishap::no_output);
    if (!list(eCapture, out.inputs))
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
    const bool records = !which.input.id.empty();
    if (records && !there(which.input, input))
      return std::unexpected(mishap::no_input);
    hold(*output, which.output.id);
    if (const auto got = begin(*output, play_, out.raw_output); FAILED(got))
      return std::unexpected(meant(got, mishap::unfit));
    if (records)
      if (const auto got = begin(*input, record_, out.raw_input); FAILED(got))
        return std::unexpected(meant(got, mishap::unfit));
    if (play_.channels < 2)
      return std::unexpected(mishap::unfit);
    HRESULT got = play_.client->GetService(__uuidof(IAudioRenderClient), render_.any());
    if (SUCCEEDED(got) && records)
      got = record_.client->GetService(__uuidof(IAudioCaptureClient), capture_.any());
    if (SUCCEEDED(got))
      got = play_.client->GetService(__uuidof(ISimpleAudioVolume), session_.any());
    if (SUCCEEDED(got))
      got = play_.client->GetService(__uuidof(IAudioStreamVolume), stream_.any());
    if (SUCCEEDED(got))
      got = output->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, volume_.any());
    if (SUCCEEDED(got))
      got = play_.client->GetBufferSize(&room_);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::unfit));
    out.play_rate = play_.rate;
    if (records)
      out.record_rate = record_.rate, out.record_channels = record_.channels;
    read_at_ = -1;
    const auto set = volume();
    if (!set)
      return std::unexpected(set.error());
    out.set = *set;
    return out;
  }

  std::expected<void, mishap> start() override {
    // The input first, so that the beginning of the signal is on the recording.
    HRESULT got = record_.client ? record_.client->Start() : S_OK;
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
    while (capture_) {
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
      skipped_ |= (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
      if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0) {
        to.resize(to.size() + samples);
      } else {
        const auto* from = reinterpret_cast<const float*>(bytes);
        to.insert(to.end(), from, from + samples);
      }
      if (got = capture_->ReleaseBuffer(much); FAILED(got))
        return std::unexpected(meant(got, mishap::gone));
    }
    return {};
  }

  // Windows' volume of the output, times that of this program in the mixer. Twenty times a second
  // is enough.
  std::expected<loudness, mishap> volume() override {
    if (read_at_ >= 0 && seconds() - read_at_ < 0.05)
      return set_;
    float level = 0, own = 1;
    BOOL muted = FALSE, own_muted = FALSE;
    HRESULT got = volume_->GetMasterVolumeLevel(&level);
    if (SUCCEEDED(got))
      got = volume_->GetMute(&muted);
    if (SUCCEEDED(got))
      got = session_->GetMasterVolume(&own);
    if (SUCCEEDED(got))
      got = session_->GetMute(&own_muted);
    if (FAILED(got))
      return std::unexpected(meant(got, mishap::gone));
    read_at_ = seconds();
    set_ = {.volume_db = level + db(std::max(double(own), 1e-5)),
            .muted = muted != FALSE || own_muted != FALSE};
    return set_;
  }
  bool skipped() override { return std::exchange(skipped_, false); }

  void wait() override { Sleep(10); }
  [[nodiscard]] double seconds() const override {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / ticks_;
  }
  // The volume of this one stream goes down, which is no setting and ends with it.
  void hush() noexcept override {
    if (!play_.client)
      return;
    std::array<float, 32> all{};
    if (stream_ && play_.channels <= all.size()) {
      for (const float now : {0.7F, 0.45F, 0.25F, 0.12F, 0.05F, 0.F}) {
        all.fill(now);
        stream_->SetAllVolumes(play_.channels, all.data());
        Sleep(10);
      }
      Sleep(10);
    }
    play_.client->Stop();
  }
  void close() noexcept override {
    if (play_.client)
      play_.client->Stop();
    if (record_.client)
      record_.client->Stop();
    render_ = {};
    capture_ = {};
    session_ = {};
    stream_ = {};
    volume_ = {};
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
  static std::string id_of(IMMDevice& device) {
    LPWSTR id = nullptr;
    if (FAILED(device.GetId(&id)))
      return {};
    auto out = utf8(id);
    CoTaskMemFree(id);
    return out;
  }
  // Those that are plugged in and switched on. Nothing is opened.
  bool list(EDataFlow way, std::vector<endpoint>& out) {
    reference<IMMDeviceCollection> some;
    UINT many = 0;
    if (FAILED(all_->EnumAudioEndpoints(way, DEVICE_STATE_ACTIVE, some.out())) ||
        FAILED(some->GetCount(&many)))
      return false;
    std::string usual;
    if (reference<IMMDevice> first;
        SUCCEEDED(all_->GetDefaultAudioEndpoint(way, eConsole, first.out())))
      usual = id_of(*first);
    for (UINT i = 0; i < many; ++i) {
      reference<IMMDevice> device;
      if (FAILED(some->Item(i, device.out())))
        continue;
      endpoint one;
      if (one.id = id_of(*device); one.id.empty())
        continue;
      one.usual = one.id == usual;
      describe(*device, one);
      out.push_back(std::move(one));
    }
    return true;
  }
  // PKEY_Device_FriendlyName and PKEY_AudioEndpoint_FormFactor, which the SDK only declares.
  static void describe(IMMDevice& device, endpoint& out) {
    constexpr PROPERTYKEY its_name{
        {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    constexpr PROPERTYKEY its_form{
        {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
    out.name = "(a device without a name)";
    reference<IPropertyStore> properties;
    if (FAILED(device.OpenPropertyStore(STGM_READ, properties.out())))
      return;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(properties->GetValue(its_name, &value)) && value.vt == VT_LPWSTR)
      out.name = utf8(value.pwszVal);
    PropVariantClear(&value);
    PropVariantInit(&value);
    if (SUCCEEDED(properties->GetValue(its_form, &value)) && value.vt == VT_UI4)
      out.is = form_of(value.ulVal);
    PropVariantClear(&value);
  }
  static form form_of(ULONG factor) {
    switch (factor) {
    case LineLevel:
      return form::line;
    case Speakers:
      return form::speakers;
    case Headphones:
      return form::headphones;
    case Microphone:
    case Headset:
    case Handset:
      return form::microphone;
    case UnknownDigitalPassthrough:
    case SPDIF:
    case DigitalAudioDisplayDevice:
      return form::digital;
    default:
      return form::unknown;
    }
  }
  bool there(const endpoint& which, reference<IMMDevice>& out) {
    DWORD state = 0;
    return SUCCEEDED(all_->GetDevice(wide(which.id).c_str(), out.out())) &&
           SUCCEEDED(out->GetState(&state)) && state == DEVICE_STATE_ACTIVE;
  }

  // One stream of the output that is never started, from its first use until another output is
  // chosen or the program ends. A program's volume in the mixer belongs to its session, which lasts
  // as long as one of its streams is there; so a level that somebody has lowered is still lowered
  // at the next sound. When this fails, nothing else does: the evening compares the volume with
  // that of the song before.
  void hold(IMMDevice& output, const std::string& id) {
    UINT32 waiting = 0;
    if (held_.client && held_id_ == id && SUCCEEDED(held_.client->GetCurrentPadding(&waiting)))
      return;
    bool raw = false;
    held_id_ = id;
    if (FAILED(begin(output, held_, raw)))
      held_ = {};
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
      got = fits ? out.client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_NOPERSIST,
                                          half_a_second, 0, format, nullptr)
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
    case AUDCLNT_E_ENDPOINT_CREATE_FAILED: // unplugged, switched off or changed meanwhile
    case AUDCLNT_E_RESOURCES_INVALIDATED:
    case AUDCLNT_E_SERVICE_NOT_RUNNING:
      return mishap::gone;
    default:
      return otherwise;
    }
  }

  bool started_ = false, skipped_ = false;
  double ticks_ = 1, read_at_ = -1; // when `set_` was read; before 0: never
  loudness set_;
  reference<IMMDeviceEnumerator> all_;
  stream play_, record_, held_; // the last as `hold` says, of the output `held_id_`
  std::string held_id_;
  reference<IAudioRenderClient> render_;
  reference<IAudioCaptureClient> capture_;
  reference<ISimpleAudioVolume> session_;  // only read
  reference<IAudioEndpointVolume> volume_; // only read
  reference<IAudioStreamVolume> stream_;   // of this stream alone, for `hush`
  UINT32 room_ = 0;                        // frames in the output's buffer
};
} // namespace kit
