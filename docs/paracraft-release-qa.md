# Paracraft release QA

Use a clean application profile to validate the new-player journey, then run the existing native regression suite against the same release candidate. The offline macOS smoke batch exercises first launch, language selection, blank sign-in feedback, graphics controls, local terrain selection, blank-name feedback, world entry, minimap zoom, inventory categories, the hotbar, settings, local save and reopening. It attempts right-click block placement and records the visible outcome.

## Reproduce the macOS smoke run

1. Build the candidate in the canonical `build/mac` directory with `./build_linux.sh client`. Keep the candidate's ParaWorld assets in the sibling checkout, or set `PARAWORLD_ROOT`.
2. Run `tests/paracraft/launch-mac.sh`. It stages the canonical app, launches it under a unique macOS bundle ID and prints a new run directory with its own writable profile. Set `QA_RENDERER=opengl` for the separate OpenGL variant. The harness uses the local developer asset tree and skips the updater. Inspect the run log for the packaged asset fallback path.
3. In the first call to the Codex Computer Use REPL, bind the full app path. Keep the window in the foreground at its default 1280 × 720 content resolution. The tested setup captures a 2560 × 1504 window including the title bar. The replay uses screenshot-pixel coordinates and expects a fresh Simplified Chinese welcome screen.

   ```javascript
   var app = await cua.getApp('<run-directory>/Paracraft QA.app');
   ```

4. Load the replay module and step through its slices in order, using one Computer Use call per slice. A slice records each checkpoint independently and returns its elapsed time. If a tool call is interrupted, inspect the current screen and the existing checkpoint files before continuing. Relaunch with a fresh profile if the current state cannot be established.

   ```javascript
   var suite = await import('<absolute-repo-path>/tests/paracraft/smoke.mjs');
   var smoke = suite.createSmoke(app, '<run-directory>');
   nodeRepl.write(suite.replay);
   // Run one slice per tool call, advancing the index each time.
   nodeRepl.write(await smoke.run(...suite.replay[0]));
   ```

5. Generate the HTML report. The report contains its WebP screenshots and can be opened as a single file. Report generation needs Node.js, Swift/Vision on macOS and Python with Pillow and WebP support.

   ```bash
   swiftc tests/paracraft/ocr.swift -o build/paracraft-qa/ocr
   python3 tests/paracraft/report.py <run-directory> \
       --ocr build/paracraft-qa/ocr --output build/paracraft-qa/report.html
   ```

The report checks accessibility window titles, OCR text, inventory selection color and hotbar content. Verify review cases from their images. A manual review file maps case IDs to objects such as `{"status":"Pass","note":"The world name field visibly reads qa."}`. Pass it with `--review`. With `--gate`, report generation still writes the HTML and exits nonzero for any case that did not pass.

### Timing

On a disposable rehearsal instance, run `smoke.benchmark(['separate','combined','combined','separate'])` and repeat in reverse order on the same settled screen. Pass that run's `benchmark.json` to the report using `--benchmark`. This measures capture overhead. Checkpoint times also include UI input and intentionally exclude time between tool calls, app startup and report generation. Compare repeated runs on the same machine, asset set and renderer. Keep separate baselines for cold startup, world creation, and reopening an existing local world.

## Release gates and next batches

| Batch | Required observable outcome |
| --- | --- |
| Fresh profile and world | Welcome opens with blank fields. Blank submissions show feedback. A named local world loads its avatar, terrain, minimap and editing controls. |
| Edit and persistence | Place a high-contrast block, break it, undo, redo, save, exit and reopen. Match the block to an agreed spawn-camera view after reload. Verify basic movement, jump, camera drag and edit/play state. |
| Code, commands and logic | Execute a saved code block that moves an actor and a command block that changes world time. Verify command failure feedback, stop and rerun. Trigger a saved lever or rail circuit and observe its output. |
| Movie and audio | Play a saved actor-and-camera sequence, scrub to its middle and verify an audio cue on the selected device. Record a short motion clip for this batch. |
| Assets and world management | Search by block ID and name, import and place a fixed model, save and reuse a template, apply a texture pack, export a local world and reimport it with content intact. Verify rename, Save As and backup restore on fixtures. |
| Environment and interaction | Use seeded worlds to verify at least one weather transition, lighting/time control, collision, a physics contraption, and keyboard, mouse and trackpad control. |
| Account, cloud and multiplayer | Use dedicated QA accounts and private fixtures. Verify sign-in/recovery, project discovery, upload/update, reopen from cloud, a two-client join and change propagation, and reconnect. |
| Installer, renderers and platforms | Verify package install/update, URL launch, macOS Metal/OpenGL, Windows shipping renderer, WebGL2 local storage across reload, and mobile touch/background/resume on supported devices. |
| Accessibility and localization | Verify all supported languages, keyboard focus, CJK editing, UI scale and small-window layouts. |

Run the core offline journey for each candidate. Run the remaining high-priority batches before release, or record the affected platform, missing dependencies, and the specific case still open. An inventory or settings screenshot covers the interaction shown. Playback, code execution, simulation and persistence need their own result checks.

## Native regressions and source coverage

```bash
ctest --test-dir build/mac --output-on-failure --timeout 60 --parallel 4 \
    >build/paracraft-qa/ctest.log 2>&1
```

Pass the log to the report with `--ctest-log`. Report CTest execution counts, user-journey outcomes, and source coverage as separate measures. Source coverage needs an instrumented build and a graceful exit from the app so Clang flushes its counters.

For a macOS coverage build, preserve the existing canonical CMake flag values and append `-fprofile-instr-generate -fcoverage-mapping` to the C and C++ compiler flags and `-fprofile-instr-generate` to the relevant linker flags. Rebuild the candidate and regression targets. The QA launcher passes a distinct `LLVM_PROFILE_FILE` into the process by default. Run CTest with an absolute pattern such as `LLVM_PROFILE_FILE=/absolute/path/ctest-%m-%p.profraw`. Merge profiles with `xcrun llvm-profdata merge -sparse`, then use `xcrun llvm-cov report` with the instrumented Paracraft executable and `-object` for each contributing binary. Define exclusions for generated and vendor files and retain per-directory line and branch counts. Collect Lua execution separately from the ParaWorld checkout using an instrumented Lua runner, and measure JavaScript separately on the web target. Restore the saved CMake configuration after collecting coverage.

The final macOS smoke run used the pre-existing v1.2.175 developer build on Apple M3 Pro with Metal. Engine and ParaWorld checkouts had local changes. The runtime also loaded resource archives from the installed Paracraft app in /Applications. The final report records the result of the tested build, while the account, platform, installer and remaining editor gates still require their recorded outcomes.
