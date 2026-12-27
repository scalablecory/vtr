// web::file as what a web::client sends: files of this system's disk, over its loopback
// interface.
#include "world.hpp"
#include <filesystem>
#include <fstream>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/web/file.hpp>
#ifdef __linux__
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#endif

using namespace fixture;

namespace {

// A directory of this test's own, gone with it.
class folder {
public:
  folder() {
    static int number = 0;
    const auto now = std::filesystem::file_time_type::clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("vtr-web-file-" + std::to_string(now) + "-" + std::to_string(number++));
    std::filesystem::create_directory(path_);
  }
  ~folder() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  std::filesystem::path operator/(std::string_view name) const { return path_ / name; }

private:
  std::filesystem::path path_;
};

void write(const std::filesystem::path& name, std::string_view text) {
  std::ofstream(name, std::ios::binary | std::ios::trunc) << text;
}
// Bytes that a file in text mode would not keep.
std::string photo(std::size_t size) {
  std::string all(size, '\0');
  for (std::size_t place = 0; place != size; ++place)
    all[place] = static_cast<char>(place * 31 + place / 256);
  return all;
}

// Posts a file, by its name in `address`, and gives the answer or why there is none.
struct uploader : world {
  std::filesystem::path name;
  static task<std::string> go(fixture::world& on, test_client& web) {
    const auto& self = static_cast<uploader&>(on);
    auto page = co_await web.post(on.at("/photos"), web::file(self.name),
                                  {.extra = {{"Content-Type", "image/jpeg"}}});
    co_return std::string(page.reason());
  }
  std::string send(std::filesystem::path from) {
    name = std::move(from);
    return run(go);
  }
  std::string body() const {
    REQUIRE(!heard.empty());
    return heard.back().substr(heard.back().find("\r\n\r\n") + 4);
  }
};

} // namespace

TEST_CASE("web file: every byte of it is sent, behind its length") {
  const folder here;
  uploader w;
  for (const std::size_t size : {1, 8'174, 16'384, 300'000}) {
    write(here / "garden.jpg", photo(size));
    CHECK_EQ(w.send(here / "garden.jpg"), "200 OK");
    CHECK(w.heard.back().contains("\r\nContent-Length: " + std::to_string(size) + "\r\n"));
    CHECK(w.body() == photo(size));
  }
  write(here / "nothing", "");
  CHECK_EQ(w.send(here / "nothing"), "200 OK");
  CHECK(w.heard.back().contains("\r\nContent-Length: 0\r\n"));
}

TEST_CASE("web file: one that is not there, and one that is none, are said before a request") {
  const folder here;
  uploader w;
  CHECK_EQ(w.send(here / "gone.jpg"), "state_conflict: there is no file with this name");
  CHECK_EQ(w.send(here / ""), "io_failure: the file cannot be read: it may be a directory, or "
                              "somebody else's, or its disk fails");
  CHECK_EQ(w.connections, 0);
}

TEST_CASE("web file: what others write to it meanwhile is not sent, and what they cut off missed") {
  const folder here;
  uploader w;
  write(here / "log", photo(40'000));
  web::file open(here / "log");
  std::vector<std::byte> room(16'384);
  CHECK_EQ(*open.size(), std::uint64_t{40'000});
  CHECK_EQ(open.read(room), std::size_t{16'384});
  std::ofstream(here / "log", std::ios::binary | std::ios::app) << "more";
  CHECK_EQ(*open.size(), std::uint64_t{40'004 - 16'384}); // from where it stands
  CHECK(open.rewind());
  CHECK_EQ(*open.size(), std::uint64_t{40'004});

#ifdef __linux__ // Windows cuts off no file that somebody reads
  // It is cut off when the server has the first piece: 20 MB do not fit on the way there.
  const auto film = here / "film";
  write(film, photo(20'000'000));
  w.impatient_after = 1;
  w.answer = [&w, &film](const std::string&) {
    w.impatient_after = 0;
    std::filesystem::resize_file(film, 1'000);
    return reply{};
  };
  CHECK_EQ(w.send(film), "io_failure: what was to be sent ended before the size that it had at "
                         "first, so the server did not get it whole");
#endif
}

TEST_CASE("web file: a redirect that wants it again gets all of it") {
  const folder here;
  uploader w;
  write(here / "garden.jpg", photo(50'000));
  w.answer = [](const std::string& request) {
    return first_line(request).contains("/photos ") ? moved(307, "/pictures") : ok("hello");
  };
  CHECK_EQ(w.send(here / "garden.jpg"), "200 OK");
  CHECK_EQ(w.heard.size(), std::size_t{2});
  CHECK_EQ(first_line(w.heard[1]), "POST /pictures HTTP/1.1");
  CHECK(w.body() == photo(50'000));
}

TEST_CASE("web file: one that is posted twice is sent whole twice") {
  const folder here;
  uploader w;
  w.name = here / "garden.jpg";
  write(w.name, photo(50'000));
  const std::string end = w.run([](fixture::world& on, test_client& web) -> task<std::string> {
    web::file open(static_cast<uploader&>(on).name);
    for (int times = 0; times != 2; ++times)
      (void)co_await web.post(on.at("/photos"), open);
    co_return "done";
  });
  CHECK_EQ(end, "done");
  CHECK_EQ(w.heard.size(), std::size_t{2});
  CHECK(w.body() == photo(50'000));
}

#ifdef __linux__
TEST_CASE("web file: one that may not be looked for is not called missing") {
  if (::geteuid() == 0)
    SKIP("root may look everywhere");
  const folder here;
  uploader w;
  std::filesystem::create_directory(here / "closed");
  std::filesystem::permissions(here / "closed", std::filesystem::perms::none);
  CHECK_EQ(w.send(here / "closed/garden.jpg"),
           "io_failure: the file cannot be read: it may be a directory, or somebody else's, or "
           "its disk fails");
  std::filesystem::permissions(here / "closed", std::filesystem::perms::owner_all);
}

TEST_CASE("web file: a pipe is sent once, and a file of /proc whole though it says 0") {
  const folder here;
  uploader w;
  const auto pipe = here / "pipe";
  REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
  w.answer = [](const std::string&) { return moved(307, "/pictures"); };
  std::thread writer([&] { write(pipe, "21.5"); });
  CHECK_EQ(w.send(pipe), "307 Moved"); // it cannot come a second time
  writer.join();
  CHECK_EQ(w.body(), "4\r\n21.5\r\n0\r\n\r\n");

  w.answer = [](const std::string&) { return ok("hello"); };
  CHECK_EQ(w.send("/proc/self/cmdline"), "200 OK");
  CHECK(w.body().contains("web_client_file_test"));
}
#endif
