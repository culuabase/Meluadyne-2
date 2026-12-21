#!/usr/bin/env bash
set -e
echo "=== Building MeLửa-dyne (ARA2 VST3 for Cubase macOS) ==="
cmake -B build -G Xcode -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --config Release -j
echo "Done! Copy .vst3 trong build/MeLuadyne_artefacts/Release/VST3 vao ~/Library/Audio/Plug-Ins/VST3"
