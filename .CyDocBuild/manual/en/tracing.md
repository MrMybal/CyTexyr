---
id: tracing
title: Debugging and profiling with CyInsightLib
description: Capture CyTexyr operations and worker activity in a shared application session.
section: Reference
order: 11
revision: 1
---

## Enable instrumentation {#build}

`CYTEXYR_TRACE` defaults to OFF. The normal build needs no CyInsightLib headers,
runtime or network access. Instrumentation is independent of optimization; use
Release for representative timing or RelWithDebInfo for debugger symbols.

```sh
cmake -S . -B build/trace -DCYTEXYR_TRACE=ON -DCYTEXYR_BUILD_TESTS=ON
cmake --build build/trace --config RelWithDebInfo
ctest --test-dir build/trace -C RelWithDebInfo --output-on-failure
```

The build reuses an existing `CyInsightLib::CyInsightLib` target, then looks for an
installed CyInsightLib 0.1.1 package. Otherwise it fetches the private repository
at revision `bc844721f2c1be0d037cc506be4f7d0d921329a4` and builds one shared runtime.
Use your ordinary Git credential manager; credentials do not belong in CMake URLs.
The fetched package installs alongside CyTexyr for instrumented consumers.

For offline builds, use `CMAKE_PREFIX_PATH` with an installed package, or set
`FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` to a local checkout of the pinned revision.
The build helper also accepts `python scripts/build.py --trace --tests`.

## Capture a CLI command {#cli}

```sh
cytexyr_cli cook albedo.png albedo.cytex --threads 4 --trace capture.cytrace
```

Add `--trace <path>` after any command. The CLI starts the session before the
operation, joins its workers, closes scopes and stops the session before exiting.
It prints event/drop counts and trace errors to stderr. An unavailable capture
path produces a warning and leaves the texture operation running. A build without
instrumentation rejects the option explicitly. Without this option, no capture
file or active session is created.

Captures contain timing, source locations, metrics and diagnostic messages; keep
them local when working with private assets. `.cytrace` files are excluded from Git.

## Integrate a host application {#host}

The libraries never start sessions or open trace files. Your executable owns the
session and links the same compatible runtime as the instrumented CyTexyr package:

```cmake
find_package(CyTexyr 0.1 CONFIG REQUIRED)
target_link_libraries(app PRIVATE CyTexyr::CyTexyr)
if(CyTexyr_TRACE_ENABLED)
    target_link_libraries(app PRIVATE CyInsightLib::CyInsightLib)
endif()
```

In an instrumented application:

```cpp
#include <CyInsightLib/CyInsight.hpp>
// After constructing the application's control objects:
cyi::Session session;
cyi::Config config;
config.file = "capture.cytrace";
std::string error;
const bool tracing = session.Start(config, error);
// Run your CyTexyr work even if tracing is unavailable.
// Close measured scopes and join all producers before stopping:
if (tracing) session.Stop();
```

Read `session.Read()` from the control/UI thread, outside measured work. Size
`max_threads` and `events_per_thread` for your workload and monitor dropped events.
Use one shared runtime when the process contains DLLs/plugins, matching compiler,
architecture, C++ runtime and configuration. Windows build-tree executables receive
a copy of the same runtime DLL. An installed/fetched runtime is under `bin/` on
Windows or `lib/` on Unix; deploy that compatible runtime with the host.
Do not manage sessions from `DllMain` or a DLL static destructor.

## Available measurements {#events}

Scopes cover image I/O, format/color conversion, mip generation, channel packing,
cubemap conversion, surface/image encoding, `.cytex` writing/reading, container
reads, mip planning and SVT scheduling. Worker batches identify parallel activity.
Metrics include successful read/write bytes, scheduled tasks, mip/tile requests,
input texels, cooked bytes and resident bytes at mip-planning updates. Container
validation failures and CLI failures produce error logs.

Only CyTexyr implementation code is instrumented. Public inline headers, SIMD
inner loops and vendored code are unchanged. A surrounding CyTexyr operation's
duration includes time spent in a called codec; it does not add events inside that
codec. Disabling tracing removes instrumentation and argument evaluation; rebuild
the libraries to remove runtime dependencies from previously instrumented archives.

See the [CyInsightLib integration guide](https://github.com/MrMybal/CyInsightLib/blob/main/docs/Integration.md)
(private repository) for application-wide setup and trace consumption.
