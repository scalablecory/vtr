// What drive::list() gives: the files and directories of one directory, in memory of its own, so it
// stays good when the card has gone.
//
//   const auto files = co_await drive.list("/logs");
//   for (const auto& file : files)
//     std::printf("%.*s\n", static_cast<int>(file.name.size()), file.name.data());
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/drive/clock.hpp>
#include <vtr/drive/detail/page_memory.hpp>

namespace vtr::drive {

namespace detail {
inline constexpr std::size_t beside_bytes = 13; // ".1A2B3C4D.new", what keep() adds to a name
} // namespace detail

// One of them. The name is in the listing's memory.
struct entry {
  std::string_view name; // UTF-8, without the directory
  std::uint64_t size = 0;
  date_time changed;
  bool is_directory = false;
  // The two that only the list of a drive has that is open by open_from_copies().
  // The card has lost the place where it says where the list of files ends, or a directory above
  // has. So this may be a file that somebody deleted, and **its bytes can be another file's.** Show
  // it apart from the others.
  bool may_be_deleted = false;
  // A cut in a keep() left it beside the name that it was to have: own_name(). load() of that name
  // gives what counts of the two, or says that it cannot be read.
  bool left_by_keep = false;

  // The name to load it by, and to save it under.
  [[nodiscard]] std::string_view own_name() const noexcept {
    return left_by_keep ? name.substr(0, name.size() - detail::beside_bytes) : name;
  }
};

// In the order in which the directory has them, which is any. To sort:
// `std::ranges::sort(files, {}, &vtr::drive::entry::name)`. It moves and is not copied; the names
// of its entries stay good then. Its pages come from alloc::pages.
class listing {
public:
  listing() noexcept = default;
  listing(listing&& from) noexcept
      : entries_(std::move(from.entries_)), names_(std::move(from.names_)),
        count_(std::exchange(from.count_, 0)), name_bytes_(std::exchange(from.name_bytes_, 0)),
        whole_(from.whole_) {}
  listing& operator=(listing&& from) noexcept {
    std::swap(entries_, from.entries_);
    std::swap(names_, from.names_);
    std::swap(count_, from.count_);
    std::swap(name_bytes_, from.name_bytes_);
    std::swap(whole_, from.whole_);
    return *this;
  }

  [[nodiscard]] entry* begin() noexcept { return all().data(); }
  [[nodiscard]] entry* end() noexcept { return all().data() + count_; }
  [[nodiscard]] const entry* begin() const noexcept { return all().data(); }
  [[nodiscard]] const entry* end() const noexcept { return all().data() + count_; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  entry& operator[](std::size_t index) noexcept {
    VTR_ASSERT(index < count_);
    return all()[index];
  }
  const entry& operator[](std::size_t index) const noexcept {
    VTR_ASSERT(index < count_);
    return all()[index];
  }

  // Whether everything is in it. False when there was more than list_options::at_most, an entry
  // that a cut has damaged and that a repair may bring back, or one with a name that is none.
  [[nodiscard]] bool is_whole() const noexcept { return whole_; }

  // For basic_drive only. `one.name` is copied. False without memory for it.
  bool add(entry one) {
    if (!grow_names(one.name.size()) || !grow_entries())
      return false;
    char* const name = text() + name_bytes_;
    std::ranges::copy(one.name, name);
    one.name = {name, one.name.size()};
    name_bytes_ += one.name.size();
    new (entries_.bytes().data() + count_ * sizeof(entry)) entry(one);
    ++count_;
    return true;
  }
  // For basic_drive only.
  void is_a_part() noexcept { whole_ = false; }

private:
  static constexpr std::size_t first_bytes = 4096;

  [[nodiscard]] std::span<entry> all() const noexcept {
    return {reinterpret_cast<entry*>(entries_.bytes().data()), count_};
  }
  [[nodiscard]] char* text() const noexcept {
    return reinterpret_cast<char*>(names_.bytes().data());
  }

  bool grow_entries() {
    const auto old = entries_.bytes();
    if ((count_ + 1) * sizeof(entry) <= old.size())
      return true;
    detail::page_memory larger(std::max(first_bytes, 2 * old.size()));
    if (larger.bytes().empty())
      return false;
    for (std::size_t i = 0; i < count_; ++i)
      new (larger.bytes().data() + i * sizeof(entry)) entry(all()[i]);
    entries_ = std::move(larger);
    return true;
  }
  bool grow_names(std::size_t more) {
    const auto old = names_.bytes();
    if (name_bytes_ + more <= old.size())
      return true;
    detail::page_memory larger(std::max(first_bytes, 2 * old.size())); // a name has 765 at most
    if (larger.bytes().empty())
      return false;
    std::ranges::copy(old.first(name_bytes_), larger.bytes().begin());
    for (entry& one : all())
      one.name = {reinterpret_cast<char*>(larger.bytes().data()) + (one.name.data() - text()),
                  one.name.size()};
    names_ = std::move(larger);
    return true;
  }

  detail::page_memory entries_, names_; // `count_` of entry, and their names one after another
  std::size_t count_ = 0, name_bytes_ = 0;
  bool whole_ = true;
};

} // namespace vtr::drive
