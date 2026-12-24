// Takes one mail after another from whoever is on the other end, in a buffer that is used again
// for each read, and answers each as soon as it is complete.
#include "mail_text.hpp"
#include <cstdio>
#include <span>
#include <string>
#include <unistd.h>
#include <vtr/parse/feeder.hpp>

// guide: feed
class mail_receiver {
public:
  // Bytes have come. False: hang up.
  bool take(std::span<const char> piece) {
    using vtr::parse::status;
    status s;
    while ((s = feeder_.feed(piece, [&](auto part) { append(part); })) == status::done) {
      if (too_long_)
        return false;
      std::printf("250 got it, %zu bytes\n", text_.size()); // text_ is a whole mail
      text_.clear();
    }
    return s == status::need_more && !too_long_; // or it was `failed`
  }

private:
  void append(std::span<const char> part) {
    if (text_.size() + part.size() > 10'000'000)
      too_long_ = true;
    else
      text_.append(part.data(), part.size());
  }

  vtr::parse::feeder<mail_text, 3> feeder_; // 3: the most that mail_text asks for
  std::string text_;
  bool too_long_ = false;
};
// guide: end

int main() {
  mail_receiver receiver;
  char buffer[4096];
  ssize_t got;
  while ((got = read(STDIN_FILENO, buffer, sizeof buffer)) > 0) {
    const bool go_on = receiver.take({buffer, static_cast<std::size_t>(got)});
    if (!go_on)
      std::puts("554 refused");
    std::fflush(stdout); // the sender waits for the answer
    if (!go_on)
      return 0;
  }
  if (got < 0)
    std::perror("reading");
  return got < 0 || std::ferror(stdout) ? 1 : 0;
}
