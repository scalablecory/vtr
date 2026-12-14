// Catch matching of pointers and pointers to members (type_info.hpp's
// `__pbase_type_info` and its two classes): [except.handle]/3.3 and 3.4, the
// qualification conversions of [conv.qual] and the function pointer conversion of
// [conv.fctptr]. Compiled with RTTI, for `typeid(void)` and `typeid(std::nullptr_t)`.
#include <cstddef>
#include <typeinfo>

#include <vtr/cxxabi/detail/rtti.hpp>
#include <vtr/cxxabi/type_info.hpp>

namespace {

using __cxxabiv1::__pbase_type_info;
using vtr::cxxabi::rtti::same_kind;
using vtr::cxxabi::rtti::same_type;

constexpr unsigned qualifiers = __pbase_type_info::__const_mask |
                                __pbase_type_info::__volatile_mask |
                                __pbase_type_info::__restrict_mask;
constexpr unsigned function_qualifiers =
    __pbase_type_info::__transaction_safe_mask | __pbase_type_info::__noexcept_mask;

// What a null pointer to member is (Itanium C++ ABI 2.3): -1 for a data member, and a
// null function pointer with no adjustment for a member function. A handler for a pointer
// to member that catches `nullptr` reads its value from here.
const std::ptrdiff_t null_data_member = -1;
const std::ptrdiff_t null_member_function[2] = {0, 0};

} // namespace

namespace __cxxabiv1 {

__pbase_type_info::~__pbase_type_info() = default;
__pointer_type_info::~__pointer_type_info() = default;
__pointer_to_member_type_info::~__pointer_to_member_type_info() = default;
bool __pointer_type_info::__is_pointer_p() const { return true; }

bool __pbase_type_info::__do_catch(const std::type_info* thrown, void** object,
                                   unsigned outer) const {
  if (same_type(*this, *thrown)) {
    return true;
  }
  const unsigned levels = outer >> 1; // pointer levels above this one
  if (levels == 0 && same_type(*thrown, typeid(std::nullptr_t))) {
    if (__is_pointer_p()) {
      *object = nullptr; // a pointer handler receives the pointer's value
    } else {
      *object = const_cast<std::ptrdiff_t*>( // NOLINT: the ABI's void**
          __pointee->__is_function_p() ? null_member_function : &null_data_member);
    }
    return true;
  }
  if (!same_kind(*this, *thrown)) {
    return false;
  }
  const auto* other = static_cast<const __pbase_type_info*>(thrown);
  unsigned thrown_flags = other->__flags;
  // The function pointer conversion drops `noexcept` (and transaction safety) from the
  // pointee of the outermost pointer only.
  if (levels == 0) {
    thrown_flags &= __flags | ~function_qualifiers;
  }
  if (((thrown_flags ^ __flags) & function_qualifiers) != 0 ||
      (thrown_flags & ~__flags & qualifiers) != 0) {
    return false; // a function qualifier differs, or a qualifier would be dropped
  }
  if ((__flags & ~thrown_flags & qualifiers) != 0 && (outer & 1) == 0) {
    return false; // a qualifier added below a level that is not const
  }
  const unsigned all_const = (outer & 1) != 0 && (__flags & __const_mask) != 0 ? 1 : 0;
  return __pointer_catch(other, object, ((levels + 1) << 1) | all_const);
}

bool __pbase_type_info::__pointer_catch(const __pbase_type_info* thrown, void** object,
                                        unsigned outer) const {
  return __pointee->__do_catch(thrown->__pointee, object, outer);
}

// `T*` converts to `cv void*` at the first level, for any object type `T`.
bool __pointer_type_info::__pointer_catch(const __pbase_type_info* thrown, void** object,
                                          unsigned outer) const {
  if ((outer >> 1) == 1 && same_type(*__pointee, typeid(void))) {
    return !thrown->__pointee->__is_function_p();
  }
  return __pbase_type_info::__pointer_catch(thrown, object, outer);
}

// Members of one class only; the member's type converts by qualification alone, so no
// level of it is the first (no base-class or `void*` conversion).
bool __pointer_to_member_type_info::__pointer_catch(const __pbase_type_info* thrown, void** object,
                                                    unsigned outer) const {
  const auto* other = static_cast<const __pointer_to_member_type_info*>(thrown);
  if (!same_type(*__context, *other->__context)) {
    return false;
  }
  const unsigned levels = (outer >> 1) < 2 ? 2 : outer >> 1;
  return __pbase_type_info::__pointer_catch(thrown, object, (levels << 1) | (outer & 1));
}

} // namespace __cxxabiv1
