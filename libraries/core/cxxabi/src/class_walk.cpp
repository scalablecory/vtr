// The class-hierarchy walk of type_info.hpp and what uses it: catch matching by base
// class (`__class_type_info::__do_catch` and `__do_upcast`) and `__dynamic_cast`
// ([expr.dynamic.cast]/9, Itanium C++ ABI 2.9.7).
//
// The walk visits every path from a class through its direct bases (type_info.hpp's
// `__direct_base`), so a virtual base reached along two paths is visited twice. A
// subobject is named by its type, the virtual base its path last entered (its anchor, or
// none for the walk's root) and its offset from that anchor, which the type-info data
// alone gives: two paths reach one subobject exactly when those agree. With an object,
// the walk also follows the addresses, reading a virtual base's offset from the vtable of
// the subobject that derives from it; with a null pointer (a thrown null `D*` caught as
// `B*`) it decides from the names alone, and the result stays null.
#include <cstddef>
#include <cstring>
#include <typeinfo>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/type_info.hpp>

#include "rtti.hpp"

namespace {

using __cxxabiv1::__base_class_type_info;
using __cxxabiv1::__class_type_info;
using vtr::cxxabi::rtti::same_type;

// One subobject on the current path, linked to the one it is a base of.
struct node {
  const __class_type_info* type;
  const char* address;              // null when the walk has no object
  const __class_type_info* anchor;  // the virtual base the path last entered, or null
  std::ptrdiff_t offset;            // from the anchor's (or the root's) start
  bool edge_public;                 // the edge from `parent` is public (the root: true)
  const node* parent;
};

// Whether `a` and `b`, of one type, are one subobject.
bool same_subobject(const node& a, const node& b) noexcept {
  if (a.offset != b.offset || (a.anchor == nullptr) != (b.anchor == nullptr)) {
    return false;
  }
  return a.anchor == nullptr || same_type(*a.anchor, *b.anchor);
}

// Whether every edge from the root down to `n` is public.
bool public_from_root(const node& n) noexcept {
  for (const node* at = &n; at != nullptr; at = at->parent) {
    if (!at->edge_public) {
      return false;
    }
  }
  return true;
}

// The address a virtual base's vtable entry gives, from the derived subobject at `derived`.
const char* virtual_base_address(const char* derived, long vtable_offset) noexcept {
  const char* vtable = nullptr;
  std::memcpy(&vtable, derived, sizeof(vtable));
  if (vtable == nullptr) {
    vtr::panic("malformed type-info: an object with a null vtable");
  }
  std::ptrdiff_t delta = 0;
  std::memcpy(&delta, vtable + vtable_offset, sizeof(delta));
  return derived + delta;
}

// Calls `visit(n)` for each subobject reached from `n`, `n` first, depth first.
template <typename Visit> class walker {
public:
  explicit walker(Visit& visit) noexcept : visit_(visit) {}

  void walk(const node& n, unsigned depth) {
    if (depth > __cxxabiv1::max_class_depth) {
      vtr::panic("malformed type-info: bases nested past max_class_depth");
    }
    if (++visits_ > __cxxabiv1::max_class_visits) {
      vtr::panic("malformed type-info: a walk past max_class_visits");
    }
    visit_(n);
    const unsigned count = n.type->__direct_base_count();
    if (count > __cxxabiv1::max_direct_bases) {
      vtr::panic("malformed type-info: more than max_direct_bases bases");
    }
    for (unsigned i = 0; i < count; ++i) {
      const __base_class_type_info base = n.type->__direct_base(i);
      if (base.__base_type == nullptr) {
        vtr::panic("malformed type-info: a null base");
      }
      const bool is_virtual = (base.__offset_flags & __base_class_type_info::__virtual_mask) != 0;
      const long offset = base.__offset_flags >> __base_class_type_info::__offset_shift;
      node next{.type = base.__base_type,
                .address = nullptr,
                .anchor = is_virtual ? base.__base_type : n.anchor,
                .offset = is_virtual ? 0 : n.offset + offset,
                .edge_public = (base.__offset_flags & __base_class_type_info::__public_mask) != 0,
                .parent = &n};
      if (n.address != nullptr) {
        next.address = is_virtual ? virtual_base_address(n.address, offset) : n.address + offset;
      }
      walk(next, depth + 1);
    }
  }

private:
  Visit& visit_;
  unsigned visits_ = 0;
};

template <typename Visit> void walk_from(const __class_type_info* root, const void* object,
                                         Visit& visit) {
  const node top{.type = root,
                 .address = static_cast<const char*>(object),
                 .anchor = nullptr,
                 .offset = 0,
                 .edge_public = true,
                 .parent = nullptr};
  walker<Visit>(visit).walk(top, 0);
}

// The subobjects of one type a walk met: none, one (public if any path to it is), or
// more than one.
class distinct_subobjects {
public:
  void add(const node& n, bool is_public) noexcept {
    if (count_ == 0) {
      first_ = n;
      count_ = 1;
    } else if (!same_subobject(first_, n)) {
      count_ = 2;
    }
    if (count_ == 1 && is_public) {
      public_ = true;
    }
  }
  [[nodiscard]] bool unique_public() const noexcept { return count_ == 1 && public_; }
  [[nodiscard]] bool unique() const noexcept { return count_ == 1; }
  // The first subobject's address (null when the walk had no object).
  [[nodiscard]] const char* address() const noexcept { return first_.address; }

private:
  node first_{};
  unsigned count_ = 0;
  bool public_ = false;
};

// Collects the subobjects of type `target`.
struct base_search {
  const __class_type_info* target;
  distinct_subobjects found;
  void operator()(const node& n) noexcept {
    if (same_type(*n.type, *target)) {
      found.add(n, public_from_root(n));
    }
  }
};

// [expr.dynamic.cast]/9 over one walk of the most derived object: the `dst` objects
// that have the `src` subobject at `sub` as a public base (the downcast, 9.1), and the
// `dst` subobjects of the whole object with whether `sub` is a public base of it (the
// crosscast, 9.2).
struct cast_search {
  const __class_type_info* src;
  const __class_type_info* dst;
  const char* sub;
  distinct_subobjects downcast;
  distinct_subobjects in_whole;
  bool sub_public = false;
  void operator()(const node& n) noexcept {
    if (same_type(*n.type, *dst)) {
      in_whole.add(n, public_from_root(n));
    }
    if (n.address != sub || !same_type(*n.type, *src)) {
      return;
    }
    sub_public = sub_public || public_from_root(n);
    // The `dst` on this path above `sub`, when every edge between them is public.
    bool below_public = true;
    for (const node* at = &n; at != nullptr; at = at->parent) {
      if (same_type(*at->type, *dst)) {
        if (below_public) {
          downcast.add(*at, true);
        }
        return;
      }
      below_public = below_public && at->edge_public;
    }
  }
};

// The words before a vtable's address point (Itanium 2.5.2): the offset to the most
// derived object's start, then its type-info.
struct vtable_prefix {
  std::ptrdiff_t offset_to_top;
  const std::type_info* whole_type;
};

vtable_prefix prefix_of(const void* object) noexcept {
  const char* vtable = nullptr;
  std::memcpy(&vtable, object, sizeof(vtable));
  if (vtable == nullptr) {
    vtr::panic("malformed type-info: an object with a null vtable");
  }
  vtable_prefix prefix{};
  std::memcpy(&prefix.whole_type, vtable - sizeof(void*), sizeof(prefix.whole_type));
  std::memcpy(&prefix.offset_to_top, vtable - 2 * sizeof(void*), sizeof(prefix.offset_to_top));
  if (prefix.whole_type == nullptr) {
    // A class compiled without RTTI has a null type-info in its vtable.
    vtr::panic("dynamic_cast of an object whose vtable has no type-info");
  }
  return prefix;
}

} // namespace

