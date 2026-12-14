// The `dynamic_cast` and `typeid` cases of the RTTI table (rtti_cases.hpp) over the
// hierarchies of rtti_hierarchies.hpp. Each case returns a small number that names its
// outcome without addresses, so one answer holds on every architecture: for a cast, 0
// when the result is null, i + 1 when it is the i-th of the subobjects the case lists,
// 99 when it is none of them. Include it only in a translation unit compiled with
// exceptions and RTTI.
#pragma once

#include <initializer_list>
#include <typeinfo>

#include <vtr/cxxabi/testing/rtti_hierarchies.hpp>

namespace vtr::cxxabi::testing::rtti {

// `pointer`, through a volatile, so the compiler cannot fold a cast of it.
template <typename T>
T* opaque(T* pointer) noexcept {
  T* volatile kept = pointer;
  return kept;
}

// 0 when `got` is null, i + 1 when it is the i-th of `candidates`, 99 otherwise.
inline int which(const void* got, std::initializer_list<const void*> candidates) noexcept {
  if (got == nullptr) {
    return 0;
  }
  int index = 1;
  for (const void* candidate : candidates) {
    if (got == candidate) {
      return index;
    }
    ++index;
  }
  return 99;
}

inline C0::C0() {
  // Inside C0's constructor the object is a C0: no cast reaches C1 or CC.
  seen_in_c0 =
      which(dynamic_cast<C1*>(opaque(this)), {}) * 10 + which(dynamic_cast<CC*>(opaque(this)), {});
}
inline C1::C1() {
  // Inside C1's constructor the object is a C1: the cast reaches C1, not CC.
  C0* base = opaque(static_cast<C0*>(this));
  seen_in_c1 = which(dynamic_cast<C1*>(base), {this}) * 10 + which(dynamic_cast<CC*>(base), {});
}

// ---- a single chain

inline int cast_s0_to_s2_of_s2() {
  S2 object;
  return which(dynamic_cast<S2*>(opaque<S0>(&object)), {&object});
}
inline int cast_s0_to_s2_of_s1() {
  S1 object;
  return which(dynamic_cast<S2*>(opaque<S0>(&object)), {&object});
}
inline int cast_s0_to_s1_of_s2() {
  S2 object;
  return which(dynamic_cast<S1*>(opaque<S0>(&object)), {static_cast<S1*>(&object)});
}
inline int cast_s0_to_l_of_s2() {
  S2 object;
  return which(dynamic_cast<L*>(opaque<S0>(&object)), {});
}

// ---- two bases

inline int cast_l_to_r_of_lr() {
  LR object;
  return which(dynamic_cast<R*>(opaque<L>(&object)), {static_cast<R*>(&object)});
}
inline int cast_r_to_l_of_lr() {
  LR object;
  return which(dynamic_cast<L*>(opaque<R>(&object)), {static_cast<L*>(&object)});
}
inline int cast_r_to_lr_of_lr() {
  LR object;
  return which(dynamic_cast<LR*>(opaque<R>(&object)), {&object});
}
inline int cast_l_to_r_of_l() {
  L object;
  return which(dynamic_cast<R*>(opaque(&object)), {});
}

// ---- a repeated base: ZZ's two Z

inline int cast_z1z_to_zz() {
  ZZ object;
  Z* base = static_cast<Z1*>(&object);
  return which(dynamic_cast<ZZ*>(opaque(base)), {&object});
}
inline int cast_z2z_to_z1() {
  ZZ object;
  Z* base = static_cast<Z2*>(&object);
  return which(dynamic_cast<Z1*>(opaque(base)),
               {static_cast<Z1*>(&object), static_cast<Z2*>(&object)});
}
inline int cast_z1z_to_z1() {
  ZZ object;
  Z* base = static_cast<Z1*>(&object);
  return which(dynamic_cast<Z1*>(opaque(base)), {static_cast<Z1*>(&object)});
}
inline int cast_z0_to_its_own_z() {
  // Z is ambiguous in ZZ, but only one Z derives from this Z0: the downcast reaches it.
  ZZ object;
  Z* own = static_cast<Z1*>(&object);
  Z0* base = own;
  return which(dynamic_cast<Z*>(opaque(base)), {own, static_cast<Z*>(static_cast<Z2*>(&object))});
}
inline int cast_z2_to_z1() {
  ZZ object;
  return which(dynamic_cast<Z1*>(opaque<Z2>(&object)), {static_cast<Z1*>(&object)});
}

// ---- a virtual diamond

inline int cast_v_to_vv() {
  VV object;
  return which(dynamic_cast<VV*>(opaque<V>(&object)), {&object});
}
inline int cast_v_to_v2() {
  VV object;
  return which(dynamic_cast<V2*>(opaque<V>(&object)), {static_cast<V2*>(&object)});
}
inline int cast_v1_to_v2() {
  VV object;
  return which(dynamic_cast<V2*>(opaque<V1>(&object)), {static_cast<V2*>(&object)});
}
inline int cast_v_to_v1_of_v2() {
  V2 object;
  return which(dynamic_cast<V1*>(opaque<V>(&object)), {});
}

// ---- W both a non-virtual and a virtual base

inline int cast_virtual_w_to_ww() {
  WW object;
  W* base = static_cast<W2*>(&object);
  return which(dynamic_cast<WW*>(opaque(base)), {&object});
}
inline int cast_plain_w_to_ww() {
  WW object;
  W* base = static_cast<W1*>(&object);
  return which(dynamic_cast<WW*>(opaque(base)), {&object});
}
inline int cast_virtual_w_to_w1() {
  WW object;
  W* base = static_cast<W2*>(&object);
  return which(dynamic_cast<W1*>(opaque(base)), {static_cast<W1*>(&object)});
}
inline int cast_virtual_w_to_w3() {
  WW object;
  W* base = static_cast<W2*>(&object);
  return which(dynamic_cast<W3*>(opaque(base)), {static_cast<W3*>(&object)});
}
inline int cast_plain_w_to_w2() {
  WW object;
  W* base = static_cast<W1*>(&object);
  return which(dynamic_cast<W2*>(opaque(base)), {static_cast<W2*>(&object)});
}

// ---- private and protected bases

inline int cast_private_p_to_derived() {
  PrivateP object;
  return which(dynamic_cast<PrivateP*>(opaque(object.as_p())), {&object});
}
inline int cast_private_p_to_q() {
  PrivateP object;
  return which(dynamic_cast<Q*>(opaque(object.as_p())), {static_cast<Q*>(&object)});
}
inline int cast_q_to_private_p() {
  PrivateP object;
  return which(dynamic_cast<P*>(opaque<Q>(&object)), {object.as_p()});
}
inline int cast_q_to_private_derived() {
  PrivateP object;
  return which(dynamic_cast<PrivateP*>(opaque<Q>(&object)), {&object});
}
inline int cast_protected_p_to_derived() {
  ProtectedP object;
  return which(dynamic_cast<ProtectedP*>(opaque(object.as_p())), {&object});
}
inline int cast_q_to_protected_p() {
  ProtectedP object;
  return which(dynamic_cast<P*>(opaque<Q>(&object)), {object.as_p()});
}

// ---- P reached publicly and privately

inline int cast_shared_p_to_gg() {
  GG object;
  return which(dynamic_cast<GG*>(opaque(object.as_p())), {&object});
}
inline int cast_shared_p_to_g1() {
  GG object;
  return which(dynamic_cast<G1*>(opaque(object.as_p())), {static_cast<G1*>(&object)});
}
inline int cast_shared_p_to_g2() {
  GG object;
  return which(dynamic_cast<G2*>(opaque(object.as_p())), {static_cast<G2*>(&object)});
}
inline int cast_g1_to_g2() {
  GG object;
  return which(dynamic_cast<G2*>(opaque<G1>(&object)), {static_cast<G2*>(&object)});
}
inline int cast_private_p_to_g2_of_g2() {
  G2 object;
  return which(dynamic_cast<G2*>(opaque(object.as_p())), {&object});
}

// ---- two K sharing one V

inline int cast_v_to_k_of_kk() {
  KK object;
  return which(dynamic_cast<K*>(opaque<V>(&object)), {static_cast<K*>(static_cast<K1*>(&object)),
                                                      static_cast<K*>(static_cast<K2*>(&object))});
}
inline int cast_v_to_k2_of_kk() {
  KK object;
  return which(dynamic_cast<K2*>(opaque<V>(&object)), {static_cast<K2*>(&object)});
}
inline int cast_v_to_kk() {
  KK object;
  return which(dynamic_cast<KK*>(opaque<V>(&object)), {&object});
}
inline int cast_k1k_to_k2() {
  KK object;
  K* base = static_cast<K1*>(&object);
  return which(dynamic_cast<K2*>(opaque(base)), {static_cast<K2*>(&object)});
}
inline int cast_k1k_to_kk() {
  KK object;
  K* base = static_cast<K1*>(&object);
  return which(dynamic_cast<KK*>(opaque(base)), {&object});
}

// ---- a deep mixed chain

inline int cast_d0_to_d3() {
  D3 object;
  return which(dynamic_cast<D3*>(opaque<D0>(&object)), {&object});
}
inline int cast_d0_to_l_of_d3() {
  D3 object;
  return which(dynamic_cast<L*>(opaque<D0>(&object)), {static_cast<L*>(&object)});
}
inline int cast_l_to_d1_of_d3() {
  D3 object;
  return which(dynamic_cast<D1*>(opaque<L>(&object)), {static_cast<D1*>(&object)});
}
inline int cast_d0_to_d2_of_d2() {
  D2 object;
  return which(dynamic_cast<D2*>(opaque<D0>(&object)), {&object});
}

// ---- references, construction and typeid

inline int cast_reference_fails() {
  S1 object;
  try {
    (void)dynamic_cast<S2&>(*opaque<S0>(&object));
  } catch (const std::bad_cast& e) {
    return e.what()[0] != '\0' ? 1 : 2;
  }
  return 0;
}
inline int cast_reference_succeeds() {
  LR object;
  try {
    return which(&dynamic_cast<R&>(*opaque<L>(&object)), {static_cast<R*>(&object)});
  } catch (const std::bad_cast&) {
    return 98;
  }
}
inline int cast_in_constructors() {
  CC object;
  return object.seen_in_c0 * 100 + object.seen_in_c1;
}
inline int typeid_of_null_object() {
  const S0* null_object = opaque<S0>(nullptr);
  try {
    return typeid(*null_object) == typeid(S0) ? 2 : 3;
  } catch (const std::bad_typeid&) {
    return 1;
  }
}
inline int typeid_dynamic_and_static() {
  VV object;
  const V* base = opaque<V>(&object);
  return (typeid(*base) == typeid(VV) ? 1 : 0) + (typeid(*base) != typeid(V) ? 2 : 0) +
         (typeid(base) == typeid(const V*) ? 4 : 0) + (typeid(int) != typeid(long) ? 8 : 0) +
         (typeid(int*) == typeid(int*) ? 16 : 0) + (typeid(const int*) != typeid(int*) ? 32 : 0) +
         (typeid(colour) != typeid(int) ? 64 : 0) + (typeid(VV).before(typeid(VV)) ? 128 : 0);
}
inline int typeid_fundamentals_named() {
  // Each fundamental type-info the runtime defines, by its first mangled letter.
  const char* names[] = {typeid(void).name(),
                         typeid(bool).name(),
                         typeid(char).name(),
                         typeid(signed char).name(),
                         typeid(unsigned char).name(),
                         typeid(short).name(),
                         typeid(unsigned short).name(),
                         typeid(int).name(),
                         typeid(unsigned).name(),
                         typeid(long).name(),
                         typeid(unsigned long).name(),
                         typeid(long long).name(),
                         typeid(unsigned long long).name(),
                         typeid(float).name(),
                         typeid(double).name(),
                         typeid(long double).name(),
                         typeid(wchar_t).name(),
                         typeid(char8_t).name(),
                         typeid(char16_t).name(),
                         typeid(char32_t).name(),
                         typeid(decltype(nullptr)).name(),
                         typeid(const char*).name(),
                         typeid(void*).name(),
                         typeid(const void*).name()};
  int sum = 0;
  for (const char* name : names) {
    sum = sum * 3 % 100003 + static_cast<unsigned char>(name[0]) +
          static_cast<unsigned char>(name[1]);
  }
  return sum;
}

} // namespace vtr::cxxabi::testing::rtti
