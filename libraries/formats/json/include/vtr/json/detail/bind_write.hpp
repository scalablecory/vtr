// `json::write`'s walk (bind.hpp): a value along its type's description, into a writer.
#pragma once

#include <tuple>
#include <type_traits>
#include <vtr/json/bind.hpp>

namespace vtr::json {

template <writable V, sink Sink, writer_options Options>
void write(basic_writer<Sink, Options>& out, const V& value) noexcept {
  if constexpr (detail::is_optional<V>::value) {
    if (value.has_value())
      write(out, *value);
    else
      out.null();
  } else if constexpr (detail::is_text<V>) {
    out.value(value.view());
  } else if constexpr (detail::growing_text<V>) {
    out.value(std::string_view(value.data(), value.size()));
  } else if constexpr (named<V>) {
    for (const auto& entry : detail::names_of<V>.entries)
      if (entry.value == value)
        return out.value(entry.name);
    out.refuse(error::unnamed_value);
  } else if constexpr (std::same_as<V, float>) {
    out.single(value);
  } else if constexpr (detail::is_bounded<V>::value || detail::is_out_array<V>::value ||
                       detail::growing_list<V>) {
    out.begin_array();
    for (const auto& element : value)
      write(out, element);
    out.end_array();
  } else if constexpr (detail::sorted_map<V>) {
    out.begin_object();
    for (const auto& [name, element] : value) {
      out.key(std::string_view(name.data(), name.size()));
      write(out, element);
    }
    out.end_object();
  } else if constexpr (described<V>) {
    static constexpr auto d = description_of<V>();
    out.begin_object();
    std::apply(
        [&](const auto&... f) {
          (
              [&] {
                const auto& member = detail::member_of(f, value);
                if constexpr (detail::is_optional<std::remove_cvref_t<decltype(member)>>::value)
                  if (!member.has_value() && !f.null_when_empty)
                    return; // an empty optional member is omitted (decision 0108 item 7)
                out.key(f.name);
                write(out, member);
              }(),
              ...);
        },
        d.items);
    out.end_object();
  } else if constexpr (detail::gone_through<V>) {
    out.begin_array();
    for (const auto& element : value) // a value that lives until the next one, or a reference
      write(out, element);
    out.end_array();
  } else {
    out.value(value);
  }
}

} // namespace vtr::json
