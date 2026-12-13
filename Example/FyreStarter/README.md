# FyreStarter (Dear ImGui)

Minimal standalone CMake starter application linking strictly against Layer 2 (`fyre::dear_imgui`) with zero showcase bloat and zero Layer-3 privacy module linkage.

## Build & Run

```bash
cmake -S Example/FyreStarter -B build-starter -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-starter
./build-starter/fyre_starter
```
