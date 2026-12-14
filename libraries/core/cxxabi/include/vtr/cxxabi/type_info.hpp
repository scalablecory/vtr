// The type-info classes the in-tree runtime defines in the no-OS images (Itanium C++ ABI,
// 2.9.5, "RTTI Layout"), `__dynamic_cast` and the two `__cxa_bad_*` entry points. The
// compiler emits each type's type-info object with the vtable of one of these classes and
// the layout below (the vtable pointer and name of `std::type_info`, then the class's
// own fields); the runtime defines the vtables, whose order of virtual members only this
// runtime reads (src/type_info.cpp, src/class_walk.cpp, src/pointer_type_info.cpp).
//
// Catch matching follows the protocol libstdc++'s <typeinfo> declares: a catch clause's
// type-info's `__do_catch(thrown, &object, outer)` takes the exception when the types are
// equal, when the thrown class has the clause's class as an unambiguous public base
// ([except.handle]/3.2, through `__do_upcast`), or when a thrown pointer converts to the
// clause's pointer type by a pointer, function pointer or qualification conversion
// (3.3), or `std::nullptr_t` to any pointer or pointer to member (3.4). `object` is the
// thrown object's address, or for a thrown pointer the pointer's value, and is adjusted
// to what the handler sees. `outer` carries what the outer pointer levels allow: bit 0,
// every level between the top and this one is const (so this one may add qualifiers,
// [conv.qual]); the rest, the number of pointer levels above this one (a derived-to-base
// conversion is a pointer conversion only at the first level, and `void*` only takes a
// pointer there). The personality passes 1.
//
// Class hierarchies are walked from the type-info data the compiler emitted (not
// untrusted input), bounded by `max_class_depth` levels and `max_class_visits` subobjects
// per walk; a deeper or larger hierarchy, a null base and a base count over
// `max_direct_bases` panic ("malformed type-info").
//
// The fundamental type-infos (`typeid(int)` and the rest, with their pointer and
// pointer-to-const forms) are the ones the ABI says the runtime defines: the compiler
// emits them with the key function of `__fundamental_type_info` (src/type_info.cpp).
#pragma once

#include <cstddef>
#include <typeinfo>

#if !__STDC_HOSTED__
namespace __cxxabiv1 { // NOLINT(readability-identifier-naming): the ABI's names

// The bounds of a class-hierarchy walk (see the header comment).
inline constexpr unsigned max_class_depth = 32;
inline constexpr unsigned max_class_visits = 4096;
inline constexpr unsigned max_direct_bases = 1024;

class __class_type_info; // NOLINT(readability-identifier-naming)

// One direct base of a class with multiple or virtual bases (2.9.5 item 6).
struct __base_class_type_info { // NOLINT(readability-identifier-naming)
  // `__offset_flags`: the flags in the low byte, the offset above `__offset_shift`; a
  // non-virtual base's offset from the derived class, or for a virtual base the offset in
  // the derived class's vtable of the word holding that base's offset.
  enum __offset_flags_masks : long { // NOLINT(readability-identifier-naming)
    __virtual_mask = 0x1,            // NOLINT(readability-identifier-naming)
    __public_mask = 0x2,             // NOLINT(readability-identifier-naming)
    __offset_shift = 8               // NOLINT(readability-identifier-naming)
  };
  const __class_type_info* __base_type; // NOLINT(readability-identifier-naming)
  long __offset_flags;                  // NOLINT(readability-identifier-naming)
};

// A fundamental type (`int`, `void`, `std::nullptr_t`, ...): equal types catch.
class __fundamental_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __fundamental_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__fundamental_type_info() override;
  __fundamental_type_info(const __fundamental_type_info&) = delete;
  __fundamental_type_info& operator=(const __fundamental_type_info&) = delete;
};

// An array type (`typeid` only: a thrown array decays to a pointer).
class __array_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __array_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__array_type_info() override;
  __array_type_info(const __array_type_info&) = delete;
  __array_type_info& operator=(const __array_type_info&) = delete;
};

