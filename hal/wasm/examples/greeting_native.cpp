// greeting.cpp without a browser: a program that calls greet() as the page does.
#include <cstdio>
#include <string>
#include <string_view>

extern "C" {
char* text_at();
unsigned text_size();
unsigned greet(unsigned length);
}

int main() {
  for (const std::string& name : {std::string("Zoë"), std::string(), std::string(65, 'x')}) {
    const auto length = name.copy(text_at(), text_size());
    const std::string_view said{text_at(), greet(static_cast<unsigned>(length))};
    std::printf("%.*s\n", static_cast<int>(said.size()), said.data());
  }
}
