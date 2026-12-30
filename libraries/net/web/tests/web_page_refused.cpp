// Pieces of a web::page that must not compile, one for each VTR_CASE, each with the sentence that
// its CMake test expects (CMakeLists.txt): case 0 is a page as it should be and must compile.
// web_page_pieces_test has every way in which a piece is refused; here it is the compiler that
// says so.
#include <string_view>
#include <vtr/web/page.hpp>

namespace web = vtr::web;

struct fortune {
  int id = 1;
  std::string_view message;
  bool read = false;
  double weight = 0;
  const void* origin = nullptr;
};

void adds(web::page& out, const fortune& it, std::string_view url) {
#if VTR_CASE == 0
  out.add<"<!DOCTYPE html><title>Fortunes</title><table>">();
  out.add<"<tr><td><input type=\"checkbox\" checked=\"{read}\"></td>"
          "<td><a href=\"/fortunes/{id}?q={message}\">{id}</a></td><td>{message}</td></tr>">(it);
  out.add<"</table>">();
  (void)url;
#elif VTR_CASE == 1  // a member's name with a slip in it
  out.add<"<td>{massage}</td>">(it);
#elif VTR_CASE == 2  // a whole address
  struct link {
    std::string_view url;
  };
  out.add<"<a href=\"{url}\">there</a>">(link{url});
#elif VTR_CASE == 3  // in a script
  out.add<"<button onclick=\"buy({id})\">Buy</button>">(it);
#elif VTR_CASE == 4  // no struct
  out.add<"<td>{id}</td>">();
#elif VTR_CASE == 5  // a struct, and no name in braces
  out.add<"<td>id</td>">(it);
#elif VTR_CASE == 6  // a bool as a text
  out.add<"<td>{read}</td>">(it);
#elif VTR_CASE == 7  // a text where only yes or no counts
  out.add<"<input checked=\"{message}\">">(it);
#elif VTR_CASE == 8  // a fraction without its places
  out.add<"<td>{weight}</td>">(it);
#elif VTR_CASE == 9  // what is no text
  out.add<"<td>{origin}</td>">(it);
#elif VTR_CASE == 10 // the text itself in place of a struct
  out.add<"<td>{url}</td>">(url);
#elif VTR_CASE == 11 // a tag in two pieces
  out.add<"<td class=\"">();
#elif VTR_CASE == 12 // an attribute's name
  out.add<"<input {read}>">(it);
#elif VTR_CASE == 13 // no quotes
  out.add<"<input value={message}>">(it);
#elif VTR_CASE == 14 // a page is one
  web::page second = out;
#elif VTR_CASE == 15 // a text that is there only at run time
  out.add<url>();
#endif
}
