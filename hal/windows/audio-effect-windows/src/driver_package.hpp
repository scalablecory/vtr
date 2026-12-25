// The files from which Windows installs an effect for one output (decision 0254 items 17 and 19):
// two INF files, the script that signs them, and the names of all of it. Texts only.
//
// The first INF brings the DLL and tells the audio engine of it: a software component. The
// second is an extension of the sound card's driver. It asks for the component, and puts the
// effect into the keys of the output's interface.
#pragma once
#include "effect_keys.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/audio_effect/knobs.hpp>

namespace vtr::audio_effect::windows {
// What an effect is called, wherever Windows writes it down. They follow from its id and its
// name alone, so that a removal finds what an installation of another version left.
struct package_names {
  std::string title, maker; // UTF-8, as a listener reads them
  std::string folder;       // "Contour": the title, without what a file's name cannot have
  std::array<std::uint8_t, 16> id_bytes;
  std::string id;        // "{3F1C7A52-...}", as the registry has it
  std::string extension; // another id, by which Windows tells extensions of drivers apart
  std::string component; // "SWC\VEN_VTR&AID_3F1C7A52"
  std::string dll, component_inf, card_inf, catalogue;
  std::string subject; // of the certificate: "CN=vtr Contour on this computer"

  // Throws: `invalid_argument` (`errc::invalid_argument`) if the title has nothing that a
  // file's name can have, or a control character.
  package_names(const about& of, const std::array<std::uint8_t, 16>& id);
};

// Where the effect goes: an interface of a sound card, and what each FX key there has now.
struct card_place {
  std::string hardware;  // "HDAUDIO\FUNC_01&VEN_1AF4&DEV_0012"
  std::string reference; // "eLineOutTopo": the interface's name below the card
  std::vector<effect_key> keys;
};

// Both are UTF-8 with "\r\n". `version` is "0.1.0.0", and `date` the day in the order of INF
// files, "12/25/2026": of two packages of one effect, Windows takes the newer.
[[nodiscard]] std::string component_text(const package_names&, std::string_view version,
                                         std::string_view date);
// Throws: `invalid_argument` (`errc::invalid_argument`) if `card` has a character that would end
// its place in a line, and what `to_bring` throws.
[[nodiscard]] std::string card_text(const package_names&, std::string_view version,
                                    std::string_view date, const card_place& card);

// The script for Windows PowerShell 5.1 that makes a certificate, lists the files of a folder in
// a catalogue, signs that, and deletes the certificate's key: three calls that each Windows 11
// has. It is started with -Folder, -Catalogue and -Subject, ends with 0 when all of it is done,
// and leaves the certificate without the key as certificate.cer in the folder.
extern const std::string_view signing_script;

// Of a card's hardware identifiers, the shortest that names the model, so that another card of
// the kind gets the effect too when it takes this one's place. Empty if there is none, or if it
// is not of a kind that was tried: HD Audio and USB.
[[nodiscard]] std::string model_of(const std::vector<std::string>& hardware_ids);
} // namespace vtr::audio_effect::windows
