// The true peak of each frame of a sound that goes by, for what has to act on it: a limiter
// (decision 0247 item 24).
//
//   frame_peak<2> peaks(stereo(48000));
//   const double size = peaks.follow(frame);  // of the frame that came `late` before
//
// It is the peak that `true_peak` (true_peak.hpp) finds, by the same filter: the largest that
// `follow` gives is what that one reads, but for rounding. All memory is inside. For the audio
// thread: nothing allocates, locks or throws after the constructor.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vtr/audio_meter/true_peak.hpp>

namespace vtr::audio_meter {
// The peak of the loudest channel, frame by frame.
template <unsigned Room>
class frame_peak {
public:
  static constexpr std::size_t late = detail::peak_taps / 2; // frames

  // For one channel at 48000, until another one is assigned.
  frame_peak() = default;
  // Throws as `true_peak` does.
  explicit frame_peak(layout<Room> like)
      : channels_(true_peak<Room>(like).form().channels), stride_(detail::peak_stride(like.rate)) {}

  // One more frame, a finite sample for each channel. Returns the largest size of any channel
  // from the frame `late` before it to just before the next one.
  double follow(std::span<const double> frame) noexcept {
    VTR_ASSERT(frame.size() == channels_);
    for (unsigned channel = 0; channel < channels_; ++channel)
      heard_[channel][at_] = heard_[channel][at_ + detail::peak_taps] = frame[channel];
    at_ = at_ + 1 == detail::peak_taps ? 0 : at_ + 1;
    double highest = 0;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      const double* const samples = heard_[channel].data() + at_;
      highest = std::max(highest, fmath::fabs(samples[late - 1]));
      for (std::size_t place = stride_; place < detail::peak_places; place += stride_)
        highest = std::max(highest, fmath::fabs(sum(detail::peak_filter[place - 1], samples)));
    }
    return highest;
  }

private:
  static double sum(const std::array<float, detail::peak_taps>& taps,
                    const double* samples) noexcept {
    std::array<double, 8> sums{}; // side by side, so that a processor can add many at once
    for (std::size_t tap = 0; tap < detail::peak_taps; tap += sums.size())
      for (std::size_t lane = 0; lane < sums.size(); ++lane)
        sums[lane] += static_cast<double>(taps[tap + lane]) * samples[tap + lane];
    double all = 0;
    for (const double one : sums)
      all += one;
    return all;
  }

  // Of each channel the last 32 samples, each twice, so that they lie in a row from any place.
  std::array<std::array<double, 2 * detail::peak_taps>, Room> heard_{};
  std::size_t at_ = 0; // the oldest of the 32
  unsigned channels_ = 1;
  std::size_t stride_ = 1; // of the eight places, how many to the next
};
} // namespace vtr::audio_meter
