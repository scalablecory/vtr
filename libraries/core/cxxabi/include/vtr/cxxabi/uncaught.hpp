// What an image says about an exception that ends it: its type and its text, before the
// panic, as a hosted runtime does (decision 0257 item 20). Small, since every image that
// throws has it; throw_trace::print_uncaught() replaces it by the whole report.
#pragma once

#if defined(__clang__)
#define VTR_CXXABI_SMALL [[clang::minsize, gnu::noinline]]
#else
#define VTR_CXXABI_SMALL [[gnu::cold, gnu::noinline]]
#endif

namespace vtr::cxxabi {

using put_char = void (*)(char) noexcept; // one character to the console

// `text`, each control character as `?`: a text from outside cannot forge a further line.
// Nothing for null, which a what() may return.
void put(const char* text, put_char out) noexcept;

} // namespace vtr::cxxabi

// "uncaught TYPE: TEXT", the exception that the innermost handler on this core has, as a line
// through `out`. The type is std::type_info's name(), as the compiler encodes it
// (`St13runtime_error`): to write it as C++ does takes two thirds more code. The text is there
// when the exception is a std::exception. Nothing when there is none, or when what() of the one
// being printed ends the program itself. The platforms' weak `std::terminate` calls it if it is
// linked: an image has it when something in it throws (src/throw.cpp).
extern "C" void vtr_print_exception(vtr::cxxabi::put_char out) noexcept;
