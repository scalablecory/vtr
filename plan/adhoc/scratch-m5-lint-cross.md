# Native changed-file lint

Provision the existing cross installers in the lint job and configure all native
metadata profiles before changed-file selection. Preserve the selection command.
Exercise the production workflow in a cold owned fixture with real CMake and real
check.py selection; bound installers and Tidy at fixture executables. Retain failure
and mutation evidence. Run focused lint, affected mutations and deps; pushed native
lint execution remains an explicit CI verification child until observed.
