#!/usr/bin/env bash
# Builds a minimal static OpenCV: scripts/build-opencv.sh <install prefix>
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
prefix=$(realpath -m "$1")
[[ -f $prefix/.complete ]] && exit 0
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar -xzf "$root/third_party/opencv.tar.gz" -C "$work" --strip-components=1
cmake -S "$work" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DENABLE_PIC=ON -DBUILD_LIST=core,imgproc,imgcodecs,dnn,objdetect \
    -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF \
    -DBUILD_opencv_python3=OFF -DBUILD_JAVA=OFF -DOPENCV_GENERATE_PKGCONFIG=OFF \
    -DWITH_JPEG=ON -DBUILD_JPEG=ON -DBUILD_ZLIB=ON -DWITH_PNG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF \
    -DWITH_OPENJPEG=OFF -DWITH_JASPER=OFF -DWITH_OPENEXR=OFF -DWITH_IMGCODEC_GIF=OFF \
    -DWITH_AVIF=OFF -DWITH_JPEGXL=OFF -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_ADE=OFF \
    -DWITH_OPENCL=OFF -DWITH_EIGEN=OFF -DWITH_LAPACK=OFF -DWITH_GTK=OFF -DWITH_QT=OFF \
    -DWITH_FFMPEG=OFF -DWITH_GSTREAMER=OFF -DWITH_V4L=OFF -DWITH_VA=OFF -DWITH_KLEIDICV=OFF \
    -DWITH_FLATBUFFERS=OFF -DWITH_PROTOBUF=ON -DBUILD_PROTOBUF=ON -DWITH_QUIRC=OFF >"$work/log" 2>&1 \
    || { tail -40 "$work/log"; exit 1; }
cmake --build "$work/build" --target install >"$work/log" 2>&1 || { tail -40 "$work/log"; exit 1; }
touch "$prefix/.complete"
