// A host's fetcher choice (web_host::fetcher_of_set): a route that takes the host's
// web::fetcher6 without web::ipv6 in the set must not compile, nor one that takes
// web::fetcher with it, unless the two names are one type (the Linux host). Case 0 compiles
// (each pairing the hosts accept); each other case must fail with its static_assert's
// message (the CMake list in ../CMakeLists.txt).
#include <string_view>
#include <type_traits>
#include <vtr/web/router.hpp>
#include <vtr/web_host/application.hpp>

namespace {

namespace web = vtr::web;
namespace web_host = vtr::web_host;

// Stand-ins for a host's two fetcher types.
struct ipv4_fetcher {};
struct dual_fetcher {};

std::string_view takes_ipv4(ipv4_fetcher& /*net*/) { return "4"; }
std::string_view takes_dual(dual_fetcher& /*net*/) { return "6"; }
std::string_view takes_none() { return "-"; }

using ipv4_api = web::routes<web::get<"/", takes_ipv4>>;
using dual_api = web::routes<web::get<"/", takes_dual>>;
using plain_api = web::routes<web::get<"/", takes_none>>;

template <class Api, bool V6>
using chosen = typename web_host::fetcher_of_set<Api, ipv4_fetcher, dual_fetcher, V6>::type;

#if VTR_CASE == 0
static_assert(std::is_same_v<chosen<ipv4_api, false>, ipv4_fetcher>);
static_assert(std::is_same_v<chosen<dual_api, true>, dual_fetcher>);
static_assert(std::is_same_v<chosen<plain_api, true>, ipv4_fetcher>); // fetches nothing
static_assert(std::is_same_v<chosen<plain_api, false>, ipv4_fetcher>);
// One type for both names (Linux): either pairing.
static_assert(
    std::is_same_v<web_host::fetcher_of_set<ipv4_api, ipv4_fetcher, ipv4_fetcher, true>::type,
                   ipv4_fetcher>);
#elif VTR_CASE == 1
[[maybe_unused]] constexpr bool refused = std::is_same_v<chosen<dual_api, false>, dual_fetcher>;
#elif VTR_CASE == 2
[[maybe_unused]] constexpr bool refused = std::is_same_v<chosen<ipv4_api, true>, ipv4_fetcher>;
#endif

} // namespace
