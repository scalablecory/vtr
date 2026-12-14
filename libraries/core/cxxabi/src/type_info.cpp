// std::type_info's virtual members, the type-info comparisons of detail/rtti.hpp, and the
// members of type_info.hpp's classes that do not walk a hierarchy or match a pointer
// (those are src/class_walk.cpp and src/pointer_type_info.cpp). Compiled with RTTI: the
// vtables these definitions emit carry their type-infos, and defining
// `__fundamental_type_info`'s key function (its destructor) makes the compiler emit the
// fundamental type-infos, `typeid(T)`, `typeid(T*)` and `typeid(const T*)` for each
// fundamental `T` (Itanium C++ ABI 2.9.4: the runtime defines them).
#include <cstring>
#include <typeinfo>

#include <vtr/cxxabi/detail/rtti.hpp>
#include <vtr/cxxabi/type_info.hpp>

namespace {

// The mangled name a type-info holds (Itanium C++ ABI 2.9.5: the vtable pointer, then the
// name), with its leading '*' when the compiler marked it as compared by address.
const char* raw_name(const std::type_info& type) noexcept {
  const char* name = nullptr;
  std::memcpy(&name, reinterpret_cast<const char*>(&type) + sizeof(void*), sizeof(name));
  return name;
}

// The vtable pointer a type-info object starts with.
const void* vtable_of(const std::type_info& type) noexcept {
  const void* vtable = nullptr;
  std::memcpy(&vtable, static_cast<const void*>(&type), sizeof(vtable));
  return vtable;
}

} // namespace

namespace vtr::cxxabi::rtti {

// Without strcmp: the platforms' runtimes do not define it.
bool same_type(const std::type_info& a, const std::type_info& b) noexcept {
  const char* x = raw_name(a);
  const char* y = raw_name(b);
  if (x == y) {
    return true;
  }
  if (*x == '*' || *y == '*') {
    return false;
  }
  for (; *x != '\0' && *x == *y; ++x, ++y) {
  }
  return *x == *y;
}

bool same_kind(const std::type_info& a, const std::type_info& b) noexcept {
  return vtable_of(a) == vtable_of(b);
}

} // namespace vtr::cxxabi::rtti

namespace std {

type_info::~type_info() = default;
bool type_info::__is_pointer_p() const { return false; }
bool type_info::__is_function_p() const { return false; }
// A type that is neither a class nor a pointer catches only itself.
bool type_info::__do_catch(const type_info* thrown, void** /*object*/, unsigned /*outer*/) const {
  return vtr::cxxabi::rtti::same_type(*this, *thrown);
}
bool type_info::__do_upcast(const __cxxabiv1::__class_type_info* /*target*/,
                            void** /*object*/) const {
  return false;
}

#if !__GXX_TYPEINFO_EQUALITY_INLINE
// The comparisons a toolchain that keeps them out of line calls (the Arm EHABI's GCC:
// <typeinfo>'s `operator==` tests the names' addresses inline, then calls `__equal`).
bool type_info::__equal(const type_info& other) const noexcept {
  return vtr::cxxabi::rtti::same_type(*this, other);
}
// The collation <typeinfo> defines inline elsewhere: by name, but by the names' addresses
// when both are compared by address ('*').
bool type_info::before(const type_info& other) const noexcept {
  const char* x = raw_name(*this);
  const char* y = raw_name(other);
  if (*x == '*' && *y == '*') {
    return x < y;
  }
  for (; *x != '\0' && *x == *y; ++x, ++y) {
  }
  return static_cast<unsigned char>(*x) < static_cast<unsigned char>(*y);
}
#endif

} // namespace std

namespace __cxxabiv1 {

__fundamental_type_info::~__fundamental_type_info() = default;
__array_type_info::~__array_type_info() = default;
__function_type_info::~__function_type_info() = default;
bool __function_type_info::__is_function_p() const { return true; }
__enum_type_info::~__enum_type_info() = default;

__class_type_info::~__class_type_info() = default;
unsigned __class_type_info::__direct_base_count() const noexcept { return 0; }
__base_class_type_info __class_type_info::__direct_base(unsigned /*index*/) const noexcept {
  return {.__base_type = nullptr, .__offset_flags = 0};
}

__si_class_type_info::~__si_class_type_info() = default;
unsigned __si_class_type_info::__direct_base_count() const noexcept { return 1; }
__base_class_type_info __si_class_type_info::__direct_base(unsigned /*index*/) const noexcept {
  return {.__base_type = __base_type, .__offset_flags = __base_class_type_info::__public_mask};
}

__vmi_class_type_info::~__vmi_class_type_info() = default;
unsigned __vmi_class_type_info::__direct_base_count() const noexcept { return __base_count; }
// The compiler emits `__base_count` entries from `__base_info` on.
__base_class_type_info __vmi_class_type_info::__direct_base(unsigned index) const noexcept {
  const __base_class_type_info* entries = __base_info;
  return entries[index];
}

} // namespace __cxxabiv1
