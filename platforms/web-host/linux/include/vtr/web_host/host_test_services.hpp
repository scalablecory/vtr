// The Linux host has no part for web::test_services yet (decision 0104):
// <vtr/web/test_services.hpp> includes this, so an application that asks for the test
// services does not build as a Linux process. The UEFI host and the twin serve them.
#pragma once

static_assert(false,
              "the Linux web host does not serve web::test_services yet (UEFI and the twin do)");
