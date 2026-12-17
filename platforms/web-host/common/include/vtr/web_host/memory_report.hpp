// The pools a host names for its memory report (decision 0113 item 13): in an image built
// with VTR_WEB_HOST_MEMORY_REPORT 1 (hello_web_report, examples/hello-web/CMakeLists.txt),
// each host pool and each service's pool is entered here as it is built, and the UEFI host
// prints them with the system pages' gauge on request (src/host.cpp, report_memory). In
// every other build report_pool is empty: the calls compile to nothing, and the list does
// not exist.
#pragma once

#include <vtr/pools/buffer_pool.hpp>

#ifndef VTR_WEB_HOST_MEMORY_REPORT
#define VTR_WEB_HOST_MEMORY_REPORT 0
#endif

namespace vtr::web_host {

#if VTR_WEB_HOST_MEMORY_REPORT
// A pool in the report: its name (a literal) and the pool, which lives as long as the image.
struct reported_pool {
  const char* name;
  const buffer_pool* pool;
};
// The most pools a report names; past it a pool is left out (the report says how many).
inline constexpr unsigned max_reported_pools = 32;
// The pools entered, in the order they were built, and how many were entered (more than
// max_reported_pools when some were left out). Single core: entered during bring-up.
inline reported_pool reported_pools[max_reported_pools] = {};
inline unsigned reported_count = 0;

// Enters `pool`, which must outlive the image, under `name`.
inline void report_pool(const char* name, const buffer_pool& pool) noexcept {
  if (reported_count < max_reported_pools)
    reported_pools[reported_count] = {name, &pool};
  ++reported_count;
}
#else
// Nothing: the image has no memory report.
inline void report_pool(const char*, const buffer_pool&) noexcept {}
#endif

} // namespace vtr::web_host
