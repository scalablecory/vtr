// web::zoned_display on the simulated host (<vtr/web/zoned_display.hpp>): the twin has no
// display, so the option's part holds nothing and changes nothing.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web/zoned_display.hpp>

namespace vtr::web::sim_host {

// web::zoned_display's part: nothing of its own (the header comment).
template <class Context>
class option_part<web::zoned_display, Context> {
public:
  explicit option_part(const Context& /*context*/) noexcept {}
};

} // namespace vtr::web::sim_host
