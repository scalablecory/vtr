#include <vtr/audio_linux/output.hpp>
#include <vtr/audio_output/backend_support/callback_gate.hpp>

#include <alsa/asoundlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <new>
#include <thread>
#include <vector>

namespace vtr::audio_linux {
namespace {
using clock = std::chrono::steady_clock;

void count(std::atomic<std::uint64_t>& value, std::uint64_t amount = 1) noexcept {
  std::uint64_t before = value.load(std::memory_order_relaxed);
  while (true) {
    const std::uint64_t after = amount > std::numeric_limits<std::uint64_t>::max() - before
                                    ? std::numeric_limits<std::uint64_t>::max()
                                    : before + amount;
    if (value.compare_exchange_weak(before, after, std::memory_order_relaxed))
      return;
  }
}

bool no_device(int code) noexcept { return code == -ENOENT || code == -ENODEV || code == -ENXIO; }

[[noreturn]] void throw_io(audio_output::error why) { vtr::raise<vtr::io_failure>(why); }

bool unsupported(int code) noexcept { return code == -EINVAL || code == -ENOTSUP; }

} // namespace

struct output::implementation {
  snd_pcm_t* pcm = nullptr;
  audio_output::format actual{};
  audio_output::callback render{};
  std::vector<float> block;
  std::thread worker;
  audio_output::backend_support::callback_gate callback_gate;
  std::atomic<audio_output::state> status{audio_output::state::closed};
  std::atomic<bool> has_error{false};
  std::atomic<audio_output::error> last_error{audio_output::error::device_lost};
  std::atomic<std::uint64_t> callback_calls{0};
  std::atomic<std::uint64_t> frames_rendered{0};
  std::atomic<std::uint64_t> deadline_misses{0};
  std::atomic<std::uint64_t> xruns{0};
  std::atomic<bool> stopping{false};
  std::atomic<audio_output::stop_mode> stop_mode{audio_output::stop_mode::discard};
  std::atomic<std::int64_t> stop_deadline_ns{0};
  std::atomic<audio_output::stop_result> stop_result{audio_output::stop_result::discarded};

  ~implementation() {
    if (pcm != nullptr) {
      (void)snd_pcm_drop(pcm);
      (void)snd_pcm_close(pcm);
    }
  }

  void close() noexcept {
    if (pcm != nullptr) {
      (void)snd_pcm_drop(pcm);
      (void)snd_pcm_close(pcm);
      pcm = nullptr;
    }
    block.clear();
    render = {};
    status.store(audio_output::state::closed, std::memory_order_release);
    stopping.store(false, std::memory_order_release);
  }

  [[nodiscard]] int wait_one_ms() noexcept { return snd_pcm_wait(pcm, 1); }

  [[nodiscard]] bool recover(int code) noexcept {
    if (code == -EPIPE)
      count(xruns);
    if (code == -EPIPE || code == -ESTRPIPE)
      return snd_pcm_recover(pcm, code, 1) >= 0;
    return false;
  }

  [[nodiscard]] bool write_block(std::uint64_t frames, bool allow_drain) noexcept {
    std::uint64_t offset = 0;
    while (offset < frames) {
      if (stopping.load(std::memory_order_acquire) &&
          stop_mode.load(std::memory_order_relaxed) == audio_output::stop_mode::discard)
        return false;
      const auto remaining = static_cast<snd_pcm_uframes_t>(frames - offset);
      const float* data = block.data() + offset * actual.channels;
      const snd_pcm_sframes_t written = snd_pcm_writei(pcm, data, remaining);
      if (written > 0) {
        offset += static_cast<std::uint64_t>(written);
        continue;
      }
      if (written == -EAGAIN) {
        const int ready = wait_one_ms();
        if (ready < 0 && !recover(ready)) {
          lost();
          return false;
        }
        if (allow_drain && stopping.load(std::memory_order_acquire) &&
            stop_mode.load(std::memory_order_relaxed) == audio_output::stop_mode::drain &&
            clock::now() >= clock::time_point{std::chrono::nanoseconds(
                                stop_deadline_ns.load(std::memory_order_relaxed))})
          return false;
        continue;
      }
      if (recover(static_cast<int>(written)))
        continue;
      lost();
      return false;
    }
    return true;
  }

  [[nodiscard]] bool drain_until(clock::time_point deadline) noexcept {
    while (clock::now() < deadline) {
      // Let ALSA decide when the endpoint has finished playback. Some plugins report a
      // persistent positive delay after samples have reached the sink, so delay alone is
      // not a reliable drain completion signal.
      const int drained = snd_pcm_drain(pcm);
      if (drained == 0)
        return true;
      if (drained == -EAGAIN) {
        const int ready = wait_one_ms();
        if (ready < 0 && !recover(ready)) {
          lost();
          return false;
        }
        continue;
      }
      if (recover(drained))
        continue;
      lost();
      return false;
    }
    return false;
  }

  void lost() noexcept {
    has_error.store(true, std::memory_order_relaxed);
    last_error.store(audio_output::error::device_lost, std::memory_order_relaxed);
    status.store(audio_output::state::device_lost, std::memory_order_release);
    stop_result.store(audio_output::stop_result::device_lost, std::memory_order_release);
  }

