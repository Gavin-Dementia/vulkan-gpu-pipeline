# Development workflow

How to work on this repo: building, verifying, editing safely, committing,
keeping the docs current, and which code-analysis tool answers which
question. `CLAUDE.md` links here; this file holds the details.

Last checked against the repo: 2026-12-23.

---

## 1. Docs come first

Docs are part of the change, not a follow-up. The repo has drifted from
its docs before (`TECHNICAL_NOTES.md` §15), and finding that drift was
work of its own.

- **Which doc gets what:** [`docs/README.md`](../README.md) has the
  folder layout and says which docs are "current state" (must always
  match the code) and which are "history" (only ever get forward notes).
- **Same piece of work:** a code change that alters architecture, file
  layout, behavior or a procedure updates the affected docs
  (`docs/architecture/`, `docs/guides/`, `docs/planning/`, a new
  decision in `docs/decisions/`) in the same commit series.
- **New lessons:** a procedure or tooling lesson (a build trap, a
  verification quirk) goes into this file, not only into a commit
  message or an assistant's memory.
- **Decisions** are numbered (§1, §2, ...); numbers are never reused or
  renumbered, because source comments cite them as
  `TECHNICAL_NOTES.md §N`. Each one is its own file,
  `docs/decisions/NNN-short-slug.md`, and `docs/TECHNICAL_NOTES.md` is
  the index that maps numbers to files. To add one, follow "Adding a
  decision" in that index. A later change to an old decision gets a
  short forward note in the old file; don't rewrite history.
- **Placement:** how-to goes in `guides/`, the current design in
  `architecture/`, rationale in `decisions/`, and done/open/next in
  `planning/`. Don't put new docs loose in `docs/`.
- **Architecture topics:** the topic map at the top of
  [`overview.md`](../architecture/overview.md) is the only place that says
  which files belong to which topic and where its details are. Update its
  row when you add, move or rename a module. Topic names are fixed and
  carry no phase number. Source comments cite `overview.md` and the topic
  name, not a detail page. When a topic moves to its own page, the rules
  that break rendering if ignored stay in `overview.md`.
- **Before changing a source file or shader**, run `/doc-sort where <path>`
  (several paths at once is fine), read the sections it prints and stop
  there. It looks the path up in the topic map; without the plugin, find the
  file in that table yourself (the closest path wins). `FrameRenderer.cpp`
  and `VulkanContext.*` mix many topics, so also look up the topic you are
  changing by name, e.g. `/doc-sort where "Shadow mapping"`.
- **After adding, moving or renaming:** list a new document in
  `docs/README.md`. Give a new source file a topic; the doc-sort check with
  `--unlisted` shows files without one. After a move or rename, change the
  old path everywhere `.doc-sort.toml` names it: the document kinds,
  `ignore`, `allow_missing`, `map` and `many_topics`.
- **Naming:** lowercase-hyphenated file names (`dev-workflow.md`,
  `open-items.md`). Exceptions: `README.md`, `CLAUDE.md`, and
  `TECHNICAL_NOTES.md`, whose name and location are pinned by the
  citations in about 45 source files.
- **Moving a doc:** update every path that names it, in the source
  comments (`grep -rn <name> src include shaders tools`) as well as in
  the docs, and re-run the reference check.
- **Reference check:** `python tools/docs/check_doc_refs.py` lists every
  backticked file path and `Class::member` in the tracked `.md` files
  that no longer exists in the code. Historical text (`decisions/`, the
  roadmap phases, plans) legitimately names removed things. A hit in a
  current-state doc (`architecture/`, `guides/`, `README.md`) is drift
  and needs fixing. `/doc-sort check` also finds links to missing sections,
  docs that nothing leads to, and overlong docs. Without the plugin, open
  the links you touched.

## 2. Git

- **Every commit and every push needs the user's explicit approval**,
  each time. Approval for one does not carry over to the next. "Implement
  it" approves the code change, not the commit.
- **Before every push**, check all `.md` files for accuracy and
  timeliness (§1, including `check_doc_refs.py`).
- **The working tree often holds the user's own uncommitted edits.**
  Stage only your own changes, by path or by hunk. For a file that
  contains both, apply a filtered patch with `git apply --cached`
  instead of `git add`.
- Commit messages: `type: summary` (`feat`, `fix`, `refactor`, `docs`,
  `chore`). The body says why, and how the change was verified.

## 3. Editing files safely (CRLF + code page 950)

