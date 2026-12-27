// What Windows' audio engine hands to an effect, as objects of a test: an output, its store
// for settings, a service that takes log lines. They keep to what their interfaces' reference
// says, and count their references, so that a test sees one that was not given back. Each method
// begins with `called_through`: from the audio call it ends the test (testing_watch.hpp).
#pragma once
#include "testing_watch.hpp"
#include "windows.hpp"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vtr::audio_effect::testing {
using windows::holding;
using windows::lock;

// An object that lives where a test puts it. `count` is 1 when nobody else has a reference.
template <class Face>
class counted : public Face {
public:
  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    called_through("QueryInterface");
    const bool mine = iid == __uuidof(IUnknown) || iid == __uuidof(Face);
    *out = mine ? this : nullptr;
    if (!mine)
      return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override {
    called_through("AddRef");
    return ++count;
  }
  STDMETHODIMP_(ULONG) Release() override {
    called_through("Release");
    return --count;
  }
  std::atomic<ULONG> count{1};
};

struct stored_value {
  PROPERTYKEY key;
  PROPVARIANT value; // of a type that holds no memory
};
inline bool operator==(const PROPERTYKEY& a, const PROPERTYKEY& b) {
  return a.fmtid == b.fmtid && a.pid == b.pid;
}

// The settings of one effect on one output, for every program that opens them.
class fake_store final : public counted<IAudioSystemEffectsPropertyStore> {
public:
  // One opening of the store. What is set counts once it is committed.
  class opened final : public IPropertyStore {
  public:
    opened(fake_store& of, std::vector<stored_value>& in, bool writes)
        : of_(of), in_(in), writes_(writes) {}
    virtual ~opened() = default;
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
      const bool mine = iid == __uuidof(IUnknown) || iid == __uuidof(IPropertyStore);
      *out = mine ? this : nullptr;
      if (!mine)
        return E_NOINTERFACE;
      AddRef();
      return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
    STDMETHODIMP_(ULONG) Release() override {
      called_through("Release");
      const ULONG left = --count_;
      if (left == 0) {
        --of_.open;
        delete this;
      }
      return left;
    }
    STDMETHODIMP GetCount(DWORD*) override { return E_NOTIMPL; }
    STDMETHODIMP GetAt(DWORD, PROPERTYKEY*) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT* out) override {
      called_through("GetValue");
      if (key.pid == of_.unreadable)
        return E_FAIL;
      const holding held(of_.lock_);
      *out = value(in_, key);
      return S_OK;
    }
    STDMETHODIMP SetValue(REFPROPERTYKEY key, REFPROPVARIANT value) override {
      called_through("SetValue");
      if (!writes_ || key.pid == of_.unwritable)
        return STG_E_ACCESSDENIED;
      set_.push_back({key, value});
      return S_OK;
    }
    STDMETHODIMP Commit() override {
      called_through("Commit");
      if (of_.full)
        return E_FAIL;
      of_.store(set_, in_);
      set_.clear();
      return S_OK;
    }

  private:
    fake_store& of_;
    std::vector<stored_value>& in_;
    bool writes_;
    std::atomic<ULONG> count_{1};
    std::vector<stored_value> set_;
  };

  STDMETHODIMP OpenUserPropertyStore(DWORD access, IPropertyStore** out) override {
    called_through("OpenUserPropertyStore");
    return open_one(values_, access, out);
  }
  STDMETHODIMP OpenDefaultPropertyStore(DWORD, IPropertyStore**) override { return E_NOTIMPL; }
  STDMETHODIMP OpenVolatilePropertyStore(DWORD access, IPropertyStore** out) override {
    called_through("OpenVolatilePropertyStore");
    return open_one(volatile_, access, out);
  }
  STDMETHODIMP ResetUserPropertyStore() override {
    called_through("ResetUserPropertyStore");
    if (read_only)
      return E_ACCESSDENIED;
    const holding held(lock_);
    values_.clear();
    return S_OK;
  }
  STDMETHODIMP ResetVolatilePropertyStore() override { return E_NOTIMPL; }
  STDMETHODIMP RegisterPropertyChangeNotification(
      IAudioSystemEffectsPropertyChangeNotificationClient*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnregisterPropertyChangeNotification(
      IAudioSystemEffectsPropertyChangeNotificationClient*) override {
    return E_NOTIMPL;
  }

  // What is stored under a key, VT_EMPTY for nothing.
  PROPVARIANT value(const PROPERTYKEY& key) const { return value(values_, key); }
  static PROPVARIANT value(const std::vector<stored_value>& in, const PROPERTYKEY& key) {
    const auto at = std::ranges::find(in, key, &stored_value::key);
    PROPVARIANT none;
    PropVariantInit(&none);
    return at != in.end() ? at->value : none;
  }
  // Stores values, and then tells of each change, on the thread that calls.
  void store(const std::vector<stored_value>& values) { store(values, values_); }
  void store(const std::vector<stored_value>& values, std::vector<stored_value>& in) {
    {
      const holding held(lock_);
      for (const auto& each : values) {
        const auto at = std::ranges::find(in, each.key, &stored_value::key);
        if (at != in.end())
          at->value = each.value;
        else
          in.push_back(each);
      }
    }
    if (changed)
      for (const auto& each : values)
        changed(each.key, &in == &volatile_ ? AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE_VOLATILE
                                            : AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE_USER);
  }

  // Which value, and in which of the stores.
  std::function<void(const PROPERTYKEY&, AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE)> changed;
  std::atomic<int> open{0}; // openings that were not given back
  // Faults: no opening at all, none for writing, a key that cannot be read or written, and no
  // room for what is committed.
  std::atomic<bool> closed{false}, read_only{false}, full{false};
  std::atomic<DWORD> unreadable{0}, unwritable{0};

private:
  STDMETHODIMP open_one(std::vector<stored_value>& in, DWORD access, IPropertyStore** out) {
    *out = nullptr;
    if (closed)
      return E_FAIL;
    if (read_only && access != STGM_READ)
      return E_ACCESSDENIED;
    ++open;
    *out = new opened(*this, in, access != STGM_READ);
    return S_OK;
  }

  lock lock_;
  std::vector<stored_value> values_, volatile_; // that which Windows keeps, and forgets
};

