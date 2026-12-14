#!/bin/bash
# Compiler and linker launcher for rtti_image.sh: runs the command with every -fno-rtti
# turned into -frtti, and on a link (RTTI_ARCHIVES set) adds the in-tree runtime's
# archives, which the type-infos' vtables need.
args=()
for a in "$@"; do
  if [ "$a" = "-fno-rtti" ]; then args+=("-frtti"); else args+=("$a"); fi
done
if [ -n "$RTTI_LINK" ]; then
  exec "${args[@]}" -Wl,--start-group $RTTI_ARCHIVES -Wl,--end-group
fi
exec "${args[@]}"
