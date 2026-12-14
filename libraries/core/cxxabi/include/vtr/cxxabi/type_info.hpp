// The type-info classes the in-tree runtime defines in the no-OS images (Itanium C++ ABI,
// 2.9.5, "RTTI Layout"), as far as catch matching needs them for class types: a class
// with no base (`__class_type_info`) and one with a single public, non-virtual base at
// offset 0 (`__si_class_type_info`). The compiler emits each class's type-info object
// with the vtable of one of these and the layout below (the vtable pointer and name of
// `std::type_info`, then the base's type-info); the runtime defines the vtables
// (src/type_info.cpp) and `std::type_info`'s virtual members.
//
// Matching follows the protocol libstdc++'s <typeinfo> declares: a catch clause's
// type-info's `__do_catch(thrown, &object, outer)` takes the exception when the types
// are equal, or when the thrown class's `__do_upcast` reaches the clause's class through
// its bases (the object pointer does not move: a single base sits at offset 0).
//
// Not here (13j's E4b): `__vmi_class_type_info` (multiple and virtual bases), the
// fundamental, pointer, pointer-to-member, function, enum and array type-infos and
// their objects (`typeid(int)`), `__dynamic_cast`, `__cxa_bad_cast` and
// `__cxa_bad_typeid`. Code that throws such a type, catches by pointer or uses
// `dynamic_cast` refers to a symbol nothing defines, and the image does not link.
#pragma once

#include <typeinfo>

#if !__STDC_HOSTED__
namespace __cxxabiv1 { // NOLINT(readability-identifier-naming): the ABI's names

// A class with no base.
class __class_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __class_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__class_type_info() override;
  __class_type_info(const __class_type_info&) = delete;
  __class_type_info& operator=(const __class_type_info&) = delete;

  // Equal types, or the thrown class derives from this one.
  bool __do_catch(const std::type_info* thrown, void** object, unsigned outer) const override;
  // Whether this class is `target` (the root of an upcast).
  bool __do_upcast(const __class_type_info* target, void** object) const override;
};

// A class with one public, non-virtual base at offset 0.
class __si_class_type_info : public __class_type_info { // NOLINT(readability-identifier-naming)
public:
  __si_class_type_info(const char* name, const __class_type_info* base) noexcept
      : __class_type_info(name), __base_type(base) {}
  ~__si_class_type_info() override;
  __si_class_type_info(const __si_class_type_info&) = delete;
  __si_class_type_info& operator=(const __si_class_type_info&) = delete;

  // This class, or its base's answer.
  bool __do_upcast(const __class_type_info* target, void** object) const override;

  const __class_type_info* __base_type; // NOLINT: the ABI's layout and name
};

} // namespace __cxxabiv1
#endif