namespace __cxxabiv1 {

bool __class_type_info::__do_catch(const std::type_info* thrown, void** object,
                                   unsigned outer) const {
  if (same_type(*this, *thrown)) {
    return true;
  }
  // A derived-to-base conversion is a pointer conversion only at the first level.
  return outer < 4 && thrown->__do_upcast(this, object);
}

bool __class_type_info::__do_upcast(const __class_type_info* target, void** object) const {
  base_search search{.target = target, .found = {}};
  walk_from(this, *object, search);
  if (!search.found.unique_public()) {
    return false;
  }
  *object = const_cast<char*>(search.found.address()); // NOLINT: the ABI's void**
  return true;
}

extern "C" void* __dynamic_cast(const void* sub, const __class_type_info* src,
                                const __class_type_info* dst, std::ptrdiff_t src2dst) {
  const vtable_prefix prefix = prefix_of(sub);
  const char* whole = static_cast<const char*>(sub) + prefix.offset_to_top;
  // An object under construction or destruction: its parts' vtables disagree on the
  // most derived type, and no cast reaches past the part being built.
  if (!same_type(*prefix_of(whole).whole_type, *prefix.whole_type)) {
    return nullptr;
  }
  const auto* whole_type = static_cast<const __class_type_info*>(prefix.whole_type);
  // The hint's common case: `src` is a unique public base of `dst`, which is the whole.
  if (src2dst >= 0 && static_cast<const char*>(sub) - src2dst == whole &&
      same_type(*whole_type, *dst)) {
    return const_cast<char*>(whole); // NOLINT: the ABI's void*
  }
  cast_search search{.src = src,
                     .dst = dst,
                     .sub = static_cast<const char*>(sub),
                     .downcast = {},
                     .in_whole = {}};
  walk_from(whole_type, whole, search);
  if (search.downcast.unique()) {
    return const_cast<char*>(search.downcast.address()); // NOLINT: the ABI's void*
  }
  if (search.sub_public && search.in_whole.unique_public()) {
    return const_cast<char*>(search.in_whole.address()); // NOLINT: the ABI's void*
  }
  return nullptr;
}

} // namespace __cxxabiv1
