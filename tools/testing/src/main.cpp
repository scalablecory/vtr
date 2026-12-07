#include <vtr/testing/testing.hpp>

#include <cstring>

int main(int argc, char** argv) {
  std::string_view filter;
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--list") == 0)
      list = true;
    else
      filter = argv[i];
  }
  return vtr::testing::run_all(filter, list) == 0 ? 0 : 1;
}
