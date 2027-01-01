#include "windows.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <limits>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#include <vtr/core/failure.hpp>

namespace vtr::audio_output::windows::detail {
bool is_float32(const WAVEFORMATEX& f) noexcept {
  if (f.wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
    return f.wBitsPerSample == 32 && f.nBlockAlign == f.nChannels * sizeof(float);
  if (f.wFormatTag != WAVE_FORMAT_EXTENSIBLE || f.cbSize < 22)
    return false;
  const auto& x = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(f);
  return x.SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT && f.wBitsPerSample == 32 &&
         f.nBlockAlign == f.nChannels * sizeof(float);
}
bool exact_mix_format(const WAVEFORMATEX& f, const request& r) noexcept {
  return is_float32(f) && f.nSamplesPerSec == r.sample_rate && f.nChannels == r.channels;
}
DWORD wait_milliseconds(vtr::time::duration timeout) noexcept {
  const auto ms = timeout.count_ms();
  return static_cast<DWORD>(std::clamp<std::int64_t>(ms, 1, MAXDWORD - 1));
}
endpoint_notifications::endpoint_notifications(HANDLE wake, std::wstring id) noexcept
    : wake_(wake), id_(std::move(id)) {}
HRESULT STDMETHODCALLTYPE endpoint_notifications::QueryInterface(REFIID id,
                                                                 void** object) noexcept {
  if (object == nullptr)
    return E_POINTER;
  *object = nullptr;
  if (id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient)) {
    *object = static_cast<IMMNotificationClient*>(this);
    AddRef();
    return S_OK;
  }
  return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE endpoint_notifications::AddRef() noexcept { return ++references_; }
ULONG STDMETHODCALLTYPE endpoint_notifications::Release() noexcept {
  const ULONG left = --references_;
  if (left == 0)
    delete this;
  return left;
}
void endpoint_notifications::signal_loss() noexcept {
  lost_.store(true, std::memory_order_release);
  SetEvent(wake_);
}
HRESULT STDMETHODCALLTYPE endpoint_notifications::OnDeviceStateChanged(LPCWSTR id,
                                                                       DWORD state) noexcept {
  if (id && id_ == id && (state & DEVICE_STATE_ACTIVE) == 0)
    signal_loss();
  return S_OK;
}
HRESULT STDMETHODCALLTYPE endpoint_notifications::OnDeviceRemoved(LPCWSTR id) noexcept {
  if (id && id_ == id)
    signal_loss();
  return S_OK;
}
HRESULT STDMETHODCALLTYPE endpoint_notifications::OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                                         LPCWSTR id) noexcept {
  if (flow == eRender && role == eConsole && (id == nullptr || id_ != id))
    signal_loss();
  return S_OK;
}
} // namespace vtr::audio_output::windows::detail

namespace vtr::audio_output::windows {
namespace {
using detail::com_ref;
using detail::endpoint_notifications;
void check(HRESULT result, audio_output::error why) {
  if (result == E_OUTOFMEMORY)
    throw std::bad_alloc();
  if (FAILED(result))
    vtr::raise<vtr::io_failure>(why);
}
struct wave_format {
  WAVEFORMATEX* value = nullptr;
  ~wave_format() { CoTaskMemFree(value); }
};
struct task_string {
  LPWSTR value = nullptr;
  ~task_string() { CoTaskMemFree(value); }
};
} // namespace

struct output::impl {
  enum class command : std::uint8_t { none, open, start, stop, shutdown };
  std::mutex mutex;
  std::condition_variable completed;
  command pending = command::none;
  bool done = false;
  bool worker_ready = false;
  request requested{};
  callback callback_value{};
  stop_mode stopping = stop_mode::discard;
  vtr::time::duration timeout{};
  std::expected<format, open_outcome> opened = std::unexpected(open_outcome::no_device);
  stop_result stopped = stop_result::not_started;
  std::exception_ptr failure;
  std::thread worker;
  std::thread::id worker_id{};
  HANDLE control = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE audio = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::atomic<state> state_value{state::closed};
  std::atomic<std::uint64_t> calls{0}, frames{0}, deadline_misses{0};
  std::atomic<bool> lost{false};
  std::mutex stats_mutex;
  std::optional<audio_output::error> last_error;
  com_ref<IMMDeviceEnumerator> enumerator;
  com_ref<IMMDevice> device;
  com_ref<IAudioClient> client;
  com_ref<IAudioRenderClient> renderer;
  com_ref<endpoint_notifications> notifications;
  UINT32 capacity = 0;
  bool running = false;

