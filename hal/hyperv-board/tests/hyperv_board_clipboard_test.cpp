// The guide's clipboard (examples/clipboard.hpp) and what strangers send to it. What its page makes
// of a text is tests/browser/clipboard_test.html's.
#include "../examples/clipboard.hpp"

#include <string>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace vtr;

namespace {

struct served {
  net::testing::made_up_network net;
  clipboard here;
  web::testing::api_caller<clipboard_api, net::testing::made_up_network, clipboard&> it =
      web::testing::caller<clipboard_api>(net, here);
  int send(std::string_view body, std::string_view from = "http://localhost") {
    return it.put("/text", body, {{"Content-Type", "application/json"}, {"Origin", from}}).status;
  }
  int put(const std::string& text) { return send(R"({"text": ")" + text + R"("})"); }
};

} // namespace

TEST_CASE(
    "clipboard: a script tag comes back as data that no browser runs, and the page is as before") {
  served at;
  const std::string page = at.it.get("/").body;
  CHECK_EQ(at.put("<script>alert(1)</script>"), 204);
  const auto got = at.it.get("/text");
  CHECK_EQ(got.status, 200);
  CHECK_EQ(got.body, R"({"text":"<script>alert(1)</script>"})");
  CHECK_EQ(got.field("Content-Type"), "application/json");
  CHECK_EQ(at.it.get("/").body, page);
  CHECK_EQ(page, clipboard_page);
}

TEST_CASE(
    "clipboard: a text of the most bytes is taken, and one more is refused and changes nothing") {
  served at;
  CHECK_EQ(at.put(std::string(clipboard::most, 'a')), 204);
  CHECK_EQ(at.here.text.size(), clipboard::most);
  CHECK_EQ(at.put(std::string(clipboard::most + 1, 'b')), 413);
  CHECK_EQ(at.put(std::string(10 * clipboard::most, 'b')), 413); // the server's own limit
  CHECK(at.here.text.view() == std::string(clipboard::most, 'a'));
}

TEST_CASE("clipboard: what is no note, and a page of another website, change nothing") {
  served at;
  CHECK_EQ(at.put("kept"), 204);
  CHECK_EQ(at.send("kept?"), 400);
  CHECK_EQ(at.send("{}"), 400);
  CHECK_EQ(at.send(R"({"text": "x"})", "http://other.example"), 403);
  CHECK_EQ(at.it.put("/text", R"({"text": "x"})").status, 415); // as a form of any page could
  CHECK_EQ(at.here.text.view(), "kept");
}
