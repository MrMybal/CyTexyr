---
id: installation
title: Build and install
description: Build the C++ library, install its CMake package and link a consumer.
section: Getting started
parent: overview
order: 1
revision: 2
---

## Requirements {#requirements}

Use CMake 3.24+, a C++20 compiler and Python 3 for the helper scripts. Windows
presets use Visual Studio 2022 with the C++ workload. Portable presets use Ninja
and a suitable GCC/Clang toolchain. Image/encoder dependencies are vendored;
the default build downloads nothing. Optional [tracing](doc:tracing#build) may
fetch the private CyInsightLib repository. Reading this manual needs no Node.js.

## Build from source {#build}

```sh
git clone https://github.com/MrMybal/CyTexyr.git
cd CyTexyr
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --preset windows-x64-tests
cmake --install build/windows-x64-tests --config Release --prefix build/install
```

This builds the libraries, CLI, examples and tests, then installs under
`build/install`. On Linux/macOS substitute `portable-tests` in the configure,
build and test commands, and use `build/portable-tests` for installation.
These presets require validation on your target platform.

The Python helper locates CMake in common Windows installations:

```sh
python scripts/build.py --tests --examples --config Release --install build/install
```

## Select build options {#options}

| Option | Default | Effect |
| --- | --- | --- |
| `CYTEXYR_BUILD_CLI` | ON | Build `cytexyr_cli` |
| `CYTEXYR_BUILD_TESTS` | OFF | Build regression and contract tests |
| `CYTEXYR_BUILD_EXAMPLES` | OFF | Build the four integration examples |
| `CYTEXYR_BUILD_MEASUREMENTS` | OFF | Build performance measurements |
| `CYTEXYR_ENABLE_SIMD` | ON | Compile CPU-specific kernels with runtime dispatch |
| `CYTEXYR_ENABLE_AVX512` / `CYTEXYR_ENABLE_SVE` | ON | Permit these optional backends on applicable targets |
| `CYTEXYR_ENABLE_ASTC` | OFF | Compile the Apache-2.0 ASTC backend |
| `CYTEXYR_SANITIZE_ADDRESS` | OFF | Enable compiler sanitizers |
| `CYTEXYR_TRACE` | OFF | Instrument CyTexyr using a common CyInsightLib runtime |

Pass options as `-DOPTION=ON` or `-DOPTION=OFF` during configuration. The
`windows-x64-scalar` and `windows-x64-astc` presets provide common alternatives.
Android ARM64 uses `scripts/build_android.py` and the supplied NDK toolchain.

## Link a consumer {#consume}

```cmake
cmake_minimum_required(VERSION 3.24)
project(TextureConsumer LANGUAGES CXX)
find_package(CyTexyr 0.1 CONFIG REQUIRED)
add_executable(texture_tool main.cpp)
target_link_libraries(texture_tool PRIVATE CyTexyr::CyTexyr)
```

Configure the consumer with `-DCMAKE_PREFIX_PATH=<install-prefix>` using your
actual installation directory. For a runtime-only executable, replace the linked
target with `CyTexyr::Runtime`. Debug libraries have a `d` postfix.

The package exports `CyTexyr_INCLUDE_DIR`, `CyTexyr_SHARED_HEADERS_DIR`,
`CyTexyr_SHADERS_DIR` and `CyTexyr_ASTC_ENABLED`. Headers go under `include/`,
libraries under `lib/`, the CLI under `bin/`, and documentation, shaders and notices
under `share/CyTexyr/`. Keep `Documentation/` complete when redistributing the manual.
