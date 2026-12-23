// hello_web_qns's name check (qns/www_name.hpp): the request targets that name a file in the
// served directory, and the ones refused so no target reaches outside it.
#include "../qns/www_name.hpp"

#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

using vtr::hello_web_qns::max_name;
using vtr::hello_web_qns::www_name;

TEST_CASE("hello_web_qns: a target of one name in the set gives that name") {
  CHECK(www_name("/a") == "a");
  CHECK(www_name("/file-1_2.bin") == "file-1_2.bin");
  CHECK(www_name("/Zz09") == "Zz09");
  CHECK(www_name("/.hidden") == ".hidden");
  CHECK(www_name("/a..b") == "a..b");
  CHECK(www_name("/...") == "...");
}

TEST_CASE("hello_web_qns: the directory itself, '.' and '..' are refused") {
  CHECK(www_name("").empty());
  CHECK(www_name("/").empty());
  CHECK(www_name("/.").empty());
  CHECK(www_name("/..").empty());
  CHECK(www_name("a").empty()); // not origin-form
  CHECK(www_name("ab").empty());
}

TEST_CASE("hello_web_qns: a second path component is refused") {
  CHECK(www_name("/a/b").empty());
  CHECK(www_name("/../etc").empty());
  CHECK(www_name("//etc").empty());
  CHECK(www_name("/a/").empty());
}

TEST_CASE("hello_web_qns: a query, an escape or a byte outside the set is refused") {
  CHECK(www_name("/a?b").empty());
  CHECK(www_name("/%2e%2e").empty());
  CHECK(www_name("/a b").empty());
  CHECK(www_name("/a\\b").empty());
  CHECK(www_name(std::string_view("/a\0b", 4)).empty());
  CHECK(www_name("/caf\xc3\xa9").empty());
  CHECK(www_name("/a~").empty());
  CHECK(www_name("/a:").empty());
  CHECK(www_name("/a@").empty());
  CHECK(www_name("/a[").empty());
  CHECK(www_name("/a`").empty());
  CHECK(www_name("/a{").empty());
}

TEST_CASE("hello_web_qns: a name of max_name characters is served, one longer refused") {
  const std::string longest = "/" + std::string(max_name, 'x');
  const std::string over = "/" + std::string(max_name + 1, 'x');
  CHECK_EQ(www_name(longest).size(), max_name);
  CHECK(www_name(over).empty());
}
