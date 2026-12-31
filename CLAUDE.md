# CLAUDE.md

Guidance for Claude Code in this repository. Kept short on purpose; the
details live in the docs linked below.

## Read first

- **`docs/README.md`**: which doc holds what. Start here.
- **`docs/guides/dev-workflow.md`**: how to build, verify, edit safely,
  commit, and keep the docs current. Read it before building, verifying
  or committing.
- **`docs/architecture/overview.md`**: before changing source files or
  shaders, run `/doc-sort where <paths>` and read the sections it prints.
  Read the whole file only for a change to the overall structure.
  `FrameRenderer.cpp` and `VulkanContext.cpp` mix many topics: when you
  change them, also look up the topic by name, e.g.
  `/doc-sort where "Shadow mapping"`.

## Rules

1. **Docs come first.** A change isn't done until the docs it affects
   are updated: `docs/architecture/`, `docs/guides/`, `docs/planning/`,
   and a new decision file in `docs/decisions/` (indexed in
   `docs/TECHNICAL_NOTES.md`). A new procedure or tooling lesson goes
   into `docs/guides/dev-workflow.md`, and this file stays short.
2. **Every git commit and every git push needs the user's explicit
   approval, each time.**
3. **Before every push**, check all `.md` files for accuracy and
   timeliness, including `python tools/docs/check_doc_refs.py`.
4. **Never `sed -i` source files.** CRLF plus code page 950 breaks MSVC
   (`docs/guides/dev-workflow.md` §3).
5. **Never run a plain `cmake` on `out/build/x64-Debug`.** It wipes that
   tree's compiler flags (`docs/guides/dev-workflow.md` §4).
6. A new `.cpp` must be added to its explicit source list in
   `CMakeLists.txt`.
7. Verification means a clean build plus the running app
   (`tools/verify/`). There is no test suite. If a check could not be
   run, say so.

## Code questions

- **code_tograph** (`/code-tograph`) answers call-structure facts:
  callers/callees, call paths, impact, `modules`, `changes`, shader
  loading, formulas, unused functions.
- **graphify** answers questions about purpose, design and concepts.

The full split is in `docs/guides/dev-workflow.md` §7.
