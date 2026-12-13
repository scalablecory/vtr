// Compiled with -fsyntax-only by m1_tls_credentials_refused_<case>:
//   0  a test build with the test credentials: compiles;
//   1  a shipped build with them: must not (credentials_check.hpp's static_assert; M4R-7);
//   2  a shipped build with throwaway credentials it did not ask for: must not (M4RR-4);
//   3  the same, asked for with VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS: compiles.
#if VTR_CASE == 0
#define VTR_WEB_APP_TLS_TEST
#endif
#if VTR_CASE <= 1
#include "../test_credentials.hpp"
#else
#if VTR_CASE == 3
#define VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS
#endif
// As `web_app_credentials.py --throwaway` writes them (the bytes do not matter here).
#include <cstdint>
#include <span>
#define VTR_WEB_APP_TLS_CREDENTIALS_ARE_THROWAWAY 1
namespace web_app::credentials {
inline constexpr bool test_only = false;
inline constexpr std::uint8_t leaf[] = {0x30};
inline constexpr std::uint8_t intermediate[] = {0x30};
inline constexpr std::span<const std::uint8_t> chain[] = {leaf, intermediate};
inline constexpr std::uint8_t key[32] = {1};
} // namespace web_app::credentials
#endif

#include "../credentials_check.hpp"

int main() { return web_app::compiled_chain().size() == 2 ? 0 : 1; }
