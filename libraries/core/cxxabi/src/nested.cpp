// `std::nested_exception`'s destructor (decision 0107 item 8): its key function, so its
// definition here also emits the class's vtable and type-info. The rest of the class,
// `std::throw_with_nested` and `std::rethrow_if_nested` are the standard library's header,
// over `std::current_exception` and `std::rethrow_exception` (std_exceptions.cpp). A file
// of its own, so only an image that wraps an exception or asks for one's cause links it.
#include <exception>

namespace std {

nested_exception::~nested_exception() noexcept = default;

} // namespace std