// A function type (the pointee of a function pointer's type-info).
class __function_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __function_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__function_type_info() override;
  __function_type_info(const __function_type_info&) = delete;
  __function_type_info& operator=(const __function_type_info&) = delete;
  [[nodiscard]] bool __is_function_p() const override;
};

// An enumeration type: equal types catch.
class __enum_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __enum_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__enum_type_info() override;
  __enum_type_info(const __enum_type_info&) = delete;
  __enum_type_info& operator=(const __enum_type_info&) = delete;
};

// A class with no base; the root of the three class type-infos, whose direct bases the
// hierarchy walk reads through `__direct_base_count` and `__direct_base`.
class __class_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  explicit __class_type_info(const char* name) noexcept : std::type_info(name) {}
  ~__class_type_info() override;
  __class_type_info(const __class_type_info&) = delete;
  __class_type_info& operator=(const __class_type_info&) = delete;

  // Equal types, or (at most one pointer level down) the thrown class has this one as
  // an unambiguous public base.
  bool __do_catch(const std::type_info* thrown, void** object, unsigned outer) const override;
  // Whether `target` is an unambiguous public base of this class (or this class); if so,
  // `*object` (this class's object, or null for a null pointer) becomes that base's.
  bool __do_upcast(const __class_type_info* target, void** object) const override;
  // The direct bases, in declaration order.
  [[nodiscard]] virtual unsigned __direct_base_count() const noexcept;
  [[nodiscard]] virtual __base_class_type_info __direct_base(unsigned index) const noexcept;
};

// A class with one public, non-virtual base at offset 0.
class __si_class_type_info : public __class_type_info { // NOLINT(readability-identifier-naming)
public:
  __si_class_type_info(const char* name, const __class_type_info* base) noexcept
      : __class_type_info(name), __base_type(base) {}
  ~__si_class_type_info() override;
  __si_class_type_info(const __si_class_type_info&) = delete;
  __si_class_type_info& operator=(const __si_class_type_info&) = delete;

  [[nodiscard]] unsigned __direct_base_count() const noexcept override;
  [[nodiscard]] __base_class_type_info __direct_base(unsigned index) const noexcept override;

  const __class_type_info* __base_type; // NOLINT: the ABI's layout and name
};

// Any other class: several bases, a virtual base, a non-public base, or a base not at
// offset 0. The compiler emits `__base_count` entries in place of the one declared.
class __vmi_class_type_info : public __class_type_info { // NOLINT(readability-identifier-naming)
public:
  // `__flags`: hints about repeated bases, which the walk does not need.
  enum __flags_masks : unsigned {    // NOLINT(readability-identifier-naming)
    __non_diamond_repeat_mask = 0x1, // NOLINT(readability-identifier-naming)
    __diamond_shaped_mask = 0x2      // NOLINT(readability-identifier-naming)
  };
  explicit __vmi_class_type_info(const char* name, unsigned flags) noexcept
      : __class_type_info(name), __flags(flags) {}
  ~__vmi_class_type_info() override;
  __vmi_class_type_info(const __vmi_class_type_info&) = delete;
  __vmi_class_type_info& operator=(const __vmi_class_type_info&) = delete;

  [[nodiscard]] unsigned __direct_base_count() const noexcept override;
  [[nodiscard]] __base_class_type_info __direct_base(unsigned index) const noexcept override;

  unsigned __flags;                      // NOLINT: the ABI's layout and name
  unsigned __base_count = 0;             // NOLINT: the ABI's layout and name
  __base_class_type_info __base_info[1]; // NOLINT: the ABI's layout and name
};

