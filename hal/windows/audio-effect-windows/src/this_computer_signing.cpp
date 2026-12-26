// The certificate of an installation: made and used by a script (driver_package.hpp), trusted
// while Windows takes the package, and gone again. Contract in this_computer.hpp.
//
// It is known by its name alone, which no other maker has a reason to use, so that a removal
// also finds one of an installation that was cut off.
#include "this_computer.hpp"

#include <iterator>
#include <ncrypt.h>
#include <wincrypt.h>

namespace vtr::audio_effect::windows {
namespace {
using std::wstring;

// A list of certificates of the whole computer, closed when it goes.
struct store {
  explicit store(const wchar_t* name, DWORD more = CERT_STORE_OPEN_EXISTING_FLAG)
      : is(CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE | more,
                         name)) {}
  ~store() {
    if (is != nullptr)
      CertCloseStore(is, 0);
  }
  store(const store&) = delete;
  HCERTSTORE is;
};

bool is_named(const CERT_CONTEXT& certificate, const wstring& subject) {
  wchar_t name[512];
  const DWORD units = CertNameToStrW(X509_ASN_ENCODING, &certificate.pCertInfo->Subject,
                                     CERT_X500_NAME_STR, name, std::size(name));
  return units > 1 && subject == name;
}

// Calls `each` with every certificate of that name in the list.
template <class Call>
void for_each_named(const store& in, const wstring& subject, const Call& each) {
  const CERT_CONTEXT* at = nullptr;
  while ((at = CertEnumCertificatesInStore(in.is, at)) != nullptr)
    if (is_named(*at, subject))
      each(*at);
}

// Deletes the certificate's private key, if there is one.
bool erase_key_of(const CERT_CONTEXT& certificate) {
  DWORD size = 0;
  if (CertGetCertificateContextProperty(&certificate, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &size) ==
      0)
    return true;
  std::vector<std::uint64_t> room(size / sizeof(std::uint64_t) + 1);
  if (CertGetCertificateContextProperty(&certificate, CERT_KEY_PROV_INFO_PROP_ID, room.data(),
                                        &size) == 0)
    return false;
  const auto& where = *reinterpret_cast<const CRYPT_KEY_PROV_INFO*>(room.data());
  NCRYPT_PROV_HANDLE provider = 0;
  NCRYPT_KEY_HANDLE key = 0;
  if (NCryptOpenStorageProvider(&provider, where.pwszProvName, 0) != ERROR_SUCCESS)
    return false;
  const SECURITY_STATUS opened = NCryptOpenKey(provider, &key, where.pwszContainerName,
                                               where.dwKeySpec, NCRYPT_MACHINE_KEY_FLAG);
  const bool gone = opened == NTE_BAD_KEYSET || // the script had deleted it already
                    (opened == ERROR_SUCCESS && NCryptDeleteKey(key, 0) == ERROR_SUCCESS);
  NCryptFreeObject(provider);
  return gone;
}

// Takes every certificate of that name out of a list, with its key if `keys`.
bool erase_named(const wchar_t* list, const wstring& subject, bool keys) {
  const store in(list);
  if (in.is == nullptr)
    return GetLastError() == ERROR_FILE_NOT_FOUND; // Windows makes each when it is needed
  bool all = true;
  for_each_named(in, subject, [&](const CERT_CONTEXT& each) {
    all = (!keys || erase_key_of(each)) && all;
    // Deleting gives a reference back, and the walk needs its own.
    all = CertDeleteCertificateFromStore(CertDuplicateCertificateContext(&each)) != 0 && all;
  });
  return all;
}

void add(wstring& to, const wchar_t* name, const wstring& value) {
  to += name;
  to += L'=';
  to += value;
  to += L'\0';
}
} // namespace

void this_computer::run_powershell(const wstring& arguments) {
  const wstring system = system_folder();
  const wstring windows = system.substr(0, system.rfind(L'\\'));
  const wstring shell = system + L"\\WindowsPowerShell\\v1.0";
  const wstring program = shell + L"\\powershell.exe";
  wstring line =
      L"\"" + program + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File " + arguments;
  // In the order of the names, as Windows wants it. No value of the user's is among them: his
  // could name modules, a profiler or a folder of his own.
  wstring environment;
  add(environment, L"PATH", system + L";" + windows);
  add(environment, L"ProgramFiles", program_files());
  add(environment, L"PSModulePath", shell + L"\\Modules");
  add(environment, L"SystemDrive", windows.substr(0, 2));
  add(environment, L"SystemRoot", windows);
  add(environment, L"TEMP", install_folder());
  add(environment, L"TMP", install_folder());
  add(environment, L"windir", windows);

  STARTUPINFOW how{};
  how.cb = sizeof how;
  PROCESS_INFORMATION made{};
  need(CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(),
                      system.c_str(), &how, &made) != 0);
  CloseHandle(made.hThread);
  constexpr DWORD longest_ms = 180'000; // it takes a few seconds
  DWORD status = ERROR_TIMEOUT;
  if (WaitForSingleObject(made.hProcess, longest_ms) == WAIT_OBJECT_0) {
    GetExitCodeProcess(made.hProcess, &status);
  } else {
    TerminateProcess(made.hProcess, status);
    WaitForSingleObject(made.hProcess, 10'000); // `forget_key` finds what it left
  }
  CloseHandle(made.hProcess);
  need_none(static_cast<LSTATUS>(status));
}

void this_computer::sign() {
  run_powershell(L"\"" + install_folder() + L"\\sign.ps1\" -Folder \"" + install_folder() +
                 L"\" -Catalogue \"" + wide(names_.catalogue) + L"\" -Subject \"" +
                 wide(names_.subject) + L"\"");
}

void this_computer::forget_key() { need(erase_named(L"MY", wide(names_.subject), true)); }

void this_computer::trust() {
  const wstring path = install_folder() + L"\\certificate.cer";
  const CERT_CONTEXT* made = nullptr;
  need(CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(), CERT_QUERY_CONTENT_FLAG_CERT,
                        CERT_QUERY_FORMAT_FLAG_BINARY, 0, nullptr, nullptr, nullptr, nullptr,
                        nullptr, reinterpret_cast<const void**>(&made)) != 0);
  // Windows wants it in both: as a root, and as a maker whose drivers it takes without asking.
  bool added = is_named(*made, wide(names_.subject));
  for (const wchar_t* name : {L"ROOT", L"TrustedPublisher"}) {
    const store in(name, 0);
    added = added && in.is != nullptr &&
            CertAddCertificateContextToStore(in.is, made, CERT_STORE_ADD_REPLACE_EXISTING,
                                             nullptr) != 0;
  }
  const DWORD code = GetLastError();
  CertFreeCertificateContext(made);
  if (!added)
    fail(code);
}

void this_computer::distrust() {
  // The last one is of intermediate makers, where PowerShell puts a copy of what it makes.
  bool all = true;
  for (const wchar_t* name : {L"ROOT", L"TrustedPublisher", L"CA"})
    all = erase_named(name, wide(names_.subject), false) && all;
  need(all);
}
} // namespace vtr::audio_effect::windows
