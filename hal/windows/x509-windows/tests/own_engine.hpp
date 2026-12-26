// What x509_windows_own_engine.cpp decides, for its test.
#pragma once

namespace vtr::x509::testing {
// Whether a program of this tree may ask `engine` for a certificate chain: none of the machine's.
bool may_ask_for_a_chain(void* engine) noexcept;
} // namespace vtr::x509::testing
