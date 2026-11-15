# Task 15 report: CI

Commit: ci: build and test engine on Windows (adds .github/workflows/engine.yml). Pushed phase0 to origin.

## Local Release verification
`cmake --preset windows-x64-release -S engine`, build (141 steps), ctest: 145/145 pass, 1 skipped (RtlSdrSource.LiveReceives, no hw).
`scripts/check-no-imgui.ps1 -Preset windows-x64-release`: OK (33 files). Script was already parametrized (-Preset/-BuildDir).
No Release-only problems appeared (libvolk / rtlsdr-config PThreads4W fine in the existing tree).

## Workflow
windows-2025, ilammy/msvc-dev-cmd@v1, lukka/run-vcpkg@v11 (commit = builtin-baseline, doNotCache),
vcpkg binary cache via `files` provider + actions/cache@v4 (x-gha avoided: GHA cache v1 backend retired),
configure/build/ctest/check-no-imgui, stage + upload-artifact@v4 `zeesdr-engine-<sha>` (zeesdr-cli.exe, DLLs excluding gtest*, modules/).
permissions contents: read; concurrency cancel-in-progress per ref. Triggers: push main+phase0, PR to main.
Action SHA pinning noted as TODO in the file.

## CI runs
1. https://github.com/TheZeekA/ZeeSDR/actions/runs/43705883225 : cold vcpkg build ~15 min. Configure, Build, Test, check-no-imgui, Stage all SUCCESS.
   Only `actions/upload-artifact` failed: "Failed to CreateArtifact: Artifact storage quota has been hit ... recalculated every 6-12 hours".
   Repo has 0 artifacts and 0 caches; the quota is account-level billing, not fixable in the workflow.
   Because the job failed, the post-step cache save was skipped, so the binary cache is not yet populated.

## Remaining
Re-run (`gh run rerun 43705883225`) after the quota resets (6-12h) to get a fully green run and populate the cache; or clear Actions storage / raise the spending limit.
Runner uses VS 18 / MSVC 14.51 (local is 14.44); built and tested fine.

## Follow-up (coordinator ruling)
Upload step now continue-on-error + retention-days 3 + ::warning:: step; vcpkg cache split into restore + save (if: always(), run_id-unique key).
2. https://github.com/TheZeekA/ZeeSDR/actions/runs/43707225697 : FAILED in Test: FftRing.ConcurrentReaderWriter flaked (writer finished in 5ms before the reader thread was scheduled, good==0). Cache save still ran (success).
   Fix: test waits (bounded 2s) for the reader to observe a good frame before signalling done (commit "test: make FftRing concurrent test deterministic on slow runners"). engine/core/src/dsp untouched.
3. https://github.com/TheZeekA/ZeeSDR/actions/runs/43708326928 : SUCCESS (conclusion success).
