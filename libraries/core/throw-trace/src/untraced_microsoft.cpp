// find and counters on the Microsoft ABI, whose throws nothing captures: no exception has a
// record.
#include <vtr/throw_trace/trace.hpp>

namespace vtr::throw_trace {

static_assert(!captures);

std::optional<record> find(const std::exception& /*thrown*/) noexcept { return std::nullopt; }

stats counters() noexcept { return {}; }

} // namespace vtr::throw_trace
