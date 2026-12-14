// What the type-info sources of the no-OS runtime share (src/type_info.cpp defines
// these; hosted builds have no definition): comparing two
// type-infos by the type they name, and by their own class (the kind of type).
#pragma once

#include <typeinfo>

namespace vtr::cxxabi::rtti {

// Whether two type-infos name one type, as libstdc++ compares them where type-info names
// are not merged across objects: the same name, or equal names neither of which is
// marked local ('*').
bool same_type(const std::type_info& a, const std::type_info& b) noexcept;
// Whether two type-infos are objects of one type-info class (both pointer type-infos,
// say): the same vtable, as every type-info class's vtable is this runtime's.
bool same_kind(const std::type_info& a, const std::type_info& b) noexcept;

} // namespace vtr::cxxabi::rtti
