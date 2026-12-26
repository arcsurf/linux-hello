#!/usr/bin/env bash
# Downloads the pinned third-party sources and models and verifies their hashes.
set -euo pipefail
cd "$(dirname "$0")/.."
dest=third_party
mkdir -p "$dest"

OPENCV_VERSION=4.13.0
ZOO=https://media.githubusercontent.com/media/opencv/opencv_zoo/48b10fa505aeb51fbd127fc60a5c660040e823b7/models

fetch() { # url file sha256
    local url=$1 out=$dest/$2 sum=$3
    if [[ -f $out ]] && echo "$sum  $out" | sha256sum -c --status; then return; fi
    echo "Downloading $2"
    curl -fsSL --retry 3 -o "$out.part" "$url"
    echo "$sum  $out.part" | sha256sum -c --status || {
        echo "error: hash mismatch for $2: $(sha256sum "$out.part" | cut -d' ' -f1)" >&2
        rm -f "$out.part"; exit 1; }
    mv "$out.part" "$out"
}

fetch "https://github.com/opencv/opencv/archive/refs/tags/$OPENCV_VERSION.tar.gz" opencv.tar.gz 1d40ca017ea51c533cf9fd5cbde5b5fe7ae248291ddf2af99d4c17cf8e13017d
fetch "$ZOO/face_detection_yunet/face_detection_yunet_2023mar.onnx" face_detection_yunet_2023mar.onnx 8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4
fetch "$ZOO/face_recognition_sface/face_recognition_sface_2021dec.onnx" face_recognition_sface_2021dec.onnx 0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79
