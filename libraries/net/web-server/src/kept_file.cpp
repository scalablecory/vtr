// The lines for the owner of a file that others can open.
#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vtr/web/detail/kept_file.hpp>

namespace vtr::web::detail {

line open_file_line(std::string_view path, std::string_view what, bool can_read, bool can_write,
                    bool mended_below) noexcept {
  line out;
  const std::string_view how = !can_write ? "read" : can_read ? "read and change" : "change";
  out << path.substr(0, most_of_a_path) << " holds " << what << ", and others on this machine can "
      << how << " it";
  out << (mended_below ? "."
                       : ": chmod 600 helps, or another owner or disk if that changes nothing");
  return out;
}

std::string_view next_line(std::string_view& text) noexcept {
  const std::size_t end = std::min(text.find('\n'), text.size());
  const std::string_view first = text.substr(0, end);
  text.remove_prefix(std::min(end + 1, text.size()));
  return first;
}

} // namespace vtr::web::detail
