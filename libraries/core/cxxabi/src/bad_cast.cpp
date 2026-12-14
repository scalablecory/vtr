// `__cxa_bad_cast` and `__cxa_bad_typeid` (type_info.hpp): the throws compiled code calls
// for a failed `dynamic_cast` to a reference and for `typeid` of the object a null pointer
// points to. Compiled with exceptions and RTTI.
#include <typeinfo>

#include <vtr/cxxabi/type_info.hpp>

namespace __cxxabiv1 {

extern "C" void __cxa_bad_cast() { throw std::bad_cast(); }
extern "C" void __cxa_bad_typeid() { throw std::bad_typeid(); }

} // namespace __cxxabiv1
