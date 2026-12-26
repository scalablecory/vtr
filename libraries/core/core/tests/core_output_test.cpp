// end_of_output, each time in a child process whose standard output is something else.
#include <vtr/core/output.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <csignal>
#include <fcntl.h>
#include <iostream>
#include <string>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

using vtr::testing::child_end;

#ifdef _WIN32
constexpr const char* nothing = "NUL";
int open_file(const char* name, bool writes) {
  return ::_open(name, writes ? _O_WRONLY : _O_RDONLY);
}
void use_as_output(int file) { (void)::_dup2(file, 1); }
int cut_pipe() {
  int ends[2] = {-1, -1};
  (void)::_pipe(ends, 256, _O_BINARY);
  ::_close(ends[0]);
  return ends[1];
}
#else
constexpr const char* nothing = "/dev/null";
int open_file(const char* name, bool writes) { return ::open(name, writes ? O_WRONLY : O_RDONLY); }
void use_as_output(int file) { (void)::dup2(file, 1); }
int cut_pipe() {
  (void)std::signal(SIGPIPE, SIG_IGN); // or the first write ends the process, without a word
  int ends[2] = {-1, -1};
  (void)!::pipe(ends);
  ::close(ends[0]);
  return ends[1];
}
#endif
int takes_all() { return open_file(nothing, true); }
int takes_nothing() { return open_file(nothing, false); } // not opened for writing

// How a program ends whose stdout is `output()`, with a buffer as behind a `>`, and whose main
// is `prints`.
template <class Output, class Prints>
child_end ends(Output output, Prints prints) {
  auto program = [&] {
    use_as_output(output());
    std::setvbuf(stdout, nullptr, _IOFBF, 4096);
    vtr::testing::exit_child(prints());
  };
  return vtr::testing::panics_detail::in_child(program, true);
}

bool exited(const child_end& end, int code) {
  return end.how == child_end::kind::exited && end.code == code;
}

constexpr const char* reason = "the output cannot be written: ";
constexpr const char* some = "some of the output could not be written";

} // namespace

TEST_CASE("output: the program's own status stands when all of it was written") {
  const child_end none = ends(takes_all, [] {
    std::puts("a line");
    return vtr::end_of_output();
  });
  CHECK(exited(none, 0));
  CHECK_EQ(none.text, std::string());
  const child_end own = ends(takes_all, [] {
    std::puts("a line");
    return vtr::end_of_output(3, 4);
  });
  CHECK(exited(own, 3));
  CHECK_EQ(own.text, std::string());
}

TEST_CASE("output: a program that printed nothing has lost nothing") {
  const child_end end = ends(takes_nothing, [] { return vtr::end_of_output(3); });
  CHECK(exited(end, 3));
  CHECK_EQ(end.text, std::string());
}

TEST_CASE("output: what cannot be written fails, with the system's reason") {
  const child_end one = ends(takes_nothing, [] {
    std::puts("a line");
    return vtr::end_of_output();
  });
  CHECK(exited(one, 1));
  CHECK(one.text.starts_with(reason));
  CHECK(one.text.contains("Bad file descriptor"));
  CHECK(!one.text.contains(some)); // said once
  const child_end two = ends(takes_nothing, [] {
    std::puts("a line");
    return vtr::end_of_output(3, 2); // not 3, though the program has failed already
  });
  CHECK(exited(two, 2));
}

TEST_CASE("output: a reader that has gone is a failure when it does not end the program") {
  const child_end end = ends(cut_pipe, [] {
    std::puts("a line");
    return vtr::end_of_output();
  });
  CHECK(exited(end, 1));
  CHECK(end.text.starts_with(reason));
}

TEST_CASE("output: a failure without a buffer is seen, though nothing is left to write") {
  const child_end end = ends(takes_nothing, [] {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::fputs("a line", stdout);
    return vtr::end_of_output(0, 2);
  });
  CHECK(exited(end, 2));
  CHECK(end.text.starts_with(some));
  CHECK(!end.text.contains(reason)); // it does not know one
}

TEST_CASE("output: a flush that failed in the middle is seen, though later lines arrive") {
  const child_end end = ends(takes_nothing, [] {
    std::puts("the first line");
    if (std::fflush(stdout) == 0) // nobody looks at it in such a program
      return 9;
    use_as_output(takes_all());
    std::puts("the second line");
    return vtr::end_of_output();
  });
  CHECK(exited(end, 1));
  CHECK(!end.text.empty());
}

TEST_CASE("output: std::cout is covered") {
  const child_end end = ends(takes_nothing, [] {
    std::cout << "a line\n";
    return vtr::end_of_output();
  });
  CHECK(exited(end, 1));
}

#ifdef __linux__
TEST_CASE("output: a full disk is named") {
  const child_end end = ends([] { return open_file("/dev/full", true); },
                             [] {
                               std::puts("a line");
                               return vtr::end_of_output();
                             });
  CHECK(exited(end, 1));
  CHECK_EQ(end.text, std::string("the output cannot be written: No space left on device\n"));
}
#endif
