#!/bin/sh
# Creates the reference-generator environment (decision 0034): a virtual environment with
# the pinned packages of requirements.txt, by default in ~/.cache/vtr/reference-venv
# (VTR_REFERENCE_VENV overrides). Then run a generator with tools/reference/python, e.g.
#   tools/reference/python libraries/media/color/tests/reference.py
set -eu
here=$(cd "$(dirname "$0")" && pwd)
venv=${VTR_REFERENCE_VENV:-$HOME/.cache/vtr/reference-venv}
python3 -m venv "$venv"
"$venv/bin/pip" install --quiet --requirement "$here/requirements.txt"
"$venv/bin/python" -c "import mpmath; print('reference environment ready:', '$venv', 'mpmath', mpmath.__version__)"