// What pointer and pointer-to-member type-infos share: the pointee's qualifiers and its
// type-info (with top-level qualifiers removed).
class __pbase_type_info : public std::type_info { // NOLINT(readability-identifier-naming)
public:
  // `__flags`: the pointee's qualifiers, then markers that are not qualifiers.
  enum __masks : unsigned {         // NOLINT(readability-identifier-naming)
    __const_mask = 0x1,             // NOLINT(readability-identifier-naming)
    __volatile_mask = 0x2,          // NOLINT(readability-identifier-naming)
    __restrict_mask = 0x4,          // NOLINT(readability-identifier-naming)
    __incomplete_mask = 0x8,        // NOLINT(readability-identifier-naming)
    __incomplete_class_mask = 0x10, // NOLINT(readability-identifier-naming)
    __transaction_safe_mask = 0x20, // NOLINT(readability-identifier-naming)
    __noexcept_mask = 0x40          // NOLINT(readability-identifier-naming)
  };
  __pbase_type_info(const char* name, unsigned flags, const std::type_info* pointee) noexcept
      : std::type_info(name), __flags(flags), __pointee(pointee) {}
  ~__pbase_type_info() override;
  __pbase_type_info(const __pbase_type_info&) = delete;
  __pbase_type_info& operator=(const __pbase_type_info&) = delete;

  // Equal types, `std::nullptr_t` at the top level, or the thrown pointer of the same
  // kind converts: qualifiers kept or (where `outer` allows) added, `noexcept` dropped
  // at the first level, then the pointees (`__pointer_catch`).
  bool __do_catch(const std::type_info* thrown, void** object, unsigned outer) const override;
  // The pointee step of `__do_catch`, with `outer` already describing the pointee level.
  virtual bool __pointer_catch(const __pbase_type_info* thrown, void** object,
                               unsigned outer) const;

  unsigned __flags;                // NOLINT: the ABI's layout and name
  const std::type_info* __pointee; // NOLINT: the ABI's layout and name
};

// A pointer type: `T*` converts to `void*` at the first level and to a base class.
class __pointer_type_info : public __pbase_type_info { // NOLINT(readability-identifier-naming)
public:
  using __pbase_type_info::__pbase_type_info;
  ~__pointer_type_info() override;
  __pointer_type_info(const __pointer_type_info&) = delete;
  __pointer_type_info& operator=(const __pointer_type_info&) = delete;
  [[nodiscard]] bool __is_pointer_p() const override;
  bool __pointer_catch(const __pbase_type_info* thrown, void** object,
                       unsigned outer) const override;
};

// A pointer to a member of `__context`: only the same class's members, with
// qualification conversions of the member's type.
class __pointer_to_member_type_info // NOLINT(readability-identifier-naming)
    : public __pbase_type_info {
public:
  __pointer_to_member_type_info(const char* name, unsigned flags, const std::type_info* pointee,
                                const __class_type_info* context) noexcept
      : __pbase_type_info(name, flags, pointee), __context(context) {}
  ~__pointer_to_member_type_info() override;
  __pointer_to_member_type_info(const __pointer_to_member_type_info&) = delete;
  __pointer_to_member_type_info& operator=(const __pointer_to_member_type_info&) = delete;
  bool __pointer_catch(const __pbase_type_info* thrown, void** object,
                       unsigned outer) const override;

  const __class_type_info* __context; // NOLINT: the ABI's layout and name
};

extern "C" {
// `dynamic_cast<dst*>(sub)` where `sub` points to a `src` subobject of a polymorphic
// object ([expr.dynamic.cast]/9): the `dst` object the downcast or crosscast reaches,
// or null. `src2dst` is the compiler's hint (2.9.7): at least 0, `src` is a unique
// public non-virtual base of `dst` at that offset; -1, no hint; -2, `src` is not a
// public base of `dst`; -3, `src` is a public base of `dst` more than once, never
// virtually.
void* __dynamic_cast(const void* sub, const __class_type_info* src, const __class_type_info* dst,
                     std::ptrdiff_t src2dst);
// What a failed `dynamic_cast` to a reference and `typeid` of a null pointer's object
// call: they throw `std::bad_cast` and `std::bad_typeid` (src/bad_cast.cpp). What a
// `new[]` whose element count is negative or too large calls: it throws
// `std::bad_array_new_length` ([expr.new]/8).
[[noreturn]] void __cxa_bad_cast();
[[noreturn]] void __cxa_bad_typeid();
[[noreturn]] void __cxa_throw_bad_array_new_length();
}

} // namespace __cxxabiv1
#endif
