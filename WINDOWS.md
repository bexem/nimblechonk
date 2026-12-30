# Building NIMBLECHONK on Windows (experimental)

Windows support is opt-in and younger than the Linux build. The engine core was
written against Win32-style APIs (overlapped I/O, IOCP-shaped completions), so on
Windows it uses the real APIs directly instead of the Linux POSIX shim in
`core/platform/win_compat.cpp`; only five small `nc_platform_*` helpers are
implemented natively in `core/platform/win_native.cpp`.

## Prerequisites

- Windows 10/11 x64 with an NVIDIA Blackwell GPU (RTX 50-series tested; the CUDA
  kernels dispatch by SM generation at runtime) and a current NVIDIA driver.
- Visual Studio 2022 Build Tools (or VS2019 16.11+) with the C++ workload.
  Tested with MSVC 19.29 (VS2019); VS2022 is expected to work via the same guards.
- CMake 3.20+, Ninja, and vcpkg for the image libraries.

```bat
:: in a "x64 Native Tools Command Prompt for VS" shell (vcvars already applied)
git clone https://github.com/microsoft/vcpkg
vcpkg bootstrap-vcpkg.bat
vcpkg install libpng libjpeg-turbo libwebp --triplet x64-windows-static

cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_TOOLCHAIN_FILE=<path-to-vcpkg>/scripts/buildsystems/vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build-win -j 6
```

## Model and runtime

Download a pre-packed `.ncxmodel` bundle (see `install.sh` for the Hugging Face
repos and directory layout), then point `model.checkpoint` at it in
`%USERPROFILE%\.config\nimblechonk\config.yaml` (same schema as the Linux
example config). Vision weights are added with
`python tools/ncx_fetch_vision.py --out-dir <model-dir>`.

NVRTC is located via `nvrtc64_*.dll` next to the executable or the `NC_NVRTC`
environment variable (set it to the full DLL path if you have no CUDA toolkit).

```bat
build-win\nimblechonk.exe serve   :: OpenAI API + console on http://127.0.0.1:4001/
```

Set `server.host: "0.0.0.0"` and add a Windows Firewall inbound rule for TCP
4001 if you serve other machines on your LAN.

Under WDDM, `cuMemGetInfo` reports 0 free while several GB of the card are
still free. Once the NVML physical rule is open, the engine reads free VRAM
from NVML instead, so the fast layer-major prefill pass keeps working with
the default config.

## Known limitations

- `tests/t_compact.cpp` is excluded on Windows for now: the binary fast-fails
  during static initialization (pre-`main`, GS stack-cookie) under MSVC for
  reasons not yet root-caused. The product binary is unaffected. The test
  source itself carries the Windows spawn-instead-of-fork harness for when it
  is re-enabled.
- Telemetry reporting and the self-updater shell out to `curl`/`git` via
  `system()`; they degrade gracefully (spool-only / "could not reach GitHub")
  but are not yet native Win32 implementations. `--offline` disables both.
- `tool_choice` in chat completions is not implemented yet (the field is
  ignored); ordinary tool calling (including streaming and parallel calls)
  works.
