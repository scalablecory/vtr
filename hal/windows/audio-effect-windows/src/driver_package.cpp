// The texts of an effect's driver packages; contract in driver_package.hpp. The keys of a
// software component and of a card's effects are those of Microsoft's guide "Implementing Audio
// Processing Objects".
#include "driver_package.hpp"

#include <algorithm>
#include <utility>
#include <vtr/core/failure.hpp>

namespace vtr::audio_effect::windows {
namespace {
using std::string;
using std::string_view;

constexpr string_view audio_interfaces =
    "{6994AD04-93EF-11D0-A3CC-00A0C9223196}"; // KSCATEGORY_AUDIO
constexpr string_view object_interface =
    "{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}"; // IAudioProcessingObject
constexpr string_view any_plug = "{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},0";
// How a line of an INF file writes a value: FLG_ADDREG_TYPE_SZ, _TYPE_MULTI_SZ with _APPEND,
// _TYPE_DWORD, _TYPE_EXPAND_SZ, and a key alone.
constexpr string_view as_text = "0", as_list = "0x00010008", as_number = "0x00010001",
                      as_path = "0x00020000", key_only = "0x00000010";

[[noreturn]] void refuse() { raise<invalid_argument>(errc::invalid_argument); }

string braced(const std::array<std::uint8_t, 16>& id) {
  constexpr string_view digits = "0123456789ABCDEF";
  string made = "{";
  for (std::size_t i = 0; i < id.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      made += '-';
    made += digits[id[i] >> 4];
    made += digits[id[i] & 15];
  }
  return made + "}";
}

// A text within the quotes of [Strings], where a quote and a percent sign are written twice.
string quoted(string_view text) {
  string made = "\"";
  for (const char c : text) {
    made += c;
    if (c == '"' || c == '%')
      made += c;
  }
  return made + "\"";
}

struct lines {
  string text;
  lines& operator()(string_view a, string_view b = {}, string_view c = {}) {
    ((text += a) += b) += c;
    text += "\r\n";
    return *this;
  }
  // A value below the key that the section is for; `values` as the line has them.
  void add(string_view key, string_view name, string_view kind, string_view values) {
    ((text += "HKR,\"") += key) += "\",";
    if (!name.empty())
      ((text += '"') += name) += '"';
    (((text += ',') += kind) += ',') += values;
    text += "\r\n";
  }
};

string all_quoted(const std::vector<string>& texts) {
  string made;
  for (const string& each : texts)
    (made += made.empty() ? "" : ",") += quoted(each);
  return made;
}

void head(lines& to, const package_names& of, string_view kind, string_view kind_id,
          string_view version, string_view date) {
  to("[Version]")("Signature = \"$WINDOWS NT$\"")("Class = ", kind)("ClassGuid = ", kind_id);
  to("Provider = %Maker%")("CatalogFile = ", of.catalogue)("PnpLockDown = 1");
  ((to.text += "DriverVer = ") += date) += ',';
  to(version);
}
void models(lines& to, string_view section, string_view hardware) {
  to("")("[Manufacturer]")("%Maker% = Models,NTamd64.10.0...22000");
  to("")("[Models.NTamd64.10.0...22000]");
  ((to.text += "%Title% = ") += section) += ',';
  to(hardware);
}
void tail(lines& to, const package_names& of) {
  to("")("[Strings]")("Maker = ", quoted(of.maker))("Title = ", quoted(of.title));
}
} // namespace

package_names::package_names(const about& of, const std::array<std::uint8_t, 16>& bytes)
    : title(of.name), maker(of.maker), id_bytes(bytes), id(braced(bytes)) {
  for (const string_view text : {string_view(title), string_view(maker)})
    if (text.empty() || std::ranges::any_of(text, [](char c) {
          return static_cast<unsigned char>(c) < ' ' || c == 0x7f;
        }))
      refuse();
  string word; // of the files' names
  for (const char c : title) {
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (letter || (c == ' ' && !folder.empty() && folder.back() != ' '))
      folder += c;
    if (letter)
      word += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  }
  while (!folder.empty() && folder.back() == ' ')
    folder.pop_back();
  if (folder.empty())
    refuse();
  // Of the id only its last digit differs, which nothing else of an effect is called by.
  auto other = bytes;
  other.back() ^= 1;
  extension = braced(other);
  const string number = id.substr(1, 8);
  component = "SWC\\VEN_VTR&AID_" + number;
  word = "vtr_" + word + "_" + number;
  dll = word + ".dll";
  component_inf = word + ".inf";
  card_inf = word + "_card.inf";
  catalogue = word + ".cat";
  // One part alone, whose letters, digits and blanks need no quotes: the order of several is
  // told in either way.
  subject = "CN=vtr " + folder + " on this computer";
}

string component_text(const package_names& of, string_view version, string_view date) {
  lines to;
  head(to, of, "AudioProcessingObject", "{5989FCE8-9CD0-467D-8A6A-5419E31529D4}", version, date);
  models(to, "Effect", of.component);
  to("")("[SourceDisksNames]")("1 = %Title%");
  to("")("[SourceDisksFiles]")(of.dll, " = 1");
  to("")("[DestinationDirs]")("Effect.Files = 13"); // the package's own place in the store
  to("")("[Effect.Files]")(of.dll);
  to("")("[Effect.NT]")("CopyFiles = Effect.Files")("AddReg = Effect.Object");
  to("")("[Effect.NT.Services]")("AddService = ,2"); // it has none
  to("")("[Effect.Object]");
  const string object = "Classes\\CLSID\\" + of.id, server = object + "\\InProcServer32",
               engine = "AudioEngine\\AudioProcessingObjects\\" + of.id;
  to.add(object, "", as_text, "%Title%");
  to.add(server, "", as_path, "\"%13%\\" + of.dll + "\"");
  to.add(server, "ThreadingModel", as_text, "\"Both\"");
  to.add(engine, "FriendlyName", as_text, "%Title%");
  to.add(engine, "Copyright", as_text, "%Maker%");
  // The rest is what the object says of itself (effect_object.cpp, GetRegistrationProperties).
  to.add(engine, "MajorVersion", as_number, "1");
  to.add(engine, "MinorVersion", as_number, "0");
  to.add(engine, "Flags", as_number, "0xF");
  for (const string_view name :
       {"MinInputConnections", "MaxInputConnections", "MinOutputConnections",
        "MaxOutputConnections", "NumAPOInterfaces"})
    to.add(engine, name, as_number, "1");
  to.add(engine, "MaxInstances", as_number, "0xFFFFFFFF");
  to.add(engine, "APOInterface0", as_text, quoted(object_interface));
  tail(to, of);
  return std::move(to.text);
}

string card_text(const package_names& of, string_view version, string_view date,
                 const card_place& card) {
  for (const string_view text : {string_view(card.hardware), string_view(card.reference)})
    if (text.empty() || std::ranges::any_of(text, [](char c) {
          return !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '&' || c == '\\' || c == '-' || c == '.');
        }))
      refuse();
  lines to;
  head(to, of, "Extension", "{E2F84CE7-8EFA-411C-AA69-97454CA4CB57}", version, date);
  to("ExtensionId = ", of.extension);
  models(to, "Card", card.hardware);
  to("")("[Card.NT]");
  to("")("[Card.NT.Components]")("AddComponent = ", of.dll.substr(0, of.dll.size() - 4),
                                 ",,Component");
  to("")("[Component]")("ComponentIDs = ", string_view(of.component).substr(4));
  to("")("[Card.NT.Interfaces]");
  (((to.text += "AddInterface = ") += audio_interfaces) += ",\"") += card.reference;
  to("\",Output");
  to("")("[Output]")("AddReg = Output.Effects");
  to("")("[Output.Effects]");
  for (const effect_key& key : card.keys) {
    const string at = "FX\\" + key.number, ours = at + "\\" + of.id;
    for (const edit& each : to_bring(key, of.id))
      to.add(at, each.name, each.list ? as_list : as_text, all_quoted(each.texts));
    // Where the effect's settings are kept. Without these keys Windows opens no store for them.
    to.add(ours, any_plug, as_text, quoted("{00000000-0000-0000-0000-000000000000}"));
    for (const string_view store : {"Default", "User", "Volatile"})
      to("HKR,\"" + ours + "\\", store, "\",," + string(key_only));
  }
  tail(to, of);
  return std::move(to.text);
}

