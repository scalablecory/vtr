// Takes one mail after another from whoever is on the other end, in a buffer that is used again
// for each read, and answers each as soon as it is complete.
#include "mail_text.hpp"
#include <cstdio>
#include <span>
#include <string>
#include <unistd.h>
#include <vtr/core/output.hpp>
#include <vtr/parse/feeder.hpp>

// guide: feed
class mail_receiver {
public:
  // Bytes have come. False: hang up.
  bool take(std::span<const char> piece) {
    using vtr::parse::status;
    status s;
    while ((s = feeder_.feed(piece, append_)) == status::done) {
      if (append_.too_long)
        return false;
      std::printf("250 got it, %zu bytes\n", append_.text.size()); // text is a whole mail
      append_.text.clear();
    }
    return s == status::need_more && !append_.too_long; // or it was `failed`
  }

  // The other end has closed. False: in the middle of a mail.
  bool closed() { return feeder_.finish(append_) == vtr::parse::status::done; }

private:
  struct {
    std::string text;
    bool too_long = false;

    void operator()(std::span<const char> part) {
      if (text.size() + part.size() > 10'000'000)
        too_long = true;
      else
        text.append(part.data(), part.size());
    }
  } append_;
  vtr::parse::feeder<mail_text> feeder_;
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
    if (std::fflush(stdout) != 0) // the sender waits for the answer
      return std::perror("answering"), 1;
    if (!go_on)
      return 0;
  }
  if (got < 0)
    std::perror("reading");
  else if (!receiver.closed())
    std::puts("closed in the middle of a mail");
  return vtr::end_of_output(got < 0 ? 1 : 0);
}
