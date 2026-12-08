# Dio File Manager

Dio File Manager is a native Windows file manager in C, built with CMake and MSVC x64 on upstream `yappologistic/CUI`, and ships as a single packed executable under a 299,999-byte working budget with full Persian right-to-left text editing.
Every build, script, and check runs without opening visible console or desktop windows.

## CUI freshness

- Check the CUI pin before starting any feature, UI, or CUI work.
  Run `python tools/update_cui.py --check` to compare `cmake/cui-pin.cmake` with the default branch's `HEAD` at
  `https://github.com/yappologistic/CUI.git`.
  If the pin is stale, run `python tools/update_cui.py` before editing the app.
  If you are offline, stop before editing the app and report `python tools/update_cui.py` as the command to run when access returns.
  Wrong: Add a file menu item and first look at the CUI pin after the edit.
  Right: Check the pin before changing the menu. Update a stale pin first.

- Move CUI only through `python tools/update_cui.py`.
  Pin a verified 40-character commit from `https://github.com/yappologistic/CUI.git`.
  Never edit `cmake/cui-pin.cmake` by hand or set `DFM_CUI_REPOSITORY` to a fork.
  Keep the right-to-left shaping guard in `CMakeLists.txt` and the Persian smoke check in `tests/use/persian_input_smoke.py`.
  Wrong: Point the pin at a fork and remove the shaping check to let it build.
  Right: Use the updater with an upstream commit and keep both checks intact.

## Executable size budget

- Weigh the packed byte cost in every feature design.
  Use the working budget `MAX_BYTES=299999` in `CMakeLists.txt`, enforced by `cmake/size_check.cmake`.
  Try smaller implementations first. Reuse existing Win32 and CUI primitives, keep `/Gw` so unused data can be stripped,
  and use `tools/subset_lucide.py` when adding icons.
  Keep the packed build and its size check in use. Never raise `MAX_BYTES`, bypass `cmake/pack_exe.cmake`,
  or weaken `cmake/size_check.cmake` to make a build pass on your own.
  When no viable smaller design remains, ask the maintainer to decide whether to change the budget.
  Give the measured packed byte increase, what added the bytes, and the smaller designs you tried.
  Wrong: Enable all bundled fonts and increase `MAX_BYTES` until the build passes.
  Right: Try smaller font fallbacks first. If none works, measure the packed increase and ask before changing the budget.

## Build, isolation and documentation

- Keep temporary build and test files under `.agent-work/<task>/`.
  Use `CREATE_NO_WINDOW` or `-WindowStyle Hidden` for child console processes.
  Run windowed checks on a hidden desktop with `APPDATA` redirected into the task folder.
  Never move the physical cursor or overwrite `%LOCALAPPDATA%\Programs\Dio File Manager` during automated checks.

- Read `docs/architecture.md` when changing the build, dependencies, or the boundary between the app and Windows.
- Read `docs/design.md` when changing the interface or how a user action works.
- Read `tests/README.md` when choosing or running checks for a change.
