@echo off
echo === Building MeLửa-dyne (ARA2 VST3 for Cubase) ===
cmake -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
echo Done! Copy thu muc .vst3 trong build\MeLuadyne_artefacts\Release\VST3 vao C:\Program Files\Common Files\VST3
pause
