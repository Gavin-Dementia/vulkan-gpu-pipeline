# §54. Executable output: `app.exe` directly in `build/bin/`, one per build tree (2026-12-23)

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§53](053-rt-gi-denoise.md)

The Visual Studio generator appends the configuration name to the output
folder, so the exe used to land in `build/bin/Debug/` while `assets/` and
`shaders/compiled/` went to `build/bin/`. The app resolves both relative to
its working directory, so starting it from its own folder aborted (see
[`bugs.md`](bugs.md)), and every doc had to explain the difference.

**Decision.** The `app` target sets `RUNTIME_OUTPUT_DIRECTORY` to
`$<1:${CMAKE_RUNTIME_OUTPUT_DIRECTORY}>`. CMake doesn't append a
configuration folder when the property holds a generator expression, so the
exe is `build/bin/app.exe`. That matches the Ninja tree's `bin/app.exe`.
`VS_DEBUGGER_WORKING_DIRECTORY` points to the same folder, for F5 from the
generated solution.

**Why on the target.** `CMAKE_RUNTIME_OUTPUT_DIRECTORY` is also used at
configure time (`file(MAKE_DIRECTORY)` and the shader and asset paths),
where a generator expression is not evaluated.

**Cost.** Debug and Release share one path, so the last build wins and the
file name doesn't say which it is. To compare configurations, use a second
build tree.

**Not changed.** `out/build/x64-Debug/` is still a separate tree and gets
its own `app.exe` when Visual Studio's "Open Folder" builds it.

**Verification.** Debug build, exit 0; the self-test, started from
`build/bin`, gives the same checksum as before (`0x8965ce179624ce49`,
`hit=1`). `run-app.ps1` started the new exe with RT on and off: init, main
loop and cleanup ran with 0 validation lines. Its resize steps and
screenshots could not run, because the window didn't get the focus (exit 3).
F5 in Visual Studio and a Release build were not tried.
