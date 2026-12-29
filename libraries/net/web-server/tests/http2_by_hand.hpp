// HTTP/2 written by hand, for a client that does what no library would: the frames that it sends,
// as text for lamp_house.hpp's caller, and those in what it heard.
#pragma once

#include "lamp_house.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/frame.hpp>

namespace lamp_house {

// HTTP/2's own beginning, and a SETTINGS frame with nothing in it.
inline std::string preface() {
  return std::string(reinterpret_cast<const char*>(http2::client_preface.data()),
                     http2::client_preface.size());
}
inline const std::string settings("\0\0\0\4\0\0\0\0\0", 9);
inline const std::string settings_seen("\0\0\0\4\1\0\0\0\0", 9);
inline const std::string ping("\0\0\x08\6\0\0\0\0\0abcdefgh", 17);

// A frame of stream `stream`, whose content is shorter than 256 bytes.
inline std::string a_frame(http2::frame_type type, char flags, char stream,
                           std::string_view content) {
  std::string all{'\0', '\0', static_cast<char>(content.size()), static_cast<char>(type), flags};
  all.append(3, '\0');
  return (all += stream).append(content);
}
// The fields of a request for `path` (shorter than 127 letters).
inline std::string fields_for(std::string_view path, std::string_view method = "GET") {
  std::string fields = "\x02"; // :method, as a text
  fields += static_cast<char>(method.size());
  fields.append(method).append("\x86\x04"); // http, :path
  fields += static_cast<char>(path.size());
  return fields.append(path).append("\x01\x09localhost");
}
constexpr char whole = 4, last = 1; // END_HEADERS, END_STREAM
inline std::string request(std::string_view path, char stream, std::string_view method = "GET") {
  return a_frame(http2::frame_type::headers, whole | last, stream, fields_for(path, method));
}
inline std::string taken_back(char stream) {
  return a_frame(http2::frame_type::rst_stream, 0, stream, std::string_view("\0\0\0\x08", 4));
}

struct heard_frame {
  http2::frame_type type;
  std::uint32_t stream;
  std::string content;
};
// The whole frames at the start of `text`.
inline std::vector<heard_frame> frames_in(std::string_view text) {
  const auto number = [&](std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(text[at]));
  };
  std::vector<heard_frame> all;
  while (text.size() >= http2::frame_header_size) {
    const std::size_t size = number(0) << 16 | number(1) << 8 | number(2);
    if (text.size() - http2::frame_header_size < size)
      break;
    all.push_back({static_cast<http2::frame_type>(number(3)), number(7) << 8 | number(8),
                   std::string(text.substr(http2::frame_header_size, size))});
    text.remove_prefix(http2::frame_header_size + size);
  }
  return all;
}
inline std::size_t how_many(const std::vector<heard_frame>& all, http2::frame_type type) {
  std::size_t count = 0;
  for (const heard_frame& one : all)
    count += one.type == type ? 1 : 0;
  return count;
}

} // namespace lamp_house
