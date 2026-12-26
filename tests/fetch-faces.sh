#!/usr/bin/env bash
# Prepares public test faces (Labeled Faces in the Wild): tests/fetch-faces.sh <dir>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1" && cd "$1"
[[ -d a && -d b ]] && exit 0
curl -fsSL --retry 5 -o lfw.tgz https://ndownloader.figshare.com/files/5976015
echo "b47c8422c8cded889dc5a13418c4bc2abbda121092b3533a83306f90d900100a  lfw.tgz" | sha256sum -c --quiet
for pair in a:George_W_Bush b:Colin_Powell; do
    tar -xzf lfw.tgz --wildcards "lfw_funneled/${pair#*:}/*_00[012]?.jpg"
    mv "lfw_funneled/${pair#*:}" "${pair%%:*}"
done
rm -r lfw.tgz lfw_funneled
base64 -d "$here/dark.jpg.b64" >dark.jpg
