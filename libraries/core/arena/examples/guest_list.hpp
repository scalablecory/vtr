// Reads a guest list, for two of the examples.
#pragma once

#include <string_view>
#include <vtr/arena/arena.hpp>

// guide: read
struct guest {
  std::string_view name;
  const guest* before; // the one who came before on the list
};

// Adds the names of a line such as "Anna,Ben" to the list. false: a name is empty, or there
// is no memory; the list is then as it was.
inline bool read_line(vtr::alloc::arena& notes, std::string_view line, const guest*& list) {
  const guest* longer = list;
  for (;;) {
    const std::size_t end = line.find(',');
    const auto name = notes.copy(line.substr(0, end));
    if (!name || name->empty())
      return false;
    longer = notes.make<guest>(*name, longer);
    if (longer == nullptr)
      return false;
    if (end == line.npos) {
      list = longer;
      return true;
    }
    line.remove_prefix(end + 1);
  }
}
// guide: end
