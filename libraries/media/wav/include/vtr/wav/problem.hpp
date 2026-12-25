// What can go wrong with a whole WAV file: what is in it (`error`), or the way to it
// (`file_error`). `load`, `save` and their like return a `problem`, which is one of the two,
// and `describe` says either in words.
#pragma once
#include <cstdint>
#include <vtr/wav/error.hpp>

namespace vtr::wav {
// `not_found`: there is no such file; `cannot_read`, `cannot_write`: the system refused, or
// a disk is full; `same_file`: a file that would be written while it is read; `form`: a
// sample rate or a number of channels that a WAV file has no room for; `partial_frame`: a
// sound whose samples are not whole frames; `short_block`: no room for one frame;
// `rate`: a sound that cannot be loaded at the rate that was asked for.
enum class file_error : std::uint8_t {
  not_found,
  cannot_read,
  cannot_write,
  same_file,
  form,
  partial_frame,
  short_block,
  rate
};
[[nodiscard]] constexpr const char* describe(file_error why) noexcept {
  switch (why) {
  case file_error::not_found:
    return "there is no such file";
  case file_error::cannot_read:
    return "the file cannot be read";
  case file_error::cannot_write:
    return "the file cannot be written: is its folder there, and is there room on the disk?";
  case file_error::same_file:
    return "this is the file that is being read: write to another one, and rename it then";
  case file_error::form:
    return "a WAV file cannot have this sample rate, or this number of channels";
  case file_error::partial_frame:
    return "the sound ends inside a frame: a channel has one sample less than another";
  case file_error::short_block:
    return "there is no room for a sample of each channel";
  case file_error::rate:
    return "the sound cannot be made into one of the sample rate that the program asks for: "
           "this one is more than 256 times the other, or no rate";
  }
  return "unknown error";
}

// Either of the two. Compare it with a value of either.
class problem {
public:
  constexpr problem(error why) noexcept : content_(why), in_content_(true) {}
  constexpr problem(file_error why) noexcept : way_(why) {}
  friend constexpr bool operator==(const problem&, const problem&) = default;
  [[nodiscard]] friend constexpr const char* describe(const problem& why) noexcept {
    return why.in_content_ ? describe(why.content_) : describe(why.way_);
  }

private:
  error content_ = error::signature;       // when `in_content_`
  file_error way_ = file_error::not_found; // otherwise
  bool in_content_ = false;
};
} // namespace vtr::wav
