// The authorities that this Windows trusts, for `verify_chain` and
// `x509_crypto::verify_chain_for` (decision 0242 item 15). x509-linux has a header of the
// same path; in CMake the component `x509-system` is the one of the two for the system that
// is built for.
//
// Read from the user's store of root certificates, which shows the machine's and the
// company's too. Left out are those that Windows distrusts, those that are not for servers,
// those whose trust it has ended, and those that it trusts for some names only. One that it
// trusts only for certificates from before a date is in the list with that date, and
// `certificates()` does not show it (`certificate_list::trusted` does).
//
// The list also knows which certificates Windows distrusts whoever signed them, and can ask
// Windows for an authority that it lacks (`system_trust`). Give it whole to whatever checks a
// server.
//
// Windows brings only some authorities, and loads one of the others when its own check first
// needs it. This function does not cause that, so a good server can be `unknown_issuer` here
// and fine in a browser. What was withdrawn it does not know.
#pragma once

#include <vtr/x509/anchors_error.hpp>
#include <vtr/x509/pem.hpp>

namespace vtr::x509 {

// The certificates of the store. It reads the store anew each time: call it once at the
// start, and again when the list may have changed. What `parse_trust_anchor` cannot read is
// left out and counted (`certificate_list::left_out`); what Windows does not trust for servers
// is left out and not counted.
// Throws `state_conflict` (`anchors_error::no_list`) when nothing is left; `io_failure` when
// Windows does not open the store of roots (`anchors_error::unreadable`) or the one of
// distrusted certificates, or a list of those is damaged (`distrusted_unreadable`) or of an
// unknown kind (`distrusted_unknown`); `out_of_space` (`anchors_error::too_large`) over
// `max_pem_certificates`.
[[nodiscard]] certificate_list system_anchors();

} // namespace vtr::x509
