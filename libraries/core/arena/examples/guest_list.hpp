// Reads a guest list, for two of the examples.
#pragma once

#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/arena_vector.hpp>

// guide: read
// Adds the names of a line such as "Anna,Ben" to the list, and keeps their text in `texts`.
// false: a name is empty, or there is no memory. Some names may then be in the list already.
inline bool read_line(vtr::alloc::arena& texts, vtr::alloc::arena_vector<std::string_view>& guests,
                      std::string_view line) {
  for (;;) {
    const std::size_t end = line.find(',');
    const auto name = texts.copy(line.substr(0, end));
    if (!name || name->empty() || !guests.push_back(*name))
      return false;
    if (end == line.npos)
      return true;
    line.remove_prefix(end + 1);
  }
}
// guide: end
