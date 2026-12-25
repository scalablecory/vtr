// Reads INF files with Windows' own reader and prints what it understood. It installs nothing:
// SetupOpenInfFileW reads a file, and nothing else is asked of the setup library.
//
//   inf_read FILE.inf...
//
// For each file "file NAME", then for each line of each section "SECTION|KEY|FIELD|FIELD...", with
// the strings put in. Exit status 1 if a file has an error, whose line is named.
#include <windows.h>

#include <setupapi.h>

#include <cstdio>
#include <string>
#include <vector>

int wmain(int count, wchar_t** arguments) {
  int status = 0;
  for (int file = 1; file < count; ++file) {
    std::wprintf(L"file %ls\n", arguments[file]);
    UINT wrong = 0;
    const HINF inf = SetupOpenInfFileW(arguments[file], nullptr, INF_STYLE_WIN4, &wrong);
    if (inf == INVALID_HANDLE_VALUE) {
      std::wprintf(L"error 0x%08lx in line %u\n", GetLastError(), wrong);
      status = 1;
      continue;
    }
    std::vector<wchar_t> name(256);
    std::vector<wchar_t> field(4096);
    for (UINT at = 0; SetupEnumInfSectionsW(inf, at, name.data(), 256, nullptr); ++at) {
      INFCONTEXT line;
      for (BOOL more = SetupFindFirstLineW(inf, name.data(), nullptr, &line); more;
           more = SetupFindNextLine(&line, &line)) {
        std::wstring text = name.data();
        const DWORD fields = SetupGetFieldCount(&line);
        for (DWORD each = 0; each <= fields; ++each) { // field 0 is the key
          text += L'|';
          if (SetupGetStringFieldW(&line, each, field.data(), 4096, nullptr))
            text += field.data();
        }
        std::wprintf(L"%ls\n", text.c_str());
      }
    }
    SetupCloseInfFile(inf);
  }
  return status;
}
