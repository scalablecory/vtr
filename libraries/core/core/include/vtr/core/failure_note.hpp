// What is kept of an exception to throw its like on another core. In an image an exception belongs
// to the core that threw it, so what crosses is a value (decision 0096, item 16):
//
//   } catch (...) {
//     why = vtr::failure_note::of_current(); // on the core that failed
//   }
//   ...
//   if (why)
//     why.raise(); // on another
//
// One of vtr's kinds comes out as it went in: the kind, the code, the domain and the detail. So
// does std::bad_alloc. Any other exception becomes a std::runtime_error with the words of its
// what(), as far as they fit.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <vtr/core/failure.hpp>

namespace vtr {

// See the top of this file. A plain value: who hands it over sees to the order of memory.
class failure_note {
public:
  // How many characters are kept of the words of an exception that is not vtr's.
  static constexpr std::size_t most_words = 159;

  // Of nothing.
  constexpr failure_note() noexcept = default;

  // Of the exception that is being handled: for a `catch` alone, elsewhere the program ends.
  [[nodiscard]] static failure_note of_current() noexcept {
    failure_note out;
    try {
      throw;
    } catch (const failure& thrown) {
      out.keep(thrown);
    } catch (const std::bad_alloc&) {
      out.what_ = is::no_memory;
    } catch (const std::exception& thrown) {
      out.keep(thrown.what());
    } catch (...) {
      out.keep("an exception that is no std::exception");
    }
    return out;
  }

  [[nodiscard]] explicit operator bool() const noexcept { return what_ != is::nothing; }

  // Throws: the like of what was noted, which there must be one of.
  [[noreturn]] void raise() const {
    switch (what_) {
    case is::io_failure:
      throw vtr::io_failure(code_, domain_, detail_);
    case is::connection_failure:
      throw vtr::connection_failure(code_, domain_, detail_);
    case is::protocol_failure:
      throw vtr::protocol_failure(code_, domain_, detail_);
    case is::malformed_data:
      throw vtr::malformed_data(code_, domain_, detail_);
    case is::authentication_failure:
      throw vtr::authentication_failure(code_, domain_, detail_);
    case is::state_conflict:
      throw vtr::state_conflict(code_, domain_, detail_);
    case is::invalid_argument:
      throw vtr::invalid_argument(code_, domain_, detail_);
    case is::out_of_space:
      throw vtr::out_of_space(code_, domain_, detail_);
    case is::no_memory:
      throw std::bad_alloc();
    case is::nothing:
    case is::other:
      break;
    }
    throw std::runtime_error(words_.data());
  }

private:
  enum class is : std::uint8_t {
    nothing,
    io_failure,
    connection_failure,
    protocol_failure,
    malformed_data,
    authentication_failure,
    state_conflict,
    invalid_argument,
    out_of_space,
    no_memory,
    other,
  };

  void keep(const failure& thrown) noexcept {
    code_ = thrown.code();
    domain_ = thrown.domain();
    detail_ = thrown.detail();
    keep_if<vtr::io_failure>(thrown, is::io_failure);
    keep_if<vtr::connection_failure>(thrown, is::connection_failure);
    keep_if<vtr::protocol_failure>(thrown, is::protocol_failure);
    keep_if<vtr::malformed_data>(thrown, is::malformed_data);
    keep_if<vtr::authentication_failure>(thrown, is::authentication_failure);
    keep_if<vtr::state_conflict>(thrown, is::state_conflict);
    keep_if<vtr::invalid_argument>(thrown, is::invalid_argument);
    keep_if<vtr::out_of_space>(thrown, is::out_of_space);
    if (what_ == is::nothing) // no kind of vtr's
      keep(thrown.what());
  }
  template <class Kind>
  void keep_if(const failure& thrown, is kind) noexcept {
    if (dynamic_cast<const Kind*>(&thrown) != nullptr)
      what_ = kind;
  }
  void keep(const char* words) noexcept {
    what_ = is::other;
    for (std::size_t i = 0; i < most_words && words[i] != '\0'; ++i)
      words_[i] = words[i];
  }

  is what_ = is::nothing;
  errc code_ = errc::io_failure; // with `domain_` and `detail_`: of one of vtr's kinds
  std::uint16_t detail_ = 0;
  const error_domain* domain_ = nullptr;
  std::array<char, most_words + 1> words_{}; // of `other`; ends with a 0
};

} // namespace vtr
