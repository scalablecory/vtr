// A page made from pieces of HTML, as a handler's result (decision 0290). What is put into a
// piece is escaped by the place where it stands, so a text that a stranger wrote is shown as
// text:
//
//   struct fortune { int id; std::string_view message; };
//
//   web::page fortunes(std::span<const fortune> all, http::response& answer) {
//     web::page out(answer);
//     out.add<"<!DOCTYPE html><html><body><table>">();
//     for (const fortune& each : all)
//       out.add<"<tr><td><a href=\"/fortunes/{id}\">{id}</a></td><td>{message}</td></tr>">(each);
//     out.add<"</table></body></html>">();
//     return out;
//   }
//
// A piece is a literal, which the compiler reads. {id} in it is the member `id` of the struct
// that is given with it; a brace that belongs to the text is written twice. Loops, conditions
// and layouts are the program's own: a layout is a function that adds a piece, calls what adds
// the inside, and adds another.
//
//   Between tags, in quotes:       a whole number, or a text with & < > " ' escaped. For a
//                                  fraction choose the places: charconv::fixed(price, 2).
//   In an address (href, src ...): behind a / of its path, its ? or its #, one segment or one
//                                  value: whatever is no letter, digit, - . _ or ~ becomes %..,
//                                  a '/' too. A segment that would be empty or `..`, which lead
//                                  elsewhere, is a `.`, the folder that it stands in.
//   tel:{phone}, mailto:{email}:   a number to call, without its spaces, and one mailbox. What is
//                                  neither (a control code of a phone, a second mailbox) is left
//                                  out, and the link does nothing.
//   checked="{done}":              a bool, the whole value of an attribute that is there or is
//                                  not. In aria-... and data-... a bool is `true` or `false`.
//   fill="{color}", stroke ...:    a color, or a name on the page in url(#{name}). A value that
//                                  asks for anything else, url(...) before all, is `none`.
//
// Anywhere else (a whole address, a script, a style, on..., a word that a browser obeys, as in
// rel, type or target, an attribute that is not the standard's, a tag's name, a value without
// quotes, a comment) a value does not compile, and the compiler says what to write instead. Nor
// does HTML that a browser would mend: a piece begins and ends between tags, and has 8 KB at
// most. In a script a space follows each `<` (`i < n`). Whether each element is ended is not
// looked at.
//
// The page is written into the response as it is made, and not copied again. When there is no
// buffer left for it, `add` goes on without a word and the answer is a 500: no page goes out
// that is cut off. A page that is not returned (the handler threw, or answered with a status)
// is taken out of the response. One that is begun while another is being made, as the error page
// that a function returns, takes the response over: what the first had written is gone, and what
// it still adds is not written. Between two pieces, write nothing to the response by hand.
//
// What it cannot know: that a script on the page runs a data-... attribute's text as a program.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/charconv/integer.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/page_values.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// A page that is being written into `answer`, which must outlive it (the header comment). As a
// handler's result it is a 200, or what the handler set `answer.status` to.
class [[nodiscard("return it: a page that goes is taken out of the response")]] page {
public:
  // What stands in the response already, another page or a body, is dropped.
  explicit page(http::response& answer) noexcept : answer_(&answer), turn_(answer.begin_body()) {}
  page(page&& from) noexcept
      : answer_(std::exchange(from.answer_, nullptr)), turn_(from.turn_), wrote_(from.wrote_),
        full_(from.full_) {}
  page& operator=(page&&) = delete;
  ~page() {
    if (answer_ != nullptr && wrote_ && is_in_answer())
      answer_->clear_body();
  }

