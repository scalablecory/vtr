// Removes the colors from whatever comes in, in a buffer that is used again for each read:
// `make 2>&1 | parse_stream > log.txt`.
#include "uncolor.hpp"
#include <cstdio>
#include <span>
#include <string>
#include <unistd.h>
#include <utility>
#include <vtr/parse/seam.hpp>

// guide: feed
class color_remover {
public:
  // Calls `print` with each part of the text; the parts lie in `piece`.
  template <class Print>
  void feed(std::span<const char> piece, Print print) {
    const std::span<const char> buffers[] = {left_, piece};
    vtr::parse::position at;
    vtr::parse::run_segments(kernel_, buffers, print, at);
    std::string left; // what cannot be decided yet: an ESC at the very end
    for (; at.buffer < 2; at = {at.buffer + 1, 0}) {
      const auto rest = buffers[at.buffer].subspan(at.offset);
      left.append(rest.data(), rest.size());
    }
    left_ = std::move(left);
  }

private:
  uncolor kernel_;
  std::string left_;
};
// guide: end

int main() {
  color_remover remover;
  char buffer[4096];
  ssize_t got;
  while ((got = read(STDIN_FILENO, buffer, sizeof buffer)) > 0) {
    remover.feed({buffer, static_cast<std::size_t>(got)}, [](std::span<const char> text) {
      std::fwrite(text.data(), 1, text.size(), stdout);
    });
    std::fflush(stdout); // as it comes
  }
  if (got < 0)
    std::perror("reading");
  return got < 0 || std::ferror(stdout) ? 1 : 0;
}
