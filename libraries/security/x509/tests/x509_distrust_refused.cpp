// What must not compile, one per VTR_CASE (CMakeLists.txt): a trusted_view of somebody's own
// list that knows whom its system distrusts and does not hand that over. Case 0 has the lists
// that may be given, and compiles.
#include <span>
#include <vtr/x509/system_trust.hpp>

using namespace vtr::x509;

struct plain {
  std::span<const certificate> certificates() const { return {}; }
};
struct whole : plain {
  const system_trust* system() const { return nullptr; }
  bool distrusts(const certificate&) const { return true; }
  trusted_view trusted() const { return {certificates(), {}, system()}; }
};
struct with_system : plain {
  const system_trust* system() { return nullptr; } // not const, and lost all the same
};
struct with_distrusts : plain {
  bool distrusts(const certificate&) const { return true; }
};

trusted_view use() {
#if VTR_CASE == 0
  (void)trusted_view(plain{});
  return trusted_view(whole{});
#elif VTR_CASE == 1
  return trusted_view(with_system{});
#elif VTR_CASE == 2
  return trusted_view(with_distrusts{});
#endif
}
