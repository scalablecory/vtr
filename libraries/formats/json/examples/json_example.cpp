// A JSON API's two halves without HTTP: read an item from a request body, naming the first
// bad member as a JSON Pointer when it does not fit, and write a response into a fixed
// buffer. This is the walk a typed binding (decision 0108's `vtr::web-json`) generates.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/json/number.hpp>
#include <vtr/json/pointer.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/json/string.hpp>
#include <vtr/json/writer.hpp>

namespace json = vtr::json;

namespace {

struct item {
  std::int64_t id = 0;
  char name_storage[32] = {};
  std::string_view name;
};

using reader = json::basic_reader<json::reader_options{.max_depth = 8, .track_path = true}>;

// Reads `{"id": <integer>, "name": <string>}` (members in any order, others skipped). On a
// refusal, writes the problem's pointer into `where` and returns its description.
std::optional<const char*> read_item(std::string_view body, item& out, std::span<char> where) {
  reader r(body);
  bool have_id = false;
  bool have_name = false;
  const char* problem = nullptr;
  if (r.next() != json::token::begin_object)
    problem = r.current() == json::token::error ? describe(*r.failure()) : "not an object";
  while (problem == nullptr) {
    const json::token t = r.next();
    if (t == json::token::end_object)
      break;
    if (t == json::token::error) {
      problem = describe(*r.failure());
      break;
    }
    if (json::raw_equals(r.text(), "id")) {
      if (r.next() != json::token::number) {
        problem = "id is not a number";
        break;
      }
      const auto id = json::to_integer<std::int64_t>(r.text());
      if (!id.has_value()) {
        problem = describe(id.error());
        break;
      }
      out.id = *id;
      have_id = true;
    } else if (json::raw_equals(r.text(), "name")) {
      if (r.next() != json::token::string) {
        problem = "name is not a string";
        break;
      }
      const auto name = r.string_value(out.name_storage);
      if (!name.has_value()) {
        problem = "name is too long";
        break;
      }
      out.name = *name;
      have_name = true;
    } else if (r.skip() == json::token::error) {
      problem = describe(*r.failure());
    }
  }
  if (problem == nullptr && !(have_id && have_name))
    problem = "a member is missing";
  if (problem == nullptr)
    return std::nullopt;
  const auto pointer = json::format_pointer(r.path(), where);
  if (!pointer.has_value())
    where[0] = '\0';
  else if (pointer->size() < where.size())
    where[pointer->size()] = '\0';
  return problem;
}

} // namespace

int main() {
  item it;
  char where[64];
  if (read_item(R"({"name":"serve ☕","extra":[1,2],"id":7})", it, where).has_value())
    return 1;
  char response[128];
  json::writer w{json::buffer_sink{response}};
  w.begin_object();
  w.key("id");
  w.value(it.id);
  w.key("name");
  w.value(it.name);
  w.key("price");
  w.value(12.5);
  w.end_object();
  if (!w.complete())
    return 1;
  const std::string_view text = w.out().view();
  std::printf("%.*s\n", static_cast<int>(text.size()), text.data());

  item bad;
  const auto problem = read_item(R"({"id":12.5,"name":"x"})", bad, where);
  if (!problem.has_value())
    return 1;
  std::printf("400: %s at \"%s\"\n", *problem, where); // number is not an integer at "/id"
  return 0;
}
