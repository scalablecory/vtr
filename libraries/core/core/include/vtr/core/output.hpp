// The end of a program that prints: whether all of it was written. A full disk behind a `>`
// is not reported by printf's callers, nor by returning 0 from main.
//
// Hosted only: an image has no standard output, and there this header declares nothing.
#pragma once

#if __STDC_HOSTED__
#include <cstdio>

namespace vtr {

// For main's last line, `return vtr::end_of_output(good ? 0 : 1);`. Writes out what stdout
// still holds. When everything that was printed has been written, returns `status`; when not,
// says so on stderr and returns `lost`, whatever `status` is.
//
// The message has the system's reason, unless the output was lost before this call and it
// is no longer known. std::cout is covered as long as it is in step with stdout, as it is by
// default. A network drive may take everything and fail when the file is closed: that is not
// seen here.
[[nodiscard]] inline int end_of_output(int status = 0, int lost = 1) noexcept {
  if (std::fflush(stdout) != 0)
    std::perror("the output cannot be written");
  else if (std::ferror(stdout) != 0) // an earlier flush failed, or stdout has no buffer
    std::fputs("some of the output could not be written\n", stderr);
  else
    return status;
  return lost;
}

} // namespace vtr
#endif
