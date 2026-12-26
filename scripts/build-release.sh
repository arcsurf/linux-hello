#!/usr/bin/env bash
# Builds all packages in a container (podman or docker): scripts/build-release.sh
set -euo pipefail
cd "$(dirname "$0")/.."
engine=$(command -v podman || command -v docker) || { echo "podman or docker is required" >&2; exit 1; }
scripts/fetch-deps.sh
"$engine" build -t linux-hello-build -f packaging/Containerfile.build packaging
"$engine" run --rm --security-opt label=disable -v "$PWD:/src" linux-hello-build /src/scripts/package.sh
(cd dist && sha256sum -- *.rpm *.deb *.tar.gz >SHA256SUMS)
