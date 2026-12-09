"""List references in the tracked .md files that no longer match the code.

Checks two kinds of backticked references:
  - file paths (`src/...`, `include/...`, `shaders/...`, `tools/...`,
    `docs/...`, `assets/...`, or a bare file name such as `Frustum.h`)
  - C++ members written as `Class::member`

A path counts as found if git tracks it, it exists on disk, or (for a bare
name) some tracked or third_party file has that name. A `Class::member`
counts as found if both names appear somewhere in src/, include/, shaders/
or tools/.

This is a drift finder, not a linter: historical text (the decision log
in TECHNICAL_NOTES.md, roadmap phases, plans) legitimately names things
that were later removed. A hit in a description of the current state
(docs/architecture/overview.md, docs/guides/setup.md, README.md, docs/guides/dev-workflow.md) needs fixing.

Usage (from the repo root):  python tools/docs/check_doc_refs.py
Exit code: 0 = nothing found, 1 = references listed.
"""
import collections
import os
import re
import subprocess
import sys


def git_files(*args):
    return subprocess.check_output(["git", "ls-files", *args], text=True).split("\n")


def main():
    root = subprocess.check_output(["git", "rev-parse", "--show-toplevel"], text=True).strip()
    os.chdir(root)

    docs = [f for f in git_files("*.md")
            if f and not f.startswith("third_party") and os.path.exists(f)]
    tracked = {f for f in git_files() if f}
    basenames = {os.path.basename(f) for f in tracked}
    for _, _, files in os.walk("third_party"):
        basenames.update(files)

    code_exts = (".h", ".hpp", ".cpp", ".glsl", ".vert", ".frag", ".comp",
                 ".rgen", ".rmiss", ".rchit", ".py", ".ps1", ".txt")
    code = "".join(
        open(f, encoding="utf-8", errors="ignore").read()
        for f in git_files("src", "include", "shaders", "tools", "CMakeLists.txt")
        if f.endswith(code_exts)
    )

    path_re = re.compile(
        r"`((?:src|include|shaders|tools|docs|assets)/[\w./\-]+"
        r"|[\w\-]+\.(?:h|hpp|cpp|frag|vert|comp|glsl|rgen|rmiss|rchit|ps1|py|md))"
        r"(?::\d+(?:-\d+)?)?`"
    )
    sym_re = re.compile(r"`(?:[\w:]*?)?\b([A-Z]\w+)::(~?\w+)")
    skip_classes = {"std", "glm", "ImGui", "VK", "Vk"}

    found_any = False
    for doc in docs:
        lines = open(doc, encoding="utf-8").read().split("\n")
        missing = collections.OrderedDict()
        for n, line in enumerate(lines, 1):
            for m in path_re.finditer(line):
                p = m.group(1).rstrip("/.")
                if "NNN" in p:  # naming pattern, not a file
                    continue
                ok = p in tracked or os.path.exists(p) or ("/" not in p and p in basenames)
                if not ok:
                    missing.setdefault(("path", p), []).append(n)
            for m in sym_re.finditer(line):
                cls, member = m.group(1), m.group(2)
                if cls in skip_classes:
                    continue
                if not (re.search(r"\b" + re.escape(member) + r"\b", code)
                        and re.search(r"\b" + re.escape(cls) + r"\b", code)):
                    missing.setdefault(("sym", f"{cls}::{member}"), []).append(n)
        if missing:
            found_any = True
            print(f"### {doc}")
            for (kind, ref), where in missing.items():
                more = "..." if len(where) > 6 else ""
                print(f"  {kind:4}  {ref}  L{','.join(map(str, where[:6]))}{more}")
    return 1 if found_any else 0


if __name__ == "__main__":
    sys.exit(main())
