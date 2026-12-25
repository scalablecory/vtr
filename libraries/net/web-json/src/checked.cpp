// The answers that only a type with a check() or with containers has: the 422 problem and the
// 503 (vtr/web/json.hpp).
#include <vtr/web/detail/json_problem.hpp>
#include <vtr/web/json.hpp>

namespace vtr::web::json_detail {

void write_unprocessable(http::response& rs, const problem& wrong) noexcept {
  write_as_problem<422>(rs, "Unprocessable Content\n", wrong);
}

void write_no_memory(http::response& rs) noexcept {
  rs.clear_body();
  rs.status = 503;
  (void)rs.write("Service Unavailable\n"); // a buffer too small for it leaves the body empty
}

} // namespace vtr::web::json_detail
