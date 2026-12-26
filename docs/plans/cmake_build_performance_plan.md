# CMake build performance plan

Implementation report for 26 December 2026.  All seven phases are implemented.  Validation on hosted runners and
an eight-core comparison with the original workstation remain outstanding.

## Implementation

- [x] 1. Remove module ordering that the linker and header generators do not need.  Keep the executable's runtime
  prerequisites and expose `required_mods` for developers.  Allow the build presets to use parallel jobs.
- [x] 2. Share seven static WebRTC protocol libraries across the module, tests and optional browser probe.
  Compile fuzz inputs directly for instrumentation.  Only register browser targets when the prerequisites exist.
- [x] 3. Refresh the Origo version and Tiri commit constant together.  The parser and bytecode consumers include
  a stable declaration.  A checkout changes the small generated implementation.
- [x] 4. Use CMake targets for the non-MSVC JIT archive and its host tools.  Keep VM assembly generation separate.
  Pass compilers and launchers to zlib, libjpeg-turbo and libffi.  Respect `UNIT_TESTS` and `BUILD_DEFS`.
- [x] 5. Batch Filter classes and tests separately, plus Scintilla and Lexilla support sources.  Leave conflicting
  sources and individual lexers separate.  Precompile common Core and Tiri headers.  Make precompilation optional
  and disable it by default for Document and XQuery.  Move AVX2 intrinsics out of baseline SIMD and pixel headers.
- [x] 6. Prefer mold, lld or gold on supported Debug and FastBuild toolchains and offer split DWARF.  Configure
  Ninja with ccache on Linux CI and sccache on Windows CI.  Keep existing local generators usable.
- [x] 7. Cache Playwright discovery, make Tiri manual targets opt-in, stop polling LSP XML files and use CTest
  registration without the CDash targets.

See [the build guide](../../AGENTS.md) for options and commands.

## Measurements

The supplied baseline used eight cores and GNU Make.  The Linux validation environment had four CPUs, GCC 14.2,
CMake 3.31 and Ninja, with audio and X11 disabled.  Other build and test jobs shared those CPUs.  Compare the
work counts directly.  Wall times describe this run only.

| Work | Before | After |
| --- | ---: | ---: |
| WebRTC compile commands, including support code | 159 | 49 |
| Compilations of `stun.cpp` | 14 | 1 |
| Filter compile commands | 82 | 33 |
| Scintilla compile commands | 69 | 31 |
| WebRTC object volume | 180.6 MiB | 51.5 MiB |
| Filter object volume | 540.8 MiB | 373.0 MiB |
| Active precompiled headers | 971 MiB | 790.5 MiB |
| Lines after preprocessing `simd.h` with GCC and SSE4.2 | 40,929 | 4,007 |

Compile command counts come from the same modular tree before and after the changes.  They include precompiled
headers.  The object volume and precompiled header baselines come from the supplied plan.  The 110 fewer WebRTC
commands include 109 duplicates and the optional probe entry point.

| Modular Debug operation | Elapsed | Result |
| --- | ---: | --- |
| No changes | 0.318 s | No compilation or linking |
| Simulated revision change | 18.685 s | Compiled only `tiri_build_identity.cpp` and `origo.cpp` |
| Touch `filter_params.cpp` | 34.481 s | One compilation plus linking |
| Touch `tiri_colour.cpp` | 24.162 s | One compilation plus linking |
| Touch `stun.cpp` | 41.530 s | One compilation plus dependent links |

The revision test temporarily changed Git's abbreviation length for one build and restored the normal identity.
The existing modular tree was partially built, so it supplied no clean timing baseline.

### Local CI cache experiment

Forced repeat compilations by switching the launcher between `ccache` and its absolute path with ccache 4.11.3.
The same FastBuild Core target had 8/26 warm hits in 172.378 s with precompiled headers and 25/25 in 3.684 s
without them.  The browser probe and dependencies had 27/27 warm hits in 2.585 s.  The CI preset therefore disables
precompilation.  These are local samples.  Both workflows report cache statistics for hosted measurements.

## Verification

- Clean static Debug configuration took 3.457 s.  The first build and install took 31 min 53 s, including
  time shared with other jobs.  Dependency source archives were already available.  A subsequent reconfiguration
  exposed Ninja following compiler dependency files back to the IDL generators.  With the fix applied, a repeat
  build and install succeeded and the next no-op took 0.307 s.
- Modular and static Origo reported version `2026.2.23`, revision `work:b31f3f227` and build type Debug.
  Each suite passed all 34 WebRTC, 24 Filter (including 12 visual groups) and 144 Tiri tests.
- Built Filter and Scintilla separately with Unix Makefiles and `KOTUKU_UNITY_BUILD=OFF`.  Also compiled
  representative Filter and Vector sources without precompilation and verified split DWARF output.
- Tested `agents-headers` after touching TDL inputs in an isolated source copy.  With `BUILD_DEFS=ON`,
  the Ninja graphs for install and header generation both contained 31 IDL commands.  With it off, install
  contained zero and the explicit header target retained all 31.  Normal builds use the checked-in files.
- Built the Linux CI FastBuild JIT archive and the optional WebRTC probe with Playwright and Chromium available.
  Confirmed the probe is absent from the default builds without Playwright.  Checked launcher propagation
  in all three external project caches.  All 15 CI helper tests passed and both workflow files parsed.
- The Windows workflow was absent in this checkout.  Added a Ninja and MSVC x64 Release build with sccache
  statistics and installed smoke tests.  Windows, MinGW, ARM64 and hosted CI were unavailable locally.

### Test outcomes

| Debug preset | First pass | After serial reruns |
| --- | ---: | ---: |
| `agents` | 404/413 | 408/413 |
| `debug-static` | 407/414 | 410/414 |

Both builds still failed `http`, `network_dns_parallel`, `network_client_server` and `network_ssl`.
The logs show remote connection refusals or timeouts, reverse lookup failure and a test address disconnecting
before the expected timeout.  The modular build also timed out in `network_server_io`.  No tests were disabled.
The Scintilla caret comparison and WebSocket test passed on rerun.  The modular OAuth2 test also passed on rerun.
Initialising the pinned Tiri documentation submodule supplied the missing font for `vector_text_wrap`.

After the IDL dependency fix, the modular reinstall left the tracked generated files unchanged and the next
no-op took 0.255 s.  A focused rerun passed all 41 selected WebRTC, Filter and Tiri cases and reproduced the
five network failures.
