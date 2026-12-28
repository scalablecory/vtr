// How a server takes a secret of its own from a file (web::kept_in, vtr/web/kept_in.hpp), or makes
// it and writes it there.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/detail/wiped.hpp>
#include <vtr/web/kept_in.hpp>

namespace vtr::web::detail {

// "house.key holds the server's key, and others on this machine can read it: chmod 600 helps, or
// another owner or disk if that changes nothing". One of the two is true. With `mended_below` it
// ends after "read it": what helps is in lines of its own.
line open_file_line(std::string_view path, std::string_view what, bool can_read, bool can_write,
                    bool mended_below) noexcept;
// Takes the first line off `text`.
std::string_view next_line(std::string_view& text) noexcept;

// What a file can hold: `most_file` is its greatest size, and `what` its name in a line.
template <class Secret>
concept secret_in_file = requires(Secret& one, std::span<const std::byte> file,
                                  std::span<std::byte, Secret::most_file> room) {
  // Whether the file's is good for this start; else it is made anew. Throws: for a file that
  // is something else, or damaged, which stays as it is.
  { one.take(file) } -> std::same_as<bool>;
  one.make();
  { one.to_file(room) } -> std::same_as<std::span<const std::byte>>;
  { Secret::what } -> std::convertible_to<std::string_view>;
};

// Servers that start at once have one file, and each serves what is in it: one makes it or
// replaces it at a time, under the file's lock. The wait for that lock has an end, after which
// the file is written without it: a holder that hangs keeps no server from its start.
template <secret_in_file Secret, class Network, class Tell>
class kept_file {
  static_assert(keeps_secrets<Network>,
                "web::kept_in: this network's machine has no files. Keep it in flash or on a disk: "
                "web::kept_in(place), with a place of kept::value");

public:
  // All outlive it. `tell` takes a line for the program's user.
  kept_file(Network& net, std::string_view path, Secret& one, Tell& tell) noexcept
      : net_(&net), path_(path), one_(&one), tell_(&tell) {}

  // The secret is what the file says then. Whether the file was made here, and holds it.
  task<bool> take_or_make() {
    for (int turn = 0; !settle(turn == most_turns); ++turn)
      (void)co_await net_->loop().sleep_for(time::milliseconds(10));
    co_return made_;
  }

private:
  static constexpr int most_turns = 200; // of 10 ms

  enum class file_is : std::uint8_t { missing, out_of_date, taken };
  file_is look() {
    wiped<std::array<std::byte, Secret::most_file + 1>> file; // one more shows a longer one
    const auto found = net_->read_secret(path_, file.value);
    if (!found)
      return file_is::missing;
    const bool good = one_->take(std::span<const std::byte>(file.value).first(found->size));
    if (!warned_ && (found->others_can_read || found->others_can_write)) {
      warned_ = true;
      std::string_view mend = found->mend; // told whole: half of a command is none
      (*tell_)(open_file_line(path_, Secret::what, found->others_can_read, found->others_can_write,
                              !mend.empty())
                   .view());
      while (!mend.empty())
        (*tell_)(next_line(mend));
    }
    return good ? file_is::taken : file_is::out_of_date;
  }
  // Takes what the file says, or makes it anew and writes it. False when somebody else has the
  // file's lock; `without_lock` it goes on then.
  bool settle(bool without_lock) {
    if (look() == file_is::taken)
      return true;
    const auto lock = net_->lock_secret(path_);
    if (!lock && !without_lock)
      return false;
    // Another may have written it since that look.
    if (look() == file_is::taken)
      return true;
    {
      wiped<std::array<std::byte, Secret::most_file>> file;
      one_->make();
      net_->write_secret(path_, one_->to_file(file.value));
    }
    // What is there now is served: without a lock another may have written it once more. The disk
    // of a stick also forgets that the file is for its user alone, which this look says.
    const file_is now = look();
    if (now == file_is::out_of_date)
      one_->make(); // theirs is for another start than this one
    made_ = now == file_is::taken;
    return true;
  }

  Network* net_;
  std::string_view path_;
  Secret* one_;
  Tell* tell_;
  bool warned_ = false;
  bool made_ = false;
};

} // namespace vtr::web::detail
