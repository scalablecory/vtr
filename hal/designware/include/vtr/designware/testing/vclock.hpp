// The register models' virtual time (i2c_model.hpp, ssi_model.hpp): a time::clock the test
// moves with the model's advance_to(). Not for images.
#pragma once

#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// The models' virtual time.
struct vclock {
  time::instant at{}; // now; the model's advance_to() moves it
  [[nodiscard]] time::instant now() const noexcept { return at; }
};

} // namespace vtr::designware::testing
