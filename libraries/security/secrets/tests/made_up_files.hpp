// A disk in memory for the steps of file_calls.hpp. Any call can fail, or be the last one before
// the power goes: then the disk has only what was flushed, and a file whose name was not flushed
// has the old name or the new. Two programs at one moment are the hook `before_name`, which runs
// when a file is about to get its name. A link is a name in `links`, which leads to another.
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/secrets/file_calls.hpp>

namespace vtr::secrets::testing {

using content = std::vector<std::byte>;

inline content content_of(std::string_view text) {
  const auto bytes = std::as_bytes(std::span(text));
  return {bytes.begin(), bytes.end()};
}

struct power_cut {};

struct made_up_disk {
  struct one_file {
    content now;
    content flushed;
    rights who{known::no, known::no};
  };
  struct handle {
    std::shared_ptr<one_file> of;
    std::size_t at = 0;
    bool writing = false;
  };
  using file = handle;
  using name = std::string;

  std::map<std::string, std::shared_ptr<one_file>, std::less<>> names;
  std::map<std::string, std::shared_ptr<one_file>, std::less<>> flushed_names;
  rights new_files{known::no, known::no}; // of the disk
  known folder = known::no;               // whether others may write in it
  std::map<std::string, std::string, std::less<>> links;
  std::string circle; // a link that leads to itself
  std::function<void()> before_name;
  std::size_t most_at_once = 1000; // that one read gives
  int calls = 0;
  int fails_at = 0; // the number of the call that fails, from 1
  outcome fails_with = outcome::failed;
  int cut_at = 0; // the number of the call that the power does not live to see
  std::vector<std::string> done;

  void put(std::string_view path, std::string_view text, rights who = {known::no, known::no}) {
    auto one = std::make_shared<one_file>();
    one->now = one->flushed = content_of(text);
    one->who = who;
    names[std::string(path)] = flushed_names[std::string(path)] = one;
  }
  [[nodiscard]] std::string text(std::string_view path) const {
    const auto at = names.find(path);
    if (at == names.end())
      return "none";
    return {reinterpret_cast<const char*>(at->second->now.data()), at->second->now.size()};
  }

  bool step(const char* what) {
    done.emplace_back(what);
    ++calls;
    if (calls == cut_at)
      throw power_cut{};
    return calls != fails_at;
  }

  outcome open(std::string_view path, file& out) {
    if (!step("open"))
      return outcome::failed;
    const auto at = names.find(follow(path).value_or(""));
    if (at == names.end())
      return outcome::nothing;
    out = {at->second, 0, false};
    return outcome::done;
  }
  rights who_can(const file& of, bool group_meant) {
    if (!step("who_can"))
      return {known::not_known, known::not_known};
    return group_meant && only_the_group ? rights{known::no, known::no} : of.of->who;
  }
  // These two only look, and are no steps.
  [[nodiscard]] known others_in_folder(std::string_view, bool group_meant) const {
    return group_meant && only_the_group ? known::no : folder;
  }
  bool only_the_group = false; // is who else can use the files and the folder
  [[nodiscard]] std::optional<std::string> follow(std::string_view path) const {
    if (path == circle)
      return std::nullopt;
    const auto at = links.find(path);
    return at == links.end() ? std::string(path) : at->second;
  }
  std::optional<std::size_t> read(file& from, std::span<std::byte> room) {
    if (!step("read"))
      return std::nullopt;
    const std::size_t some = std::min({room.size(), from.of->now.size() - from.at, most_at_once});
    std::copy_n(from.of->now.begin() + static_cast<std::ptrdiff_t>(from.at), some, room.begin());
    from.at += some;
    return some;
  }
  outcome make_beside(std::string_view path, file& out, name& made) {
    if (!step("make_beside"))
      return fails_with;
    made = std::string(path) + ".new";
    out = {std::make_shared<one_file>(), 0, true};
    out.of->who = new_files;
    names[made] = out.of;
    return outcome::done;
  }
  outcome write(file& to, std::span<const std::byte> bytes) {
    if (!step("write")) {
      to.of->now.assign(bytes.begin(), bytes.begin() + 1); // half of it
      return fails_with;
    }
    to.of->now.assign(bytes.begin(), bytes.end());
    return outcome::done;
  }
  outcome flush(file& of) {
    if (!step("flush"))
      return fails_with;
    of.of->flushed = of.of->now;
    return outcome::done;
  }
  outcome give_name(const name& made, std::string_view path, bool replace) {
    if (before_name)
      std::exchange(before_name, nullptr)();
    if (!step("give_name"))
      return fails_with;
    if (!names.contains(made))
      return outcome::nothing;
    if (names[made].use_count() > 1)
      return outcome::failed; // still open: Windows says no
    if (!replace && (names.contains(path) || links.contains(path)))
      return outcome::exists;
    names[std::string(path)] = names[made];
    links.erase(std::string(path));
    names.erase(made);
    return outcome::done;
  }
  outcome flush_name(std::string_view) {
    if (!step("flush_name"))
      return outcome::failed;
    flushed_names = names;
    return outcome::done;
  }
  std::vector<std::string> swept; // the paths that it was called for
  void sweep(std::string_view path) { swept.emplace_back(path); }
  void remove(const name& made) {
    if (cut_at != 0 && calls >= cut_at)
      return; // nobody is there to do it
    names.erase(made);
  }
};
static_assert(file_calls<made_up_disk>);

} // namespace vtr::secrets::testing
