// A bakery adds up an order. One price is no number, and all that Microsoft's library says is
// "invalid stod argument". The trace says whose price it was.
// guide: print
#include <windows.h>

#include <cstdio>
#include <dbghelp.h>
#include <exception>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <vtr/throw_trace/trace.hpp>

namespace {

// Prints the function at `address`, with its file and line, from the program's .pdb file.
// DbgHelp is for one thread at a time.
void print_function(std::uintptr_t address) {
  const ::HANDLE self = ::GetCurrentProcess();
  static const bool ready = ::SymInitialize(self, nullptr, TRUE) != FALSE;
  alignas(::SYMBOL_INFO) char room[sizeof(::SYMBOL_INFO) + 256] = {};
  auto& symbol = *reinterpret_cast<::SYMBOL_INFO*>(room);
  symbol.SizeOfStruct = sizeof(::SYMBOL_INFO);
  symbol.MaxNameLen = 256;
  if (!ready || ::SymFromAddr(self, address, nullptr, &symbol) == FALSE) {
    std::printf("  0x%zx\n", address);
    return;
  }
  ::IMAGEHLP_LINE64 line{};
  line.SizeOfStruct = sizeof line;
  ::DWORD past = 0;
  if (::SymGetLineFromAddr64(self, address, &past, &line) == FALSE) {
    std::printf("  %s\n", symbol.Name);
    return;
  }
  const std::string_view file = line.FileName;
  std::printf("  %s, %s:%lu\n", symbol.Name, file.substr(file.find_last_of("/\\") + 1).data(),
              line.LineNumber);
}

void print_trace(const std::exception& e) {
  static std::mutex dbghelp; // hold it for every other call of DbgHelp's in the program, too
  const std::scoped_lock alone(dbghelp);
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i)
      print_function(trace->frames[i] - 1); // a frame says where its call returns to
}

} // namespace
// guide: end

// guide: bakery
// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] static double price_of(const std::string& text) { return std::stod(text); }

[[gnu::noinline]] static double add_up(std::initializer_list<const char*> prices) {
  double sum = 0;
  for (const char* price : prices)
    sum += price_of(price);
  return sum;
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({"3.20", "2.80"}));
    std::printf("%.2f euros\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
// guide: end
