#!/bin/sh
# Popup card previews (native or WSL): sh test/option_popup/run.sh <out-dir>
# Without git access to the old bitmap UI fonts, set BOBOREAD_HOSTCACHE (see test/boboread_home/preview.py).
set -eu
cd "$(dirname "$0")/../.."
python3 test/option_popup/preview.py "${1:?out-dir}"
