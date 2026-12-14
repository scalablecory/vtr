// The RTTI case table: `dynamic_cast`, `typeid` and catch matching over the hierarchies
// of rtti_hierarchies.hpp, each case a function returning a number that names its
// outcome on any architecture (rtti_cast_cases.hpp, rtti_catch_cases.hpp, and the
// qualification cases here). `rtti_expected` (rtti_expected.hpp) holds the answers the
// hosted ABI (libstdc++'s libsupc++) gives: cxxabi_rtti_test checks it against the host
// and prints the rows anew when they differ; the no-OS images check the in-tree runtime
// against it (tests/freestanding/unwind_frames.cpp), but for the cases listed in
// `rtti_divergences`, where libsupc++ departs from the standard and the runtime does not.
// Include it only in a translation unit compiled with exceptions and RTTI.
#pragma once

#include <cstddef>

#include <vtr/cxxabi/testing/rtti_catch_cases.hpp>

namespace vtr::cxxabi::testing::rtti {

// ---- qualification, void*, nullptr_t, function and member pointers

// GCC warns that `void*` catches a function pointer, which no conversion allows: the
// handler after it is reachable, and the case shows it.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wexceptions"

inline int catch_int_pointer_qualified() {
  int value = 1;
  try {
    throw_value(&value);
  } catch (long*) {
    return 1000;
  } catch (const volatile int* e) {
    return 2000 + which(const_cast<int*>(e), {&value});
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_int_pointer_as_void_pointer() {
  int value = 1;
  try {
    throw_value(&value);
  } catch (const void* e) {
    return 1000 + which(e, {&value});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_const_pointer_not_unqualified() {
  const int value = 1;
  try {
    throw_value(&value);
  } catch (int*) {
    return 1000;
  } catch (void*) {
    return 2000;
  } catch (const void* e) {
    return 3000 + which(e, {&value});
  } catch (...) {
    return 4000;
  }
  return 0;
}
inline int catch_pointer_pointer_qualification() {
  int value = 1;
  int* inner = &value;
  try {
    throw_value(&inner);
  } catch (const int**) {
    return 1000;
  } catch (void**) {
    return 2000;
  } catch (const int* const* e) {
    return 3000 + which(*e, {&value});
  } catch (...) {
    return 4000;
  }
  return 0;
}
inline int catch_pointer_pointer_as_void_pointer() {
  int value = 1;
  int* inner = &value;
  try {
    throw_value(&inner);
  } catch (void* e) {
    return 1000 + which(e, {&inner});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_three_levels_qualification() {
  int*** three = nullptr;
  try {
    throw_value(three);
  } catch (int* const**) {
    return 1000;
  } catch (const int* const* const* e) {
    return 2000 + which(e, {});
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_string_literal() {
  try {
    throw_value("text");
  } catch (char*) {
    return 1000;
  } catch (const char* e) {
    return 2000 + e[0];
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_nullptr_as_pointer() {
  try {
    throw_value(nullptr);
  } catch (S0* e) {
    return 1000 + which(e, {});
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_nullptr_as_data_member() {
  try {
    throw_value(nullptr);
  } catch (int S0::* e) {
    return 1000 + (e == nullptr ? 1 : 2);
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_nullptr_as_member_function() {
  try {
    throw_value(nullptr);
  } catch (void (S0::*e)()) {
    return 1000 + (e == nullptr ? 1 : 2);
  } catch (...) {
    return 2000;
  }
  return 0;
}
inline int catch_nullptr_as_nullptr() {
  try {
    throw_value(nullptr);
  } catch (int) {
    return 1000;
  } catch (decltype(nullptr)) {
    return 2000;
  } catch (...) {
    return 3000;
  }
  return 0;
}

inline void plain_function() {}
inline void noexcept_function() noexcept {}

inline int catch_noexcept_function_as_plain() {
  try {
    throw_value(&noexcept_function);
  } catch (void*) {
    return 1000;
  } catch (void (*e)()) {
    return 2000 + (e == &noexcept_function ? 1 : 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_plain_function_not_as_noexcept() {
  try {
    throw_value(&plain_function);
  } catch (void (*)() noexcept) {
    return 1000;
  } catch (void (*e)()) {
    return 2000 + (e == &plain_function ? 1 : 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_data_member_qualified() {
  try {
    throw_value(&S0::tag_s0);
  } catch (int S1::*) {
    return 1000;
  } catch (const int S0::* e) {
    return 2000 + (e == &S0::tag_s0 ? 1 : 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}
inline int catch_data_member_not_as_other_type() {
  try {
    throw_value(&S1::tag_s1);
  } catch (long S1::*) {
    return 1000;
  } catch (int S0::*) {
    return 2000;
  } catch (...) {
    return 3000;
  }
  return 0;
}

inline int catch_data_member_not_as_pointer() {
  try {
    throw_value(&S0::tag_s0);
  } catch (const int*) {
    return 1000;
  } catch (int S0::* e) {
    return 2000 + (e == &S0::tag_s0 ? 1 : 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}

inline int catch_noexcept_below_the_first_level() {
  void (*inner)() noexcept = &noexcept_function;
  try {
    throw_value(&inner);
  } catch (void (**)()) {
    return 1000;
  } catch (void (*const*)()) {
    return 2000;
  } catch (void (*const* e)() noexcept) {
    return 3000 + (*e == &noexcept_function ? 1 : 2);
  } catch (...) {
    return 4000;
  }
  return 0;
}

// A class holding a class member, for a pointer to a member of class type.
struct holder {
  S2 member;
};

inline int catch_class_member_not_as_base_member() {
  try {
    throw_value(&holder::member);
  } catch (S0 holder::*) {
    return 1000;
  } catch (S2 holder::* e) {
    return 2000 + (e == &holder::member ? 1 : 2);
  } catch (...) {
    return 3000;
  }
  return 0;
}

#pragma GCC diagnostic pop

// One case: a name and the function computing its outcome.
struct rtti_case {
  const char* name;
  int (*run)();
};

#define VTR_RTTI_CASE(name)                                                                        \
  rtti_case { #name, &name } // NOLINT: the name and the function

inline constexpr rtti_case rtti_cases[] = {
    VTR_RTTI_CASE(cast_s0_to_s2_of_s2),
    VTR_RTTI_CASE(cast_s0_to_s2_of_s1),
    VTR_RTTI_CASE(cast_s0_to_s1_of_s2),
    VTR_RTTI_CASE(cast_s0_to_l_of_s2),
    VTR_RTTI_CASE(cast_l_to_r_of_lr),
    VTR_RTTI_CASE(cast_r_to_l_of_lr),
    VTR_RTTI_CASE(cast_r_to_lr_of_lr),
    VTR_RTTI_CASE(cast_l_to_r_of_l),
    VTR_RTTI_CASE(cast_z1z_to_zz),
    VTR_RTTI_CASE(cast_z2z_to_z1),
    VTR_RTTI_CASE(cast_z1z_to_z1),
    VTR_RTTI_CASE(cast_z2_to_z1),
    VTR_RTTI_CASE(cast_v_to_vv),
    VTR_RTTI_CASE(cast_v_to_v2),
    VTR_RTTI_CASE(cast_v1_to_v2),
    VTR_RTTI_CASE(cast_v_to_v1_of_v2),
    VTR_RTTI_CASE(cast_virtual_w_to_ww),
    VTR_RTTI_CASE(cast_plain_w_to_ww),
    VTR_RTTI_CASE(cast_virtual_w_to_w1),
    VTR_RTTI_CASE(cast_virtual_w_to_w3),
    VTR_RTTI_CASE(cast_plain_w_to_w2),
    VTR_RTTI_CASE(cast_private_p_to_derived),
    VTR_RTTI_CASE(cast_private_p_to_q),
    VTR_RTTI_CASE(cast_q_to_private_p),
    VTR_RTTI_CASE(cast_q_to_private_derived),
    VTR_RTTI_CASE(cast_protected_p_to_derived),
    VTR_RTTI_CASE(cast_q_to_protected_p),
    VTR_RTTI_CASE(cast_shared_p_to_gg),
    VTR_RTTI_CASE(cast_shared_p_to_g1),
    VTR_RTTI_CASE(cast_shared_p_to_g2),
    VTR_RTTI_CASE(cast_g1_to_g2),
    VTR_RTTI_CASE(cast_private_p_to_g2_of_g2),
    VTR_RTTI_CASE(cast_v_to_k_of_kk),
    VTR_RTTI_CASE(cast_v_to_k2_of_kk),
    VTR_RTTI_CASE(cast_v_to_kk),
    VTR_RTTI_CASE(cast_k1k_to_k2),
    VTR_RTTI_CASE(cast_k1k_to_kk),
    VTR_RTTI_CASE(cast_d0_to_d3),
    VTR_RTTI_CASE(cast_d0_to_l_of_d3),
    VTR_RTTI_CASE(cast_l_to_d1_of_d3),
    VTR_RTTI_CASE(cast_d0_to_d2_of_d2),
    VTR_RTTI_CASE(cast_reference_fails),
    VTR_RTTI_CASE(cast_reference_succeeds),
    VTR_RTTI_CASE(cast_in_constructors),
    VTR_RTTI_CASE(typeid_of_null_object),
    VTR_RTTI_CASE(typeid_dynamic_and_static),
    VTR_RTTI_CASE(typeid_fundamentals_named),
    VTR_RTTI_CASE(catch_s2_as_s0),
    VTR_RTTI_CASE(catch_lr_as_r),
    VTR_RTTI_CASE(catch_lr_as_second_base),
    VTR_RTTI_CASE(catch_zz_as_ambiguous_z),
    VTR_RTTI_CASE(catch_vv_as_virtual_v),
    VTR_RTTI_CASE(catch_ww_as_twice_w),
    VTR_RTTI_CASE(catch_private_base),
    VTR_RTTI_CASE(catch_protected_base),
    VTR_RTTI_CASE(catch_gg_as_public_and_private_p),
    VTR_RTTI_CASE(catch_kk_as_twice_k),
    VTR_RTTI_CASE(catch_d3_as_deep_d0),
    VTR_RTTI_CASE(catch_n12_as_twice_n0),
    VTR_RTTI_CASE(catch_nv_as_virtual_n0),
    VTR_RTTI_CASE(catch_int_not_as_long),
    VTR_RTTI_CASE(catch_enum_not_as_int),
    VTR_RTTI_CASE(catch_double_not_as_float),
    VTR_RTTI_CASE(catch_s2_pointer_as_s0_pointer),
    VTR_RTTI_CASE(catch_lr_pointer_as_r_pointer),
    VTR_RTTI_CASE(catch_vv_pointer_as_v_pointer),
    VTR_RTTI_CASE(catch_null_vv_pointer_as_v_pointer),
    VTR_RTTI_CASE(catch_zz_pointer_as_ambiguous_z_pointer),
    VTR_RTTI_CASE(catch_private_pointer_as_private_base),
    VTR_RTTI_CASE(catch_gg_pointer_as_p_pointer),
    VTR_RTTI_CASE(catch_derived_pointer_pointer_not_as_base),
    VTR_RTTI_CASE(catch_pointer_by_reference),
    VTR_RTTI_CASE(catch_int_pointer_qualified),
    VTR_RTTI_CASE(catch_int_pointer_as_void_pointer),
    VTR_RTTI_CASE(catch_const_pointer_not_unqualified),
    VTR_RTTI_CASE(catch_pointer_pointer_qualification),
    VTR_RTTI_CASE(catch_pointer_pointer_as_void_pointer),
    VTR_RTTI_CASE(catch_three_levels_qualification),
    VTR_RTTI_CASE(catch_string_literal),
    VTR_RTTI_CASE(catch_nullptr_as_pointer),
    VTR_RTTI_CASE(catch_nullptr_as_data_member),
    VTR_RTTI_CASE(catch_nullptr_as_member_function),
    VTR_RTTI_CASE(catch_nullptr_as_nullptr),
    VTR_RTTI_CASE(catch_noexcept_function_as_plain),
    VTR_RTTI_CASE(catch_plain_function_not_as_noexcept),
    VTR_RTTI_CASE(catch_data_member_qualified),
    VTR_RTTI_CASE(catch_data_member_not_as_other_type),
    VTR_RTTI_CASE(catch_data_member_not_as_pointer),
    VTR_RTTI_CASE(cast_z0_to_its_own_z),
    VTR_RTTI_CASE(catch_noexcept_below_the_first_level),
    VTR_RTTI_CASE(catch_class_member_not_as_base_member),
};

#undef VTR_RTTI_CASE

// Whether two case names are equal (no strcmp: the no-OS images have none).
constexpr bool same_name(const char* left, const char* right) noexcept {
  for (; *left != '\0' && *left == *right; ++left, ++right) {
  }
  return *left == *right;
}

// A case where the in-tree runtime follows the standard and libsupc++ does not: the
// answer the no-OS images expect in place of the hosted one, and why.
struct rtti_divergence {
  const char* name;
  int answer;
  const char* why;
};

inline constexpr rtti_divergence rtti_divergences[] = {
    {"catch_noexcept_below_the_first_level", 3001,
     "libsupc++ drops noexcept below the first pointer level when the levels above are "
     "const; [except.handle]/3.3 allows a function pointer conversion only of the thrown "
     "pointer itself, and GCC and Clang refuse the conversion in code"},
    {"catch_class_member_not_as_base_member", 2001,
     "libsupc++ converts S2 holder::* to S0 holder::* in a handler; no conversion between "
     "pointers to members of different types exists ([except.handle]/3, [conv.mem]), and "
     "GCC and Clang refuse it in code"},
};

// The answer the in-tree runtime must give for case `name` whose hosted answer is
// `hosted`: the divergence's, when one is listed.
constexpr int runtime_answer(const char* name, int hosted) noexcept {
  for (const rtti_divergence& divergence : rtti_divergences) {
    if (same_name(divergence.name, name)) {
      return divergence.answer;
    }
  }
  return hosted;
}

} // namespace vtr::cxxabi::testing::rtti
