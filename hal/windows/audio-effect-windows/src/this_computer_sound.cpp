// The output of a sound card, which is another one each time that the card begins anew: its
// volume, and whether the effect runs in it. Contract in this_computer.hpp.
#include "store.hpp"
#include "this_computer.hpp"

#include <audioclient.h>
#include <devicetopology.h>
#include <endpointvolume.h>

namespace vtr::audio_effect::windows {
namespace {
using std::string;

string id_of(IMMDevice& device) {
  LPWSTR text = nullptr;
  if (FAILED(device.GetId(&text)))
    return {};
  string made = utf8(text);
  CoTaskMemFree(text);
  return made;
}

string card_of(IMMDevice& device) {
  reference<IDeviceTopology> topology;
  reference<IConnector> plug;
  LPWSTR text = nullptr;
  if (FAILED(device.Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, topology.any())) ||
      FAILED(topology->GetConnector(0, plug.out())) || FAILED(plug->GetDeviceIdConnectedTo(&text)))
    return {};
  // "{2}.\\?\hdaudio#...#{6994ad04-...}\elineouttopo/00010001": the path is between the kind of
  // the device and the plug's number.
  string made = utf8(text);
  CoTaskMemFree(text);
  const std::size_t begin = made.find("\\\\?\\"), guid = made.rfind("#{"),
                    end = made.find('\\', guid);
  if (begin == string::npos || guid == string::npos || guid < begin || end == string::npos)
    return {};
  return made.substr(begin, made.rfind('/') > end ? made.rfind('/') - begin : string::npos);
}

// The output that is behind a card's interface; nothing if it does not come within the time.
reference<IMMDevice> output_at(const string& card) {
  const auto all = devices();
  string last;
  // The same one twice: when the card has begun anew, Windows may tell of the old one for a
  // moment.
  constexpr int tries = 20;
  constexpr DWORD between_ms = 750;
  for (int i = 0; i < tries && !card.empty(); ++i) {
    if (i != 0)
      Sleep(between_ms);
    reference<IMMDeviceCollection> now;
    UINT count = 0;
    if (FAILED(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, now.out())) ||
        FAILED(now->GetCount(&count)))
      continue;
    string found;
    for (UINT at = 0; at < count; ++at) {
      reference<IMMDevice> one;
      if (FAILED(now->Item(at, one.out())) || !same_name(card_of(*one), card))
        continue;
      found = id_of(*one);
      if (!found.empty() && found == last)
        return one;
      break;
    }
    last = found;
  }
  return {};
}

// Silence, so that Windows' engine runs for an output and loads its effects.
class silence {
public:
  // False if the output cannot be opened, or no longer plays.
  bool goes_on(IMMDevice& on) {
    if (!client_ && !begin(on)) {
      client_ = {};
      return false;
    }
    UINT32 waiting = 0;
    BYTE* room = nullptr;
    if (SUCCEEDED(client_->GetCurrentPadding(&waiting)) &&
        SUCCEEDED(render_->GetBuffer(frames_ - waiting, &room)) &&
        SUCCEEDED(render_->ReleaseBuffer(frames_ - waiting, AUDCLNT_BUFFERFLAGS_SILENT)))
      return true;
    client_ = {}; // the card began anew
    return false;
  }

private:
  bool begin(IMMDevice& on) {
    render_ = {};
    if (FAILED(on.Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client_.any())))
      return false;
    WAVEFORMATEX* format = nullptr;
    constexpr REFERENCE_TIME half_a_second = 5'000'000;
    if (FAILED(client_->GetMixFormat(&format)))
      return false;
    const HRESULT got =
        client_->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, half_a_second, 0, format, nullptr);
    CoTaskMemFree(format);
    return SUCCEEDED(got) && SUCCEEDED(client_->GetBufferSize(&frames_)) &&
           SUCCEEDED(client_->GetService(__uuidof(IAudioRenderClient), render_.any())) &&
           SUCCEEDED(client_->Start());
  }
  reference<IAudioClient> client_;
  reference<IAudioRenderClient> render_;
  UINT32 frames_ = 0;
};
} // namespace

string card_of(const string& output_id) {
  reference<IMMDevice> device;
  if (FAILED(devices()->GetDevice(wide(output_id).c_str(), device.out())))
    return {};
  return card_of(*device);
}

std::optional<volume> this_computer::read_volume(const string& card) {
  const auto output = output_at(card);
  if (!output)
    return std::nullopt;
  reference<IAudioEndpointVolume> its;
  volume made;
  BOOL muted = FALSE;
  HRESULT got = output->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, its.any());
  if (SUCCEEDED(got))
    got = its->GetMasterVolumeLevelScalar(&made.level);
  if (SUCCEEDED(got))
    got = its->GetMute(&muted);
  if (FAILED(got))
    fail(static_cast<std::uint32_t>(got));
  made.muted = muted != FALSE;
  return made;
}

void this_computer::set_volume(const string& card, const volume& to) {
  const auto output = output_at(card);
  if (!output)
    return;
  reference<IAudioEndpointVolume> its;
  HRESULT got = output->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, its.any());
  // The mute first: between the two, the output is never louder than it was.
  if (SUCCEEDED(got) && to.muted)
    got = its->SetMute(TRUE, nullptr);
  if (SUCCEEDED(got))
    got = its->SetMasterVolumeLevelScalar(to.level, nullptr);
  if (SUCCEEDED(got) && !to.muted)
    got = its->SetMute(FALSE, nullptr);
  if (FAILED(got))
    fail(static_cast<std::uint32_t>(got));
}

void this_computer::forget_settings() {
  windows::forget_settings(*devices(), guid_of(names_.id_bytes));
}

trial this_computer::try_it(const string& card) {
  const auto output = output_at(card);
  if (!output)
    return trial::not_opened;
  const GUID id = guid_of(names_.id_bytes);
  reference<IAudioSystemEffectsPropertyStore> store;
  silence sound;
  // Windows installs the effect's own package a moment after the card's.
  constexpr ULONGLONG longest_ms = 20'000, enough_ms = 6'000;
  const ULONGLONG begun = GetTickCount64();
  ULONGLONG plays_since = 0; // 0: it does not
  while (GetTickCount64() - begun < longest_ms) {
    if (!store) {
      PROPVARIANT whose;
      PropVariantInit(&whose);
      whose.vt = VT_CLSID;
      GUID mine = id;
      whose.puuid = &mine; // ours: it is not to be cleared
      (void)output->Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER,
                             &whose, store.any());
    }
    if (store && read_mark(*store, id) >= since_)
      return trial::heard;
    if (!sound.goes_on(*output))
      plays_since = 0;
    else if (plays_since == 0)
      plays_since = GetTickCount64();
    Sleep(100);
  }
  return plays_since != 0 && GetTickCount64() - plays_since >= enough_ms ? trial::not_heard
                                                                         : trial::not_opened;
}
} // namespace vtr::audio_effect::windows
