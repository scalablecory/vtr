// The authorities that this Windows trusts, for `verify_chain` and
// `x509_crypto::verify_chain_for` (decision 0242 item 15). x509-linux has a header of the
// same path; in CMake the component `x509-system` is the one of the two for the system that
// is built for.
//
// Read from the user's store of root certificates, which shows the machine's and the
// company's too. Left out are what is in the store of untrusted certificates, and what
// Windows marks as not for servers.
//
// Windows brings only some authorities, and loads one of the others when its own check first
// needs it. This function does not cause that, so a good server can be `unknown_issuer` here
// and fine in a browser. Nor does it know that an authority is trusted only for certificates
// from before some date, or what was withdrawn.
#pragma once

#include <vtr/x509/anchors_error.hpp>
#include <vtr/x509/pem.hpp>

namespace vtr::x509 {

// The certificates of the store. It reads the store anew each time: call it once at the
// start, and again when the list may have changed. What `parse_trust_anchor` cannot read is
// left out and counted (`certificate_list::left_out`); what is not trusted for servers is not
// counted.
// Throws `state_conflict` (`anchors_error::no_list`) when nothing is left; `io_failure`
// (`anchors_error::unreadable`) when Windows does not open a store; `out_of_space`
// (`anchors_error::too_large`) over `max_pem_certificates`.
[[nodiscard]] certificate_list system_anchors();

} // namespace vtr::x509
