// Reads a guest list, for two of the examples.
#pragma once

#include <algorithm>
#include <string_view>
#include <vtr/arena/arena.hpp>

// guide: read
struct guest {
  std::string_view name;
  const guest* before; // the one who came before on the list
};

// Adds the names of a line such as "Anna,Ben" to those before. nullptr: a name is missing
// between two commas, or there is no memory.
inline const guest* read_line(vtr::alloc::arena& notes, std::string_view line, const guest* last) {
  while (!line.empty()) {
    const std::size_t end = std::min(line.find(','), line.size());
    const auto name = notes.copy(line.substr(0, end));
    if (!name || name->empty())
      return nullptr;
    last = notes.make<guest>(*name, last);
    if (last == nullptr)
      return nullptr;
    line.remove_prefix(std::min(end + 1, line.size()));
  }
  return last;
}
// guide: end
