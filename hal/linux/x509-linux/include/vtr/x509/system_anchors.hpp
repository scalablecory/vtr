// The authorities that this Linux system trusts, for `verify_chain` and
// `x509_crypto::verify_chain_for` (decision 0242 item 15). x509-windows has a header of the
// same path; in CMake the component `x509-system` is the one of the two for the system that
// is built for.
//
// Read from the first file that exists of `system_anchor_files`. No environment variable is
// asked: whoever sets SSL_CERT_FILE would choose whom the program trusts.
//
// Not in such a file, and so not known here: that an authority is trusted only for
// certificates from before some date, or only for some names; and what was withdrawn.
#pragma once

#include <span>
#include <vtr/x509/anchors_error.hpp>
#include <vtr/x509/pem.hpp>

namespace vtr::x509 {

// Where distributions keep the list, one PEM file for programs that look for a server.
inline constexpr const char* system_anchor_files[] = {
    "/etc/ssl/certs/ca-certificates.crt",                // Debian, Ubuntu, Arch, Gentoo
    "/etc/pki/tls/certs/ca-bundle.crt",                  // Fedora
    "/etc/ssl/ca-bundle.pem",                            // openSUSE
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // RHEL
    "/etc/ssl/cert.pem",                                 // Alpine
};

// The certificates in the first of `files` that exists. It reads the file anew each time:
// call it once at the start, and again when the list may have changed. What cannot be read of
// it is left out and counted (`certificate_list::left_out`).
// Throws `state_conflict` (`anchors_error::no_list`) when none of them exists, or no
// certificate in the one that does can be read; `io_failure` (`anchors_error::unreadable`)
// when it exists and cannot be opened or read, without a look at the next;
// `out_of_space` (`anchors_error::too_large`) over `max_pem_text` or `max_pem_certificates`.
[[nodiscard]] certificate_list
system_anchors(std::span<const char* const> files = system_anchor_files);

} // namespace vtr::x509