  impl() {
    if (!control || !audio) {
      if (audio)
        CloseHandle(audio);
      if (control)
        CloseHandle(control);
      vtr::raise<vtr::io_failure>(audio_output::error::device_open_failed);
    }
    try {
      worker = std::thread([this] { work(); });
    } catch (const std::system_error&) {
      CloseHandle(audio);
      CloseHandle(control);
      vtr::raise<vtr::io_failure>(audio_output::error::device_open_failed);
    }
    std::unique_lock lock(mutex);
    completed.wait(lock, [&] { return worker_ready; });
    auto error = failure;
    lock.unlock();
    if (error) {
      worker.join();
      CloseHandle(audio);
      CloseHandle(control);
      std::rethrow_exception(error);
    }
  }
  ~impl() {
    if (worker.joinable()) {
      {
        std::lock_guard lock(mutex);
        pending = command::shutdown;
        done = false;
      }
      SetEvent(control);
      worker.join();
    }
    if (audio)
      CloseHandle(audio);
    if (control)
      CloseHandle(control);
  }
  template <class F>
  void send(command next, F prepare) {
    std::unique_lock lock(mutex);
    prepare();
    failure = nullptr;
    pending = next;
    done = false;
    SetEvent(control);
    completed.wait(lock, [&] { return done; });
    auto error = failure;
    lock.unlock();
    if (error)
      std::rethrow_exception(error);
  }
  void clear() noexcept {
    running = false;
    if (client)
      client->Stop();
    if (enumerator && notifications)
      enumerator->UnregisterEndpointNotificationCallback(notifications.operator->());
    notifications.clear();
    renderer.clear();
    client.clear();
    device.clear();
    capacity = 0;
    lost.store(false, std::memory_order_release);
    state_value.store(state::closed, std::memory_order_release);
  }
  void work() {
    worker_id = std::this_thread::get_id();
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init)) {
      {
        std::lock_guard lock(mutex);
        failure = std::make_exception_ptr(
            vtr::io_failure(vtr::errc::io_failure, &audio_output_error_domain,
                            static_cast<std::uint16_t>(audio_output::error::device_open_failed)));
        done = true;
        worker_ready = true;
      }
      completed.notify_all();
      return;
    }
    {
      std::lock_guard lock(mutex);
      worker_ready = true;
    }
    completed.notify_all();
    for (;;) {
      WaitForSingleObject(control, INFINITE);
      command current;
      {
        std::lock_guard lock(mutex);
        current = pending;
        pending = command::none;
      }
      if (current == command::shutdown) {
        clear();
        break;
      }
      try {
        if (current == command::open)
          open_device();
        if (current == command::start)
          start_device();
        if (current == command::stop)
          stop_device();
      } catch (...) {
        {
          std::lock_guard lock(mutex);
          failure = std::current_exception();
          done = true;
        }
        completed.notify_all();
        continue;
      }
      {
        std::lock_guard lock(mutex);
        done = true;
      }
      completed.notify_all();
      if (current == command::start && running)
        render_loop();
    }
    CoUninitialize();
  }
  void open_device() {
    clear();
    try {
      check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                             __uuidof(IMMDeviceEnumerator), enumerator.any()),
            audio_output::error::device_open_failed);
      const HRESULT got = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.out());
      if (got == E_NOTFOUND || got == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
        opened = std::unexpected(open_outcome::no_device);
        clear();
        return;
      }
      check(got, audio_output::error::device_open_failed);
      wave_format mix;
      check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.any()),
            audio_output::error::device_open_failed);
      check(client->GetMixFormat(&mix.value), audio_output::error::device_open_failed);
      if (!detail::exact_mix_format(*mix.value, requested)) {
        opened = std::unexpected(open_outcome::unsupported_format);
        clear();
        return;
      }
      check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0,
                               mix.value, nullptr),
            audio_output::error::device_open_failed);
      check(client->SetEventHandle(audio), audio_output::error::device_open_failed);
      check(client->GetBufferSize(&capacity), audio_output::error::device_open_failed);
      check(client->GetService(__uuidof(IAudioRenderClient), renderer.any()),
            audio_output::error::device_open_failed);
      task_string id;
      check(device->GetId(&id.value), audio_output::error::device_open_failed);
      auto* listener = new endpoint_notifications(audio, id.value);
      *notifications.out() = listener;
      check(enumerator->RegisterEndpointNotificationCallback(listener),
            audio_output::error::device_open_failed);
      opened = format{requested.sample_rate, requested.channels, capacity};
      lost.store(false, std::memory_order_release);
      {
        std::lock_guard lock(stats_mutex);
        last_error.reset();
      }
      state_value.store(state::open, std::memory_order_release);
    } catch (...) {
      clear();
      throw;
    }
  }
  void start_device() {
    if (lost.load(std::memory_order_acquire)) {
      clear();
      vtr::raise<vtr::io_failure>(audio_output::error::device_lost);
    }
    const HRESULT result = client->Start();
    if (FAILED(result)) {
      clear();
      check(result, audio_output::error::device_start_failed);
    }
    running = true;
    state_value.store(state::running, std::memory_order_release);
  }
  void note_lost() noexcept {
    lost.store(true, std::memory_order_release);
    state_value.store(state::device_lost, std::memory_order_release);
    std::lock_guard lock(stats_mutex);
    last_error = audio_output::error::device_lost;
  }
  void render_loop() {
    HANDLE events[]{control, audio};
    for (;;) {
      const DWORD result = WaitForMultipleObjects(2, events, FALSE, INFINITE);
      if (result == WAIT_OBJECT_0) {
        bool stopping_now = false;
        {
          std::lock_guard lock(mutex);
          stopping_now = pending == command::stop || pending == command::shutdown;
          if (stopping_now)
            SetEvent(control);
        }
        if (notifications && notifications->lost()) {
          note_lost();
          if (!stopping_now)
            running = false;
          return;
        }
        if (stopping_now)
          return;
        continue;
      }
      if (result != WAIT_OBJECT_0 + 1 || (notifications && notifications->lost())) {
        note_lost();
        std::lock_guard lock(mutex);
        if (pending == command::stop)
          continue;
        running = false;
        return;
      }
      UINT32 padding = 0;
      if (FAILED(client->GetCurrentPadding(&padding))) {
        note_lost();
        std::lock_guard lock(mutex);
        if (pending == command::stop)
          continue;
        running = false;
        return;
      }
      const UINT32 count = capacity - std::min(padding, capacity);
      if (count == 0)
        continue;
      BYTE* data = nullptr;
      if (FAILED(renderer->GetBuffer(count, &data))) {
        note_lost();
        std::lock_guard lock(mutex);
        if (pending == command::stop)
          continue;
        running = false;
        return;
      }
      auto samples = std::span<float>(reinterpret_cast<float*>(data),
                                      static_cast<std::size_t>(count) * requested.channels);
      const auto callback_started = std::chrono::steady_clock::now();
      callback_value.render(callback_value.context, samples);
      const auto callback_elapsed = std::chrono::steady_clock::now() - callback_started;
      const auto block_budget = std::chrono::nanoseconds(
          (static_cast<std::uint64_t>(count) * 1'000'000'000ULL) / requested.sample_rate);
      if (callback_elapsed > block_budget)
        deadline_misses.fetch_add(1, std::memory_order_relaxed);
      calls.fetch_add(1, std::memory_order_relaxed);
      frames.fetch_add(count, std::memory_order_relaxed);
      if (FAILED(renderer->ReleaseBuffer(count, 0))) {
        note_lost();
        bool stopping_now = false;
        {
          std::lock_guard lock(mutex);
          stopping_now = pending == command::stop || pending == command::shutdown;
          if (stopping_now)
            SetEvent(control);
        }
        if (!stopping_now)
          running = false;
        return;
      }
    }
  }
  void stop_device() {
    if (!running) {
      stopped = state_value.load() == state::open
                    ? stop_result::discarded
                    : (lost.load() ? stop_result::device_lost : stop_result::not_started);
      clear();
      return;
    }
    const auto bounded_ns = std::min(timeout.ns, std::numeric_limits<std::int64_t>::max() / 2);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(bounded_ns);
    if (stopping == stop_mode::drain && !lost.load()) {
      for (;;) {
        UINT32 padding = 0;
        if (FAILED(client->GetCurrentPadding(&padding)) ||
            (notifications && notifications->lost())) {
          note_lost();
          break;
        }
        if (padding == 0)
          break;
        if (std::chrono::steady_clock::now() >= deadline) {
          client->Stop();
          client->Reset();
          running = false;
          state_value.store(state::open, std::memory_order_release);
          stopped = stop_result::timed_out;
          return;
        }
        Sleep(1);
      }
    }
    client->Stop();
    client->Reset();
    stopped = lost.load()
                  ? stop_result::device_lost
                  : (stopping == stop_mode::drain ? stop_result::drained : stop_result::discarded);
    clear();
  }
};

output::output() : impl_(new impl) {}
output::~output() noexcept { delete impl_; }
std::expected<audio_output::format, audio_output::open_outcome>
output::open(const audio_output::request& requested) {
  if (!requested.sample_rate || !requested.channels || !requested.preferred_frames_per_callback)
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  impl_->send(impl::command::open, [&] {
    if (impl_->state_value.load() != state::closed)
      vtr::raise<vtr::state_conflict>(audio_output::error::invalid_state);
    impl_->requested = requested;
  });
  return impl_->opened;
}
void output::start(audio_output::callback render) {
  if (!render.render)
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  impl_->send(impl::command::start, [&] {
    if (impl_->state_value.load() != state::open)
      vtr::raise<vtr::state_conflict>(audio_output::error::invalid_state);
    impl_->callback_value = render;
  });
}
audio_output::stop_result output::stop(audio_output::stop_mode mode, vtr::time::duration timeout) {
  if (impl_->worker_id == std::this_thread::get_id())
    return stop_result::called_from_callback;
  if (timeout <= vtr::time::duration::zero())
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  impl_->send(impl::command::stop, [&] {
    impl_->stopping = mode;
    impl_->timeout = timeout;
  });
  return impl_->stopped;
}
audio_output::stats output::stats() const noexcept {
  audio_output::stats result;
  result.status = impl_->state_value.load(std::memory_order_acquire);
  result.callback_calls = impl_->calls.load(std::memory_order_relaxed);
  result.frames_rendered = impl_->frames.load(std::memory_order_relaxed);
  result.callback_deadline_misses = impl_->deadline_misses.load(std::memory_order_relaxed);
  result.xrun_count_supported = false;
  std::lock_guard lock(impl_->stats_mutex);
  result.last_error = impl_->last_error;
  return result;
}
} // namespace vtr::audio_output::windows