// The key cannot be exported, is not a file of ours, and is gone when the script ends, however
// it ends. The certificate is for signing programs, for one day.
const string_view signing_script = R"script(param([Parameter(Mandatory)][string]$Folder,
  [Parameter(Mandatory)][string]$Catalogue, [Parameter(Mandatory)][string]$Subject)
$ErrorActionPreference = 'Stop'
$certificate = $null
try {
  $certificate = New-SelfSignedCertificate -Type CodeSigningCert -Subject $Subject `
    -CertStoreLocation Cert:\LocalMachine\My -KeyAlgorithm RSA -KeyLength 3072 `
    -HashAlgorithm SHA256 -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddDays(1)
  New-FileCatalog -Path "$Folder\package" -CatalogFilePath "$Folder\$Catalogue" `
    -CatalogVersion 2.0 | Out-Null
  $signed = Set-AuthenticodeSignature -FilePath "$Folder\$Catalogue" `
    -Certificate $certificate -HashAlgorithm SHA256
  if ($signed.SignerCertificate.Thumbprint -ne $certificate.Thumbprint) { exit 2 }
  Move-Item "$Folder\$Catalogue" "$Folder\package"
  Export-Certificate -Cert $certificate -FilePath "$Folder\certificate.cer" | Out-Null
} finally {
  if ($certificate) {
    Remove-Item "Cert:\LocalMachine\My\$($certificate.Thumbprint)" -DeleteKey
  }
}
exit 0
)script";

string model_of(const std::vector<string>& hardware_ids) {
  const string* best = nullptr;
  for (const string& each : hardware_ids) {
    const string_view id = each;
    const bool names_model = (id.starts_with("HDAUDIO\\") && id.contains("&DEV_")) ||
                             (id.starts_with("USB\\VID_") && id.contains("&PID_"));
    if (names_model && (best == nullptr || id.size() < best->size()))
      best = &each;
  }
  return best != nullptr ? *best : string();
}
} // namespace vtr::audio_effect::windows