  void run() noexcept {
    const std::uint64_t frames = actual.max_callback_frames;
    while (!stopping.load(std::memory_order_acquire)) {
      const int ready = wait_one_ms();
      if (stopping.load(std::memory_order_acquire))
        break;
      if (ready == 0)
        continue;
      if (ready < 0) {
        if (recover(ready))
          continue;
        lost();
        return;
      }
      const snd_pcm_sframes_t available = snd_pcm_avail_update(pcm);
      if (available < 0) {
        if (recover(static_cast<int>(available)))
          continue;
        lost();
        return;
      }
      if (static_cast<std::uint64_t>(available) < frames)
        continue;
      if (!callback_gate.begin())
        break;
      const auto began = clock::now();
      render.render(render.context, block);
      callback_gate.end();
      const auto elapsed = clock::now() - began;
      count(callback_calls);
      count(frames_rendered, frames);
      const auto expected = std::chrono::duration<double>(static_cast<double>(frames) /
                                                          static_cast<double>(actual.sample_rate));
      if (elapsed > expected)
        count(deadline_misses);
      if (!write_block(frames, true)) {
        if (!stopping.load(std::memory_order_acquire)) {
          lost();
          return;
        }
      }
    }

    if (stop_mode.load(std::memory_order_relaxed) == audio_output::stop_mode::discard) {
      (void)snd_pcm_drop(pcm);
      stop_result.store(audio_output::stop_result::discarded, std::memory_order_release);
      return;
    }

    const auto deadline = clock::time_point{
        std::chrono::nanoseconds(stop_deadline_ns.load(std::memory_order_relaxed))};
    if (drain_until(deadline)) {
      stop_result.store(audio_output::stop_result::drained, std::memory_order_release);
    } else {
      (void)snd_pcm_drop(pcm);
      if (status.load(std::memory_order_acquire) == audio_output::state::device_lost)
        stop_result.store(audio_output::stop_result::device_lost, std::memory_order_release);
      else
        stop_result.store(audio_output::stop_result::timed_out, std::memory_order_release);
    }
  }
};

output::output() : impl_(new implementation) {}

output::~output() {
  try {
    (void)stop(audio_output::stop_mode::discard, vtr::time::seconds(1));
  } catch (...) {
    if (impl_->worker.joinable())
      impl_->worker.join();
  }
  delete impl_;
}

std::expected<audio_output::format, audio_output::open_outcome>
output::open(const audio_output::request& requested) {
  if (requested.sample_rate == 0 || requested.channels == 0 ||
      requested.preferred_frames_per_callback == 0)
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  if (impl_->status.load(std::memory_order_acquire) != audio_output::state::closed)
    vtr::raise<vtr::state_conflict>(audio_output::error::invalid_state);

  snd_pcm_t* pcm = nullptr;
  int code = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
  if (code < 0) {
    if (no_device(code))
      return std::unexpected(audio_output::open_outcome::no_device);
    throw_io(audio_output::error::device_open_failed);
  }
  auto fail = [&](int alsa_error, audio_output::error why)
      -> std::expected<audio_output::format, audio_output::open_outcome> {
    (void)snd_pcm_close(pcm);
    if (no_device(alsa_error))
      return std::unexpected(audio_output::open_outcome::no_device);
    throw_io(why);
  };
  snd_pcm_hw_params_t* parameters = nullptr;
  snd_pcm_hw_params_alloca(&parameters);
  if ((code = snd_pcm_hw_params_any(pcm, parameters)) < 0)
    return fail(code, audio_output::error::device_open_failed);
  code = snd_pcm_hw_params_set_access(pcm, parameters, SND_PCM_ACCESS_RW_INTERLEAVED);
  if (code < 0) {
    if (no_device(code))
      return fail(code, audio_output::error::device_open_failed);
    if (unsupported(code)) {
      (void)snd_pcm_close(pcm);
      return std::unexpected(audio_output::open_outcome::unsupported_format);
    }
    return fail(code, audio_output::error::device_open_failed);
  }
  code = snd_pcm_hw_params_set_format(pcm, parameters, SND_PCM_FORMAT_FLOAT_LE);
  if (code < 0) {
    if (no_device(code))
      return fail(code, audio_output::error::device_open_failed);
    if (unsupported(code)) {
      (void)snd_pcm_close(pcm);
      return std::unexpected(audio_output::open_outcome::unsupported_format);
    }
    return fail(code, audio_output::error::device_open_failed);
  }
  code = snd_pcm_hw_params_set_channels(pcm, parameters, requested.channels);
  if (code < 0) {
    if (no_device(code))
      return fail(code, audio_output::error::device_open_failed);
    if (unsupported(code)) {
      (void)snd_pcm_close(pcm);
      return std::unexpected(audio_output::open_outcome::unsupported_format);
    }
    return fail(code, audio_output::error::device_open_failed);
  }
  unsigned rate = requested.sample_rate;
  int direction = 0;
  code = snd_pcm_hw_params_set_rate_near(pcm, parameters, &rate, &direction);
  if (code < 0) {
    if (!unsupported(code))
      return fail(code, audio_output::error::device_open_failed);
    (void)snd_pcm_close(pcm);
    return std::unexpected(audio_output::open_outcome::unsupported_format);
  }
  if (rate != requested.sample_rate) {
    (void)snd_pcm_close(pcm);
    return std::unexpected(audio_output::open_outcome::unsupported_format);
  }
  snd_pcm_uframes_t period = requested.preferred_frames_per_callback;
  direction = 0;
  if ((code = snd_pcm_hw_params_set_period_size_near(pcm, parameters, &period, &direction)) < 0)
    return fail(code, audio_output::error::device_open_failed);
  if ((code = snd_pcm_hw_params(pcm, parameters)) < 0)
    return fail(code, audio_output::error::device_open_failed);
  direction = 0;
  if ((code = snd_pcm_hw_params_get_period_size(parameters, &period, &direction)) < 0)
    return fail(code, audio_output::error::device_open_failed);
  if (period == 0 || period > std::numeric_limits<std::uint32_t>::max() ||
      period > std::numeric_limits<std::size_t>::max() / requested.channels) {
    (void)snd_pcm_close(pcm);
    return std::unexpected(audio_output::open_outcome::unsupported_format);
  }

  try {
    impl_->block.resize(static_cast<std::size_t>(period) * requested.channels);
  } catch (...) {
    (void)snd_pcm_close(pcm);
    throw;
  }
  if ((code = snd_pcm_prepare(pcm)) < 0) {
    (void)snd_pcm_close(pcm);
    impl_->block.clear();
    throw_io(audio_output::error::device_open_failed);
  }
  impl_->pcm = pcm;
  impl_->actual = {.sample_rate = requested.sample_rate,
                   .channels = requested.channels,
                   .max_callback_frames = static_cast<std::uint32_t>(period)};
  impl_->has_error.store(false, std::memory_order_relaxed);
  impl_->status.store(audio_output::state::open, std::memory_order_release);
  return impl_->actual;
}

void output::start(audio_output::callback render) {
  if (impl_->status.load(std::memory_order_acquire) != audio_output::state::open)
    vtr::raise<vtr::state_conflict>(audio_output::error::invalid_state);
  if (render.render == nullptr)
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  impl_->render = render;
  impl_->callback_gate.reset();
  impl_->stopping.store(false, std::memory_order_release);
  impl_->status.store(audio_output::state::running, std::memory_order_release);
  try {
    impl_->worker = std::thread([implementation = impl_] { implementation->run(); });
  } catch (const std::system_error&) {
    impl_->close();
    throw_io(audio_output::error::device_start_failed);
  }
}

audio_output::stop_result output::stop(audio_output::stop_mode mode, vtr::time::duration timeout) {
  if (timeout.ns <= 0)
    vtr::raise<vtr::invalid_argument>(audio_output::error::invalid_request);
  if (impl_->worker.joinable() && impl_->worker.get_id() == std::this_thread::get_id())
    return audio_output::stop_result::called_from_callback;
  const auto current = impl_->status.load(std::memory_order_acquire);
  if (current == audio_output::state::closed)
    return audio_output::stop_result::not_started;
  if (current == audio_output::state::open) {
    impl_->close();
    return audio_output::stop_result::discarded;
  }
  if (current == audio_output::state::device_lost) {
    if (impl_->worker.joinable())
      impl_->worker.join();
    impl_->close();
    return audio_output::stop_result::device_lost;
  }
  impl_->stop_mode.store(mode, std::memory_order_relaxed);
  const auto now = clock::now().time_since_epoch();
  const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
  const auto deadline_ns = timeout.ns > std::numeric_limits<std::int64_t>::max() - now_ns
                               ? std::numeric_limits<std::int64_t>::max()
                               : now_ns + timeout.ns;
  impl_->stop_deadline_ns.store(deadline_ns, std::memory_order_relaxed);
  impl_->stop_result.store(audio_output::stop_result::discarded, std::memory_order_relaxed);
  impl_->callback_gate.request_stop();
  impl_->stopping.store(true, std::memory_order_release);
  if (impl_->worker.joinable())
    impl_->worker.join();
  const auto result = impl_->stop_result.load(std::memory_order_acquire);
  impl_->close();
  return result;
}

audio_output::stats output::stats() const noexcept {
  audio_output::stats snapshot{};
  snapshot.status = impl_->status.load(std::memory_order_acquire);
  if (impl_->has_error.load(std::memory_order_relaxed))
    snapshot.last_error = impl_->last_error.load(std::memory_order_relaxed);
  snapshot.callback_calls = impl_->callback_calls.load(std::memory_order_relaxed);
  snapshot.frames_rendered = impl_->frames_rendered.load(std::memory_order_relaxed);
  snapshot.callback_deadline_misses = impl_->deadline_misses.load(std::memory_order_relaxed);
  snapshot.reported_xruns = impl_->xruns.load(std::memory_order_relaxed);
  snapshot.xrun_count_supported = true;
  return snapshot;
}

} // namespace vtr::audio_linux
