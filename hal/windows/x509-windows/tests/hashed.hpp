// Certificates with the two hashes by which Windows' list names them. OpenSSL and Python
// computed these, not Windows: the MD5 of the public key's bits, and the hash of the
// TBSCertificate. The certificates are of x509's tests/certs.
#pragma once

#include "roots.hpp"

struct hashed {
  const char* what;
  const char* pem;
  const char* key;
  const char* signature; // empty where the signature is over no hash
};

inline constexpr char p384_root[] = R"(-----BEGIN CERTIFICATE-----
MIIBqTCCAS+gAwIBAgICED0wCgYIKoZIzj0EAwMwHTEbMBkGA1UEAwwSdnRyIHRl
c3Qgcm9vdCBwMzg0MB4XDTI1MDEwMTAwMDAwMFoXDTMwMDEwMTAwMDAwMFowHTEb
MBkGA1UEAwwSdnRyIHRlc3Qgcm9vdCBwMzg0MHYwEAYHKoZIzj0CAQYFK4EEACID
YgAEghV11Fhtiw9NkviIupdfvltvXwgIpNYRFBzqkjlRX+/XfEldrFmbuaJIsxSi
BiNw5NQkzO9p7otDS1J5Ab4P6e5kO91V1OpZ9tmk6hIFdcULtFEUi2mhwpe/fqjO
UZ+Co0IwQDAPBgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBBjAdBgNVHQ4E
FgQUFwFKcK17//cRd56d8K5wIREyqcgwCgYIKoZIzj0EAwMDaAAwZQIxAJ9F4wrt
lNOJhc/Qw8RSZIRpOJxDa/nCJeX6kjelg8VgeHUJVXgT0MUknFrVTC1OqQIweW33
2kjSUE+a22mMFQJal+2FGhlAxWrvCj141fnt2GRyZPMauIOtznT5kB/gwkd+
-----END CERTIFICATE-----
)";
inline constexpr char pss_leaf[] = R"(-----BEGIN CERTIFICATE-----
MIIC+jCCAbKgAwIBAgICEEQwPQYJKoZIhvcNAQEKMDCgDTALBglghkgBZQMEAgKh
GjAYBgkqhkiG9w0BAQgwCwYJYIZIAWUDBAICogMCATAwHDEaMBgGA1UEAwwRdnRy
IHRlc3Qgcm9vdCByc2EwHhcNMjUwMTAxMDAwMDAwWhcNMzAwMTAxMDAwMDAwWjAP
MQ0wCwYDVQQDDARsZWFmMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE1y+KFtv2
/DMC3mmtXKqGL82AWvL4pEE+wX1OukrkpAmuslkux5m27lIL2TMu+3k51KFX7ICR
9F/DOaG5euFF0qOBvTCBujAOBgNVHQ8BAf8EBAMCB4AwEwYDVR0lBAwwCgYIKwYB
BQUHAwEwUwYDVR0RBEwwSoILZXhhbXBsZS5jb22CD3d3dy5leGFtcGxlLmNvbYIS
Ki53aWxkLmV4YW1wbGUuY29thwTAAAIBhxAgAQ24AAAAAAAAAAAAAAABMB0GA1Ud
DgQWBBTmebcHMghu2ZV30qHrk/rPwkwrCDAfBgNVHSMEGDAWgBTYpartxrHgMed5
Bz1QPcZnsi9pEDA9BgkqhkiG9w0BAQowMKANMAsGCWCGSAFlAwQCAqEaMBgGCSqG
SIb3DQEBCDALBglghkgBZQMEAgKiAwIBMAOCAQEAfNRHsfRVUPI24OcV7k88wiyA
DV3n6Z0NLSXjHgcstFyRy8G5DFNLmopIcKfkpubLdy8jZgZrFW14w/8QTV8LRZJR
sQFcXZzdKF1Wxoq4hBSV4/l93TmXArcfrcBQmzXjdbWYJMdmslgHIjE8V8qpYCv/
Sx3hXxyUAxGw4HJDjmJQYjMiVW0n6gFzVzhpFykV7UBjkiukFHslG59+nr/G3BNO
pTnlPKF66PSwOE0JoKvvPrmuPQb90YwyZICx3GmwdUZ/GGBBfC9MW1k/5MMZuN1i
8YiJZl8gmmHT5eYtGbxUvLP9YEyXJaGR8J91gg69uEngu5UD8qFBOkueVvWVNQ==
-----END CERTIFICATE-----
)";
inline constexpr char sha1_authority[] = R"(-----BEGIN CERTIFICATE-----
MIIBgDCCASegAwIBAgICENcwCQYHKoZIzj0EATAYMRYwFAYDVQQDDA12dHIgdGVz
dCByb290MB4XDTI1MDEwMTAwMDAwMFoXDTMwMDEwMTAwMDAwMFowFzEVMBMGA1UE
AwwMdnRyIHRlc3QgaWNhMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE9yjFfkcR
Xy4gzA3L+WgKGprCkwn8KJKK9+oBzTa0t7kU43hIw6auupCF4xQmIGcdqaJG5Bv2
7z2mpMYS5vScKaNjMGEwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAQYw
HQYDVR0OBBYEFPxLfc9yJUax4yz9bRhu5c9JVMM/MB8GA1UdIwQYMBaAFLs28x/b
0V7gWj9K7Mv/AEcVukN4MAkGByqGSM49BAEDSAAwRQIgHgIl0pwsMbPp0lWPcMcM
1ciU4raHEOyS9HW3Zxe4a58CIQD0THWCHrXQNE4jTANqEC99f1AYfTU3GwN05J5a
kBiAAA==
-----END CERTIFICATE-----
)";

inline constexpr hashed some_hashed[] = {
    {"SHA-256", strange_root, "fbb1d8e920b284754ac84f51c785b658",
     "9820edfaf634f9063cef8e9dc1c11f8c98851a62b128c6ddf5761a013558fde1"},
    {"SHA-384", p384_root, "821d64e36f803fce7dc8ddb324f6758e",
     "89f0bc7840e186e03f6440326d9d9fead82c641f7ba5fa2f516716e964d202018f6a9f77fbac26120cfcdd87"
     "b8341d83"},
    {"RSASSA-PSS", pss_leaf, "21257643981f8a6ac6e8e2a9e6164045",
     "0fd86250d83aa98cf620b7756dc7086d2bb39cdf4d9b1f133811bb91fc407e4a058326957c63c1b0d968aca1"
     "d2d3adf4"},
    // Its key is that of the first, and x509 does not read it: what it cannot read can still be
    // named.
    {"SHA-1", sha1_authority, "fbb1d8e920b284754ac84f51c785b658",
     "0c167ab8d461bb679c0a67fafb54ee13eefdbb0f"},
    {"Ed25519", good_root, "219df75ce6a29aea1105840cb1ce2876", ""},
};
