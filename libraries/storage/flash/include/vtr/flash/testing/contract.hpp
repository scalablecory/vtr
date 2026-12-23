// Contract suite for flash::device implementations (decision 0218): the one in memory
// (vtr/flash/memory_device.hpp) and drivers on their models and on emulated parts.
//
// Fixture requirements:
//   typename F::device_type;  F::device_type& device();
//   vtr::lease buffer();       // fresh and empty, at least two program units and 64 bytes
//   bool run(vtr::task<void>); // drives the device until the task ends; false on a stall
//   std::size_t buffers_free(); // leases buffer() can still hand out
// Optional, for the cases that need them:
//   void cut_at(unsigned step); // the power goes off at step `step` from now, where a
//   bool powered();             // program's or an erase's pieces are the steps; operations
//   void power_on();            // then throw io_failure until power_on()
//   void stick();               // no piece ends until unstick()
//   void unstick();
// case_applies<F>(name) says whether a fixture has what a case needs. Running one that does
// not apply fails, so that a device is never said to have passed what it was not tested for.
//
// The device has at least eight erase units; the suite erases units 0 to 3 and the last,
// and leaves nothing behind that a later case relies on.
#pragma once

#include <iterator>
#include <string_view>
#include <vtr/flash/flash.hpp>
#include <vtr/flash/testing/detail/contract_cases.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::flash::testing {

// The cases, for a fixture to run each as a test of its own.
inline constexpr const char* case_names[] = {
    "geometry_valid",   "erased_reads_ones", "program_read", "single_units", "across_pages",
    "erase_neighbours", "last_unit",         "read_appends", "refusals",     "cancel_before",
    "cancel_in_flight", "concurrent",        "power_cuts",   "stays_busy"};

// False for a case that needs a hook `F` does not have.
template <class F>
constexpr bool case_applies(std::string_view name) noexcept {
  if (name == "power_cuts")
    return can_cut<F>;
  if (name == "stays_busy")
    return can_stick<F>;
  return true;
}

// Runs the case `name`; the report is ok() when it passed.
template <class F>
io::testing::report run_case(F& fixture, std::string_view name) {
  static_assert(device<typename F::device_type>);
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, io::testing::report&);
  };
  constexpr entry table[] = {
      {"geometry_valid", &cases::geometry_valid<F>},
      {"erased_reads_ones", &cases::erased_reads_ones<F>},
      {"program_read", &cases::program_read<F>},
      {"single_units", &cases::single_units<F>},
      {"across_pages", &cases::across_pages<F>},
      {"erase_neighbours", &cases::erase_neighbours<F>},
      {"last_unit", &cases::last_unit<F>},
      {"read_appends", &cases::read_appends<F>},
      {"refusals", &cases::refusals<F>},
      {"cancel_before", &cases::cancel_before<F>},
      {"cancel_in_flight", &cases::cancel_in_flight<F>},
      {"concurrent", &cases::concurrent<F>},
      {"power_cuts", &cases::power_cuts<F>},
      {"stays_busy", &cases::stays_busy<F>},
  };
  static_assert(std::size(table) == std::size(case_names));
  io::testing::report result;
  for (const entry& c : table) {
    if (name != c.name)
      continue;
    result.suite_case = c.name;
    if (!fixture.run(io::testing::guarded(c.fn, fixture, result)))
      result.expr = "did not complete (stall or timeout)";
    return result;
  }
  result.suite_case = "unknown case";
  result.expr = "no flash contract case of that name";
  return result;
}

} // namespace vtr::flash::testing