// An output, which has a store for the effect with the id `whose`, and no other.
class fake_device final : public counted<IMMDevice> {
public:
  explicit fake_device(const GUID& whose) : whose_(whose) {}
  STDMETHODIMP Activate(REFIID iid, DWORD, PROPVARIANT* how, void** out) override {
    called_through("Activate");
    *out = nullptr;
    if (iid != __uuidof(IAudioSystemEffectsPropertyStore))
      return E_NOINTERFACE;
    if (how == nullptr || how->vt != VT_CLSID || *how->puuid != whose_)
      return E_INVALIDARG;
    return store.QueryInterface(iid, out);
  }
  STDMETHODIMP OpenPropertyStore(DWORD, IPropertyStore**) override { return E_NOTIMPL; }
  STDMETHODIMP GetId(LPWSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetState(DWORD*) override { return E_NOTIMPL; }
  fake_store store;

private:
  GUID whose_;
};
// A part of the sound card, which has no store for anything.
class fake_part final : public counted<IMMDevice> {
public:
  STDMETHODIMP Activate(REFIID, DWORD, PROPVARIANT*, void** out) override {
    called_through("Activate");
    *out = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP OpenPropertyStore(DWORD, IPropertyStore**) override { return E_NOTIMPL; }
  STDMETHODIMP GetId(LPWSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetState(DWORD*) override { return E_NOTIMPL; }
};
// The devices of a stream, as Windows 11 gives them for a card: two of its parts, of which the
// first is the software one, and at the end the output.
class fake_devices final : public counted<IMMDeviceCollection> {
public:
  explicit fake_devices(fake_device& output) : output_(output) {}
  static constexpr UINT software_place = 0, output_place = 2;
  STDMETHODIMP GetCount(UINT* out) override {
    *out = empty ? 0 : output_place + 1;
    return S_OK;
  }
  STDMETHODIMP Item(UINT place, IMMDevice** out) override {
    called_through("Item");
    *out = nullptr;
    if (empty || place > output_place)
      return E_INVALIDARG;
    IMMDevice& is = place == output_place ? static_cast<IMMDevice&>(output_) : part_;
    is.AddRef();
    *out = &is;
    return S_OK;
  }
  bool empty = false;

private:
  fake_device& output_;
  fake_part part_;
};

// Windows' log for effects, whose lines a test can read.
class fake_log final : public counted<IAudioProcessingObjectLoggingService> {
public:
  void STDMETHODVCALLTYPE ApoLog(APO_LOG_LEVEL, LPCWSTR format, ...) override {
    called_through("ApoLog");
    wchar_t wide[512];
    va_list more;
    va_start(more, format);
    _vsnwprintf_s(wide, _TRUNCATE, format, more);
    va_end(more);
    std::string line;
    for (const wchar_t* c = wide; *c != 0; ++c)
      line += *c < 128 ? static_cast<char>(*c) : '?';
    const holding held(lock_);
    lines_.push_back(std::move(line));
  }
  std::vector<std::string> lines() {
    const holding held(lock_);
    return lines_;
  }

private:
  lock lock_;
  std::vector<std::string> lines_;
};
class fake_services final : public counted<IServiceProvider> {
public:
  explicit fake_services(fake_log& log) : log_(log) {}
  STDMETHODIMP QueryService(REFGUID service, REFIID iid, void** out) override {
    called_through("QueryService");
    *out = nullptr;
    return service == windows::logging_service ? log_.QueryInterface(iid, out) : E_NOINTERFACE;
  }

private:
  fake_log& log_;
};
} // namespace vtr::audio_effect::testing