  // Adds a piece without values.
  template <fixed_string Html>
  void add() noexcept {
    if constexpr (detail::is_page_piece<Html>())
      if constexpr (detail::needs_no_values<Html>())
        put({detail::page_text<Html>.data(), detail::page_text<Html>.size()});
  }
  // Adds a piece with values, which are copied: they need to live for the call alone. A text is
  // whatever converts to a std::string_view, in UTF-8.
  template <fixed_string Html, class T>
  void add(const T& values) noexcept {
    if constexpr (detail::is_page_piece<Html>())
      if constexpr (detail::takes_values_of<Html, T>())
        [&]<std::size_t... I>(std::index_sequence<I...>) {
          const auto each = members::tie_members<members::count_of<T>>(values);
          (put_value<Html, I>(std::get<detail::page_values<Html, T>::all.member[I]>(each)), ...);
          if constexpr (constexpr std::string_view last = detail::page_literal<Html>(sizeof...(I));
                        !last.empty())
            put(last);
        }(std::make_index_sequence<detail::page_read<Html>.count>{});
  }

  // Ends the page in the response: for code that has a response and returns nothing, as a
  // web::error_handler. A handler returns the page instead. Nothing can be added afterwards.
  void finish() const noexcept;

private:
  template <fixed_string Html, std::size_t I, class V>
  void put_value(const V& value) noexcept {
    constexpr detail::page_place place = detail::page_read<Html>.parts[I].place;
    constexpr std::string_view before = detail::page_literal<Html>(I);
    if constexpr (place == detail::page_place::boolean) {
      // What the attribute is when it is there follows the literal before it.
      constexpr std::string_view with{before.data(),
                                      detail::page_read<Html>.parts[I + 1].from -
                                          std::size_t{detail::page_read<Html>.parts[I].from}};
      put(value ? with : before);
    } else if constexpr (std::same_as<V, bool>) {
      put(before);
      put(value ? "true" : "false");
    } else if constexpr (charconv::integer<V>) {
      if constexpr (std::is_signed_v<V>)
        put_number(before, value < 0,
                   value < 0 ? 0 - static_cast<std::uint64_t>(value)
                             : static_cast<std::uint64_t>(value));
      else
        put_number(before, false, value);
    } else if constexpr (std::same_as<V, char>) {
      put_text<place>(before, std::string_view(&value, 1));
    } else {
      put_text<place>(before, std::string_view(value));
    }
  }
  template <detail::page_place Place>
  void put_text(std::string_view before, std::string_view text) noexcept {
    if constexpr (Place == detail::page_place::word)
      put_word(before, text);
    else if constexpr (Place == detail::page_place::whole_segment)
      put_segment(before, text);
    else if constexpr (Place == detail::page_place::mailbox)
      put_mailbox(before, text, true);
    else if constexpr (Place == detail::page_place::mailbox_part)
      put_mailbox(before, text, false);
    else if constexpr (Place == detail::page_place::phone)
      put_phone(before, text);
    else if constexpr (Place == detail::page_place::paint)
      put_paint(before, text);
    else
      put_escaped(before, text);
  }
  // A web::result that holds a refusal has no page beside it.
  template <class, class...>
  friend class result;
  page() noexcept : answer_(nullptr) {}

  // Whether no other page has begun in the response since.
  [[nodiscard]] bool is_in_answer() const noexcept { return answer_->body_turn() == turn_; }

  // Each writes the literal before a value too, so that a value is one call.
  void put(std::string_view literal) noexcept;
  void put_number(std::string_view before, bool negative, std::uint64_t magnitude) noexcept;
  void put_escaped(std::string_view before, std::string_view text) noexcept;
  void put_word(std::string_view before, std::string_view text) noexcept;
  void put_segment(std::string_view before, std::string_view text) noexcept;
  void put_mailbox(std::string_view before, std::string_view text, bool may_have_site) noexcept;
  void put_phone(std::string_view before, std::string_view text) noexcept;
  void put_paint(std::string_view before, std::string_view text) noexcept;

  // Null once the page has moved or is finished. `mutable`: a handler's result is const where
  // it is written.
  mutable http::response* answer_;
  std::uint32_t turn_ = 0; // in the response: another number there is another page's
  bool wrote_ = false;     // the body in the response is, or was, this page's
  bool full_ = false;      // no buffer was left, or another page began: nothing more is written
};

// A page result (the header comment).
template <>
struct body_writer<page> {
  static constexpr bool enabled = true;
  static void write(http::response& /*answer*/, const page& made) noexcept { made.finish(); }
};

} // namespace vtr::web
