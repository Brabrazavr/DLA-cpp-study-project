# Instructions for Codex

Read PROMPT.md and README.md before editing. Work in C++20 and use the provided
.clang-format. Core mathematical logic must stay independent of visualization,
the filesystem, and external GUI libraries. Preserve reproducibility, do not invent
benchmark results, and run real tests. No manual new/delete or using namespace std.

The project is for a first-year student: prefer simple, explainable code.
The user must approve each major stage, including the choice and installation of
the native GUI library and the scope of scientific experiments.
The supported interfaces are the CLI, standalone HTML replay, and the optional
local Node.js workbench. Keep them usable independently. Preserve compatibility
with saved experiments, and keep local runs and build artifacts out of Git.
Do not install a native GUI library or publish the repository without approval.
Read docs/REQUIREMENTS.md for status, docs/VALIDATION.md for verified results,
and docs/AI_USAGE.md for disclosure.
