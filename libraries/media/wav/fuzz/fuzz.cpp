#include <vtr/wav/wav.hpp>
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  auto bytes = std::as_bytes(std::span(data, size));
  vtr::wav::reader r;
  const auto split = size ? data[0] % size : 0;
  auto a = r.feed(bytes.first(split));
  std::size_t used = a ? *a : 0;
  if (a && !r.ready()) {
    auto b = r.feed(bytes.subspan(split));
    if (b)
      used = split + *b;
  }
  (void)r.finish();
  if (r.ready()) {
    if (!vtr::wav::validate(r.info()) || r.data_bytes() % r.info().frame_bytes())
      __builtin_trap();
    std::array<std::byte, 80> out{};
    (void)vtr::wav::write_header(r.info(), r.data_bytes() / r.info().frame_bytes(), out);
    if (r.data_bytes() <= size - used) {
      used += r.data_bytes();
      if (!r.resume_after_data())
        __builtin_trap();
      (void)r.feed(bytes.subspan(used));
      (void)r.finish();
    }
  }
  return 0;
}
