// Compiled with -fsyntax-only by m1_tls_credentials_refused_<case> (review M4R-7): case 0,
// a test build with the test credentials, compiles; case 1, a shipped build with them,
// must not (credentials_check.hpp's static_assert).
#if VTR_CASE == 0
#define VTR_WEB_APP_TLS_TEST
#endif
#include "../test_credentials.hpp"

#include "../credentials_check.hpp"

int main() { return web_app::compiled_chain().size() == 2 ? 0 : 1; }
