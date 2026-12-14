// std::type_info's virtual members and the class type-infos of type_info.hpp: catch
// matching by equality and by single public bases (compiled with RTTI, so the vtables
// these definitions emit carry their type-infos).
#include <cstring>
#include <typeinfo>

#include <vtr/cxxabi/type_info.hpp>

namespace {

// The mangled name a type-info holds (Itanium C++ ABI 2.9.5: the vtable pointer, then the
// name), with its leading '*' when the compiler marked it as compared by address.
const char* raw_name(const std::type_info& type) noexcept {
  const char* name = nullptr;
  std::memcpy(&name, reinterpret_cast<const char*>(&type) + sizeof(void*), sizeof(name));
  return name;
}

// Whether two type-infos name one type, as libstdc++ compares them where type-info names
// are not merged across objects: the same name, or equal names neither of which is
// marked local ('*'). Without strcmp: the platforms' runtimes do not define it.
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

} // namespace

namespace std {

type_info::~type_info() = default;
bool type_info::__is_pointer_p() const { return false; }
bool type_info::__is_function_p() const { return false; }
// A type that is not a class catches only itself (E4b adds pointer conversions).
bool type_info::__do_catch(const type_info* thrown, void** /*object*/,
                           unsigned /*outer*/) const {
  return same_type(*this, *thrown);
}
bool type_info::__do_upcast(const __cxxabiv1::__class_type_info* /*target*/,
                            void** /*object*/) const {
  return false;
}

} // namespace std

namespace __cxxabiv1 {

__class_type_info::~__class_type_info() = default;

bool __class_type_info::__do_catch(const std::type_info* thrown, void** object,
                                   unsigned /*outer*/) const {
  return same_type(*this, *thrown) || thrown->__do_upcast(this, object);
}

bool __class_type_info::__do_upcast(const __class_type_info* target, void** /*object*/) const {
  return same_type(*this, *target);
}

__si_class_type_info::~__si_class_type_info() = default;

bool __si_class_type_info::__do_upcast(const __class_type_info* target, void** object) const {
  return same_type(*this, *target) || __base_type->__do_upcast(target, object);
}

} // namespace __cxxabiv1
