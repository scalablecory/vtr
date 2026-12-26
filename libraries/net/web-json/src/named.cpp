// The 400 problem of a type that has an enumeration in it (vtr/web/json.hpp): with the names
// that there are, when the body had none of them.
#include <vtr/web/detail/json_problem.hpp>
#include <vtr/web/json.hpp>

namespace vtr::web::json_detail {

void write_problem(http::response& rs, const vtr::json::named_read_failure& failure) noexcept {
  write_as_problem<400>(rs, "Bad Request\n", failure);
}

} // namespace vtr::web::json_detail
