// The line for the owner of a file that others can open.
#include <vtr/web/detail/kept_file.hpp>

namespace vtr::web::detail {

line open_file_line(std::string_view path, std::string_view what, bool can_read,
                    bool can_write) noexcept {
  line out;
  const std::string_view how = !can_write ? "read" : can_read ? "read and change" : "change";
  out << path.substr(0, most_of_a_path) << " holds " << what << ", and others on this machine can "
      << how << " it: chmod 600 helps, or another owner or disk if that changes nothing";
  return out;
}

} // namespace vtr::web::detail
