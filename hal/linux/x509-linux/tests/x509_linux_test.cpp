// system_anchors on files that the test writes, and on this system's own list.
#include "roots.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/system_anchors.hpp>

using namespace vtr;
using x509::anchors_error;
using x509::system_anchors;

namespace {

// A folder of its own, gone with the object.
class folder {
public:
  folder() { REQUIRE(::mkdtemp(name_) != nullptr); }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() {
    for (const std::string& path : files_)
      ::unlink(path.c_str());
    ::rmdir(name_);
  }
  std::string path(std::string_view name) const {
    return std::string(name_) + "/" + std::string(name);
  }
  std::string write(std::string_view name, std::string_view text) {
    files_.push_back(path(name));
    std::ofstream(files_.back(), std::ios::binary) << text;
    return files_.back();
  }
  const char* name() const { return name_; }

private:
  char name_[32] = "/tmp/x509_linux_XXXXXX";
  std::vector<std::string> files_;
};

x509::certificate_list read(std::initializer_list<const std::string*> paths) {
  std::vector<const char*> names;
  for (const std::string* path : paths)
    names.push_back(path->c_str());
  return system_anchors(names);
}

// What reading these files throws: 'n' no list, 'u' unreadable, 'l' too large, '-' nothing.
char thrown(std::initializer_list<const std::string*> paths) {
  try {
    (void)read(paths);
  } catch (const state_conflict& e) {
    return e.is(anchors_error::no_list) && e.code() == errc::not_found ? 'n' : '?';
  } catch (const io_failure& e) {
    return e.is(anchors_error::unreadable) && e.code() == errc::io_failure ? 'u' : '?';
  } catch (const out_of_space& e) {
    return e.is(anchors_error::too_large) && e.code() == errc::no_space ? 'l' : '?';
  }
  return '-';
}

} // namespace

TEST_CASE("the first file that exists is the list, and what follows is not read") {
  folder here;
  const std::string none = here.path("none"), one = here.write("one", good_root),
                    two = here.write("two", std::string(good_root) + good_root);
  const auto count = [](std::initializer_list<const std::string*> paths) {
    const auto anchors = read(paths);
    return anchors.certificates().size();
  };
  CHECK_EQ(count({&one, &two}), 1u);
  CHECK_EQ(count({&none, &two, &one}), 2u);
  const std::string below = one + "/ca.pem"; // a file where a folder was expected
  CHECK_EQ(count({&below, &two}), 2u);
}

TEST_CASE("a certificate that x509 does not read costs none of the others, and is counted") {
  folder here;
  const std::string list = here.write("list", std::string(good_root) + strange_root + good_root);
  const auto anchors = read({&list});
  CHECK_EQ(anchors.certificates().size(), 2u);
  CHECK_EQ(anchors.left_out(), 1u);
}

TEST_CASE("no list, or one with nobody in it, throws and does not give an empty list") {
  folder here;
  const std::string none = here.path("none"), empty = here.write("empty", ""),
                    strange = here.write("strange", strange_root),
                    wide = here.write("wide", "\xff\xfe-"), good = here.write("good", good_root);
  CHECK_EQ(thrown({}), 'n');
  CHECK_EQ(thrown({&none}), 'n');
  CHECK_EQ(thrown({&strange}), 'n');
  CHECK_EQ(thrown({&wide}), 'n');
  CHECK_EQ(thrown({&empty, &good}), 'n'); // the system's list is empty: no other one is taken
}

TEST_CASE("a list that is there and cannot be read is not passed over for the next") {
  folder here;
  const std::string good = here.write("good", good_root), directory = here.name();
  CHECK_EQ(thrown({&directory, &good}), 'u'); // it opens, and its first read fails
  const std::string closed = here.write("closed", good_root);
  REQUIRE(::chmod(closed.c_str(), 0) == 0);
  if (::geteuid() == 0)
    SKIP("root reads every file");
  CHECK_EQ(thrown({&closed, &good}), 'u');
}

TEST_CASE("a list over the limits throws, at the limit it does not") {
  folder here;
  std::string text = good_root;
  text.append(x509::max_pem_text - text.size(), '\n');
  const std::string full = here.write("full", text), over = here.write("over", text + "\n");
  CHECK_EQ(thrown({&full}), '-');
  CHECK_EQ(thrown({&over}), 'l');
  text.clear();
  for (std::size_t i = 0; i <= x509::max_pem_certificates; ++i)
    text += good_root;
  const std::string many = here.write("many", text);
  CHECK_EQ(thrown({&many}), 'l');
}

TEST_CASE("each failure has a sentence for whoever runs the program") {
  for (const auto why :
       {anchors_error::no_list, anchors_error::unreadable, anchors_error::too_large})
    CHECK(std::string_view(describe(why)).starts_with("this system"));
  try {
    (void)system_anchors({});
    CHECK(false);
  } catch (const failure& e) {
    CHECK_EQ(std::string_view(e.what()), describe(anchors_error::no_list));
  }
}

TEST_CASE("this system's own list is read, and is one of authorities") {
  bool there = false;
  for (const char* path : x509::system_anchor_files)
    there = there || ::access(path, R_OK) == 0;
  if (!there)
    SKIP("no list of authorities is installed here");
  const auto anchors = system_anchors();
  CHECK(anchors.certificates().size() > 20);
  // Each distribution has a few that x509 does not take; most must not be among them.
  CHECK(anchors.left_out() * 10 < anchors.certificates().size());
  std::size_t authorities = 0;
  for (const auto& cert : anchors.certificates())
    authorities += cert.is_ca || cert.version == 1 ? 1 : 0;
  CHECK_EQ(authorities, anchors.certificates().size());
  std::printf("read: %zu, left out: %zu.\n", anchors.certificates().size(), anchors.left_out());
}
