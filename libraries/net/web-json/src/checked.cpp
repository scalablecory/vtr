// The answer that only a type with a check() has: the 422 problem (vtr/web/json.hpp).
#include <vtr/web/detail/json_problem.hpp>
#include <vtr/web/json.hpp>

namespace vtr::web::json_detail {

void write_unprocessable(http::response& rs, const problem& wrong) noexcept {
  write_as_problem<422>(rs, "Unprocessable Content\n", wrong);
}

} // namespace vtr::web::json_detail
