#!/bin/bash
# The link launcher of rtti_image.sh: rtti_cc.sh in its link mode.
RTTI_LINK=1 exec "$(dirname "$0")/rtti_cc.sh" "$@"