Working-copy sources are CRLF (`core.autocrlf=true`; the index is LF).
MSVC compiles with code page 950, and some comments end in a full-width
character such as `）`. If such a line ends in a bare LF, MSVC swallows
the newline and the next line becomes part of the comment. The symptom
is a nonsense error on unchanged code; it was seen as
`C2065: 'i': undeclared identifier` at `FrameRenderer.cpp:50`.

- Edit with an editor or tool that keeps CRLF. Never `sed -i` (Git Bash
  rewrites the file as LF).
- After editing, `git ls-files --eol <files>` must show `w/crlf`. Convert
  any `w/lf` back.
- The `C4819` warnings ("character that cannot be represented in code
  page 950") come from existing comments. They are harmless.

## 4. Building

`CMakeLists.txt` uses **explicit source lists**, grouped as
`set(<SUBSYSTEM>_SRC ...)`. A new `.cpp` has to be added to its list;
moving a file means moving its list entry.

There are two build trees, and they can differ:

| Tree | Generator | Who uses it | Exe |
|---|---|---|---|
| `build/` | Visual Studio (multi-config) | command-line / assistant builds, `tools/verify` | `build/bin/app.exe` |
| `out/build/x64-Debug/` | Ninja (VS "Open Folder") | the user in Visual Studio; code_tograph reads its `compile_commands.json` | `out/build/x64-Debug/bin/app.exe` |

- Command-line build: `cmake --build build --config Debug`.
- `app.exe` sits next to `assets/` and `shaders/` in both trees. In `build/`,
  Debug and Release write to the same `app.exe`, so the last build wins
  (`TECHNICAL_NOTES.md` §54).
- The asset copy only adds and overwrites. After removing or renaming a file
  in `assets/`, delete the old copy from each tree's `bin/assets/` by hand.
- **A visual report from the running app may come from a stale exe.**
  Check which exe is running (`Get-Process app | Select Path`) and its
  timestamp against the latest commit before diagnosing.
- **Never run a plain `cmake out/build/x64-Debug` from a normal shell.**
  Ninja and `cl.exe` are only on PATH inside VS's developer environment
  (VS is installed at `D:\VS`). Without it, the configure fails but still
  rewrites `CMakeCache.txt` with an empty `CMAKE_BUILD_TYPE` and empty
  `CMAKE_CXX_FLAGS`. Later builds then silently lose
  `/EHsc /Zi /Od /RTC1`, and reconfiguring on top of that cache does not
  bring them back. To regenerate this tree (e.g. after moving files, so
  code_tograph sees the new paths), run a `.bat` through `cmd /c`:

  ```bat
  set PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%
  call "D:\VS\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 9
  cd /d D:\RendererPipeline
  "D:\VS\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -G Ninja -S . -B out\build\x64-Debug ^
    -DCMAKE_BUILD_TYPE:STRING=Debug -DCMAKE_INSTALL_PREFIX:PATH=D:/RendererPipeline/out/install/x64-debug ^
    -DCMAKE_C_COMPILER:FILEPATH=cl.exe -DCMAKE_CXX_COMPILER:FILEPATH=cl.exe ^
    -DCMAKE_MAKE_PROGRAM=D:\VS\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe
  ```

  Afterwards the `FLAGS =` lines in `build.ninja` must start with
  `/DWIN32 /D_WINDOWS /EHsc /Zi /Ob0 /Od /RTC1`. If they don't, delete
  `CMakeCache.txt` and `CMakeFiles/` (VS's "Delete Cache and
  Reconfigure") and run it again.

## 5. Verifying a change

There is no lint config and no unit-test suite. A change counts as
verified when it builds cleanly and the running app looks and behaves
correctly. Culling, LOD, lighting and collision can only be judged
visually. Pick the checks that match the change:

| Change | Check |
|---|---|
| Any code change | Clean build |
| Object lifetimes, init/cleanup order, descriptors, barriers | `tools/verify/run-app.ps1` with RT on and with `-DisableRt`: 0 validation lines |
| Rendering should be unchanged (refactor) | Pixel A/B: `run-app.ps1 -StartPaused` before and after, then `diff-shots.py` |
| CPU simulation (`SceneSimulation`) | `RENDERER_SIM_SELFTEST=1`; the checksum must not change (currently `0x8965ce179624ce49`, `hit=1`) |
| Resize paths | `run-app.ps1` steps `size:900,600;size:1400,800` |

Recipes, step syntax and ImGui click coordinates are in
[`tools/verify/README.md`](../../tools/verify/README.md).

Things that break verification runs:
- **The machine has to be idle.** The scripts send real input. If
  Windows refuses the focus change, they abort with exit 3 before
  sending anything. The app still runs init, the main loop and cleanup,
  so the validation-line count in `run.log` is still valid.
- **Display sleep:** the display turns off after 300 s idle. Shots then
  come out blank white, and later runs abort with exit 3. Wake the
  screen first, keep it awake
  (`SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED)`), and
  check that the shots are not blank before using them as a baseline.
- **stdout is fully buffered** when redirected to a file or pipe, so a
  force-killed run can leave an empty log even after a successful start.
- **RT GI shots are not pixel-stable**, even paused (the noise seed
  follows the frame counter). Judge them by exit code and by eye. Since
  Phase 27 the denoised Final view is smooth, but it still isn't
  bit-stable from run to run.
- The self-test needs no window, so it also works while the machine is
  in use.

If a check could not be run, say so in the commit message and in the
relevant decision file (`docs/decisions/`).

## 6. Code conventions worth knowing before editing

- Every `HOST_VISIBLE` buffer is also created `HOST_COHERENT` and
  persistently mapped by `VulkanBuffer`. Don't add a `HOST_VISIBLE`-only
  buffer without handling flushes.
- Folder roles: `app/` is the top of the program, `core/` holds the
  Vulkan-free building blocks, `ui/` holds ImGui, and `vulkan/` holds the
  renderer. `VulkanContext` owns the long-lived Vulkan objects;
  `FrameRenderer` owns the per-frame state, the FrameGraph passes and
  the UI. Details are in `docs/architecture/overview.md`; folder-to-folder calls are
  in `code-tograph-query modules`.

## 7. Code questions: code_tograph vs graphify

Both are used here; their files are local and git-ignored
(`.code_tograph.toml`, `graphify-out/`). Split by the question:

- **code_tograph** (`/code-tograph`, compiler-resolved, reads the local
  code):
  - who calls X, what X calls and in which order, the call path A -> B,
    what a change to X affects;
  - which folder calls which and how often (`modules`);
  - what changed since the last build or a git ref (`changes`);
  - which C++ loads a shader, which code implements a formula, unused
    functions.
- **graphify:** what the project or a subsystem does, its design and
  concepts, why it is built this way, docs and notes.
- **Graphify connector (MCP):** only for other repositories, or when
  the pushed GitHub state is what matters.

For "explain the architecture", read `docs/architecture/overview.md` and use graphify.
Add `code-tograph-query modules` only for exact folder-to-folder
dependencies.

code_tograph reads `out/build/x64-Debug/compile_commands.json`. After
files are added or moved, regenerate that tree (§4) before
`code-tograph build`, or the graph keeps the old paths. Its `unused`
list is reliable (all 19 hits were confirmed in `TECHNICAL_NOTES.md`
§52), but calls through function pointers or `std::function` are
invisible to it. The FrameGraph passes are covered by the `[[dispatch]]`
rules in the settings below.

**Settings file.** `.code_tograph.toml` sits at the repo root. It is
git-ignored because its vault path is different on every machine. On a
new machine, create it from this template and set `vault` to any folder
outside the repo (it is created if missing):

```toml
build_dir = "out/build/x64-Debug"   # needs compile_commands.json (Ninja; see §4)
vault     = "D:/RendererPipeline-vault"
glsl      = ["shaders"]

# std::function passes: FrameGraph::addPass stores them, the execute* functions
# run the ones whose RGPass::stage matches (inferred "via registry" edges)
[[dispatch]]
registrar = "FrameGraph::addPass"
untagged  = "PassStage::Graphics"   # RGPass::stage defaults to Graphics
[dispatch.dispatcher]
"FrameGraph::executeGraphics"   = "PassStage::Graphics"
"FrameGraph::executeCompute"    = "PassStage::Compute"
"FrameGraph::executeRayTracing" = "PassStage::RayTracing"
"FrameGraph::executeShadow"     = "PassStage::Shadow"
"FrameGraph::executeUI"         = "PassStage::UI"
```

If `PassStage` gains a value or a new `FrameGraph::execute*` function
appears, add it to `[dispatch.dispatcher]`. Without that line, the
passes of the new stage show no "may run" edges in the graph.
