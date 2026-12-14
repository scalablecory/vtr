// The catch cases of the RTTI table (rtti_cases.hpp): handler matching ([except.handle]/3)
// by class through each hierarchy of rtti_hierarchies.hpp, by fundamental and enumeration
// type, and by pointer, with the qualification, function pointer, `void*` and
// `std::nullptr_t` conversions. Each case returns 1000 times the number of the handler
// that caught (counted from 1; the last is always `catch (...)`) plus what the handler
// saw: the tag it read through its base (so a wrong adjustment shows), or for a pointer
// the `which` of rtti_cast_cases.hpp. Include it only in a translation unit compiled with
// exceptions and RTTI.
#pragma once

#include <cstddef>

#include <vtr/cxxabi/testing/rtti_cast_cases.hpp>

// The compiler warns of a handler after one for its base; here the base's is ambiguous
// or the conversion is the one under test, so the later handler is reachable.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wexceptions"

namespace vtr::cxxabi::testing::rtti {

// Throws its argument from a frame the compiler cannot see into, so every handler is
// matched at run time.
template <typename T> [[gnu::noinline]] void throw_value(T value) {
  throw *opaque(&value);
}

// ---- by class

inline int catch_s2_as_s0() {
  try {
    throw_value(S2{});
  } catch (const S0& e) {
    return 1000 + e.tag_s0;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_lr_as_r() {
  try {
    throw_value(LR{});
  } catch (const L& e) {
    return 1000 + e.tag_l;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_lr_as_second_base() {
  try {
    throw_value(LR{});
  } catch (const S0&) {
    return 1000;
  } catch (const R& e) {
    return 2000 + e.tag_r;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_zz_as_ambiguous_z() {
  try {
    throw_value(ZZ{});
  } catch (const Z&) {
    return 1000;
  } catch (const Z2& e) {
    return 2000 + e.tag_z2;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_vv_as_virtual_v() {
  try {
    throw_value(VV{});
  } catch (const V& e) {
    return 1000 + e.tag_v;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_ww_as_twice_w() {
  try {
    throw_value(WW{});
  } catch (const W&) {
    return 1000;
  } catch (const W3& e) {
    return 2000 + e.tag_w3;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_private_base() {
  try {
    throw_value(PrivateP{});
  } catch (const P&) {
    return 1000;
  } catch (const Q& e) {
    return 2000 + e.tag_q;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_protected_base() {
  try {
    throw_value(ProtectedP{});
  } catch (const P&) {
    return 1000;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_gg_as_public_and_private_p() {
  try {
    throw_value(GG{});
  } catch (const P& e) {
    return 1000 + e.tag_p;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_kk_as_twice_k() {
  try {
    throw_value(KK{});
  } catch (const K&) {
    return 1000;
  } catch (const V& e) {
    return 2000 + e.tag_v;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_d3_as_deep_d0() {
  try {
    throw_value(D3{});
  } catch (const D0& e) {
    return 1000 + e.tag_d0;
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_n12_as_twice_n0() {
  try {
    throw_value(N12{});
  } catch (const N0&) {
    return 1000;
  } catch (const N2& e) {
    return 2000 + e.tag_n2;
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_nv_as_virtual_n0() {
  try {
    throw_value(NV{});
  } catch (const N0& e) {
    return 1000 + e.tag_n0;
  } catch (...) {
    return 2000;
  }
  return 0;
}

// ---- by fundamental and enumeration type

inline int catch_int_not_as_long() {
  try {
    throw_value(7);
  } catch (long) {
    return 1000;
  } catch (unsigned) {
    return 2000;
  } catch (const int& e) {
    return 3000 + e;
  } catch (...) {
    return 4000;
  }
  return 0;
}
inline int catch_enum_not_as_int() {
  try {
    throw_value(colour::green);
  } catch (int) {
    return 1000;
  } catch (colour e) {
    return 2000 + static_cast<int>(e);
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_double_not_as_float() {
  try {
    throw_value(2.5);
  } catch (float) {
    return 1000;
  } catch (double e) {
    return 2000 + static_cast<int>(e * 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}

// ---- by pointer to class

inline int catch_s2_pointer_as_s0_pointer() {
  S2 object;
  try {
    throw_value(&object);
  } catch (const S0* e) {
    return 1000 + which(e, {static_cast<S0*>(&object)});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_lr_pointer_as_r_pointer() {
  LR object;
  try {
    throw_value(&object);
  } catch (R* e) {
    return 1000 + which(e, {static_cast<R*>(&object)});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_vv_pointer_as_v_pointer() {
  VV object;
  try {
    throw_value(&object);
  } catch (V* e) {
    return 1000 + which(e, {static_cast<V*>(&object)});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_null_vv_pointer_as_v_pointer() {
  try {
    throw_value(static_cast<VV*>(nullptr));
  } catch (V* e) {
    return 1000 + which(e, {});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_zz_pointer_as_ambiguous_z_pointer() {
  ZZ object;
  try {
    throw_value(&object);
  } catch (Z*) {
    return 1000;
  } catch (void* e) {
    return 2000 + which(e, {&object});
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_private_pointer_as_private_base() {
  PrivateP object;
  try {
    throw_value(&object);
  } catch (P*) {
    return 1000;
  } catch (Q* e) {
    return 2000 + which(e, {static_cast<Q*>(&object)});
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_gg_pointer_as_p_pointer() {
  GG object;
  try {
    throw_value(&object);
  } catch (P* e) {
    return 1000 + which(e, {static_cast<P*>(static_cast<G1*>(&object))});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_derived_pointer_pointer_not_as_base() {
  S2 object;
  S2* inner = &object;
  try {
    throw_value(&inner);
  } catch (S0**) {
    return 1000;
  } catch (S0* const*) {
    return 2000;
  } catch (S2* const* e) {
    return 3000 + which(*e, {&object});
  } catch (...) {
    return 4000;
  }
  return 0;
}
inline int catch_pointer_by_reference() {
  int value = 5;
  try {
    throw_value(&value);
  } catch (int*& e) {
    return 1000 + which(e, {&value});
  } catch (...) {
    return 2000;
  }
  return 0;
}

} // namespace vtr::cxxabi::testing::rtti

#pragma GCC diagnostic pop
