# tools/verify — scripted run + screenshot checks

This repo has no automated test suite. Verification means two things: the
build is clean, and the running app looks and behaves right. These two
scripts make the second part repeatable. They came out of Phase 25's
verification (`docs/TECHNICAL_NOTES.md` §49).

| Script | What it does |
|---|---|
| `run-app.ps1` | Launches `build/bin/Debug/app.exe` from `build/bin`, runs a `;`-separated step list (screenshots, resize, clicks, Shift+clicks for ImGui, key holds, fire), closes the app cleanly and counts validation-layer lines in its stdout. Exit 0 = clean, 1 = validation lines, 2 = crash / no window. |
| `diff-shots.py` | Pixel-compares two screenshots (optionally just the Viewport panel). Exit 0 = identical, 1 = different; `--out` writes an amplified diff image. Needs Pillow. |

Full step syntax and examples are in the header of `run-app.ps1`.

## Recipes

**Zero validation errors, RT on and off:**
```powershell
.\tools\verify\run-app.ps1 -OutDir $env:TEMP\v\rt   -Steps "size:900,600;size:1400,800;shot:frame"
.\tools\verify\run-app.ps1 -OutDir $env:TEMP\v\nort -DisableRt -Steps "size:900,600;size:1400,800;shot:frame"
```

**"Default rendering is unchanged" (pixel-exact A/B):**
```powershell
.\tools\verify\run-app.ps1 -OutDir $env:TEMP\v\before -StartPaused -Steps "shot:frame"
# ...apply the change, cmake --build build --config Debug...
.\tools\verify\run-app.ps1 -OutDir $env:TEMP\v\after  -StartPaused -Steps "shot:frame"
python tools\verify\diff-shots.py $env:TEMP\v\before\frame.png $env:TEMP\v\after\frame.png --viewport
```
`-StartPaused` sets `RENDERER_START_PAUSED=1`, which freezes the grid
spin from the first frame. Without it, two runs never match, because the
spin angle depends on wall-clock time. Don't move the camera or fire
before the shot.

**Simulation A/B (`RENDERER_SIM_SELFTEST=1`):** screenshots can't
cover the projectile/blast/collision path, because it runs on wall-clock
deltaTime. For a change to the CPU simulation (`SceneSimulation`), run
the app with this variable instead: it skips the main loop, runs 240
fixed 1/60 s steps with one scripted projectile, prints one line and
exits. No window interaction is needed, so it also works while the
machine is in use.
```powershell
$env:RENDERER_SIM_SELFTEST = '1'; Push-Location build\bin
.\Debug\app.exe *> $env:TEMP\v\selftest.log; Pop-Location; Remove-Item Env:RENDERER_SIM_SELFTEST
Select-String -Path $env:TEMP\v\selftest.log -Pattern '\[SimSelfTest\]'
# [SimSelfTest] steps=240 hit=1 checksum=0x...
```
The checksum must be identical before and after a refactor
(`hit=1` confirms the projectile actually reached the grid). A change
that is meant to alter the simulation will change it. Don't combine it
with `RENDERER_START_PAUSED=1`: the paused spin changes the checksum.

What it covers: the live positions and velocities, the spin angle and the
projectile's active flag and position after the run. What it doesn't:
the GPU upload of that state (object buffer, cluster spheres, TLAS
instances, light frustum - use screenshots for those), the R-key
`resetInstanceFormation()`, the setters and their clamps, and the
main loop's deltaTime clamp.

**Driving ImGui:** use `uiclick:X,Y` with coordinates measured on a
screenshot of the same window size. It holds Shift, which switches to
cursor mode so ImGui receives the mouse. Coordinates for the default
1296×759 window:

| Target | X,Y |
|---|---|
| "GPU Culling Stats" tab | 1005,41 |
| "Lighting" tab | 1098,41 |
| "RT Debug" tab | 1250,41 |
| Lighting → Shadows combo / "Ray traced" item | 1050,159 / 1050,201 |
| Lighting → Indirect diffuse combo / "Ray traced (1 bounce)" item (Shadows = Shadow map) | 1050,182 / 1050,224 |
| Lighting → "Ground plane" checkbox (RT GI off) / (RT GI on, Shadows = Shadow map) / (`-DisableRt`) | 947,205 / 947,343 / 947,239 |
| Lighting → "Show GI fallback (cyan)" checkbox / "GI rays/pixel" slider left end (RT GI on) | 947,228 / 941,205 |
| Lighting → "Denoise" checkbox / "Reset history" button (RT GI on, Shadows = Shadow map) | 947,251 / 987,320 |
| Lighting → "Denoise view" combo; items Final / Temporal only / Raw / History length / Variance | 1050,274; 1050,298 / 315 / 332 / 349 / 366 |
| GPU Culling Stats → "Ray Tracing" GPU time (read from a shot) | row at y ≈ 648 |
| RT Debug → "Enable RT Debug View" checkbox | 947,67 |
| GPU Culling Stats → LOD1 / LOD2 threshold slider, right end (forces LOD2 everywhere) | 1165,214 / 1165,237 |

The "RT Debug" tab is the active tab at startup. Click the tab you need
before clicking anything inside it.

## Caveats

- The scripts send real mouse and keyboard input and grab the screen.
  Don't use the machine while they run. Before every step the script
  brings the app window to the front and checks that it really is the
  foreground window. Windows refuses focus changes while someone is
  typing or clicking in another app. In that case the script aborts with
  exit code 3 before sending any input or taking a screenshot, so it can
  never click into or capture another window.
- Coordinates assume 100% / DPI-aware physical pixels and the default
  dock layout. Re-measure after UI layout changes.
- RT GI shots are not pixel-stable, even with `-StartPaused`:
  `rtGI.rgen` seeds its bounce directions from the frame counter, which
  keeps running while the scene is paused, so two identical runs differ
  in noise. Check GI runs by exit code and by eye, not with
  `diff-shots.py`. RT shadows and the RT Debug view are stable.
- `key:` holds don't move the camera reliably (the app polls GLFW keys
  only while it has focus). To get LOD2, raise the LOD threshold sliders
  instead of backing the camera off.
