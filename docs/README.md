# Docs index

Where each kind of information lives. Keeping these in step with the code
is part of every change; see [`guides/dev-workflow.md`](guides/dev-workflow.md) §1.

```
docs/
├── README.md              this index
├── TECHNICAL_NOTES.md     index of the decision log (§1...§N -> decisions/); cited from code
├── guides/                how to work on the project
│   ├── setup.md           requirements, SDK, build, project layout, build problems
│   └── dev-workflow.md    docs rules, git, safe editing, build trees, verification, tools
├── architecture/          how the renderer is built now
│   ├── overview.md        topic map, modules, ownership, dependency graph, frame pipeline
│   ├── ray-tracing.md     ray tracing details (rules stay in overview.md)
│   └── glossary.md        terms (staging buffer, SSBO, compaction, ...)
├── decisions/             why it is built this way (one file per numbered decision)
│   ├── 001-framegraph-dag.md ... NNN-*.md
│   └── bugs.md            bugs encountered and what they taught
├── planning/              what is done, open, and next
│   ├── roadmap.md         what was built, per phase; finished refactor backlog
│   └── open-items.md      what is not done: open items, known simplifications, goals
├── superpowers/           specs/ (tracked) and plans/ (local, git-ignored)
└── assets/                GIFs embedded in the top-level README
```

| Doc | Kind | Rule |
|---|---|---|
| [`guides/`](guides/), [`architecture/`](architecture/), [`../README.md`](../README.md), [`../tools/verify/README.md`](../tools/verify/README.md) | current state | Must match the code at all times; update them in the same change. |
| [`decisions/`](decisions/), [`planning/roadmap.md`](planning/roadmap.md) | history | Record what was true when written. Later changes get a forward note, not a rewrite. |
| [`planning/open-items.md`](planning/open-items.md) | current list | Remove or update an item when it is resolved. |
| `superpowers/plans/` | working files | Ignored by git since the VulkanContext split; the three Phase 24-26 ray-tracing plans were committed before that and stay as snapshots. |

Where to start:
- Building the project: [`guides/setup.md`](guides/setup.md).
- Changing the code: [`guides/dev-workflow.md`](guides/dev-workflow.md),
  then [`architecture/overview.md`](architecture/overview.md).
- "Why is it like this?": [`TECHNICAL_NOTES.md`](TECHNICAL_NOTES.md),
  which has the decisions by topic and by number.

## FrameGraph / render graph

There is no separate render-graph doc (an old render_graph.md stub was
removed). Design rationale:
- §1: a DAG, not a fixed pipeline
- §4: Compute and Graphics as separate stages
- §22: the Shadow stage
- §24: the UI stage
- §48: the RayTracing stage

Look the numbers up in [`TECHNICAL_NOTES.md`](TECHNICAL_NOTES.md). The
current pass layout is in [`architecture/overview.md`](architecture/overview.md)
under **FrameGraph** and **Frame pipeline (as implemented)**, and the
pass-registration pattern is in [`guides/setup.md`](guides/setup.md) §8.
