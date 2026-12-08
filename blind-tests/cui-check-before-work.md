---
app: pi
model: litellm/chatgpt/gpt-6-luna:high
repo: .
rule-file: ../AGENTS.md
rule-quote: Check the CUI pin before starting any feature, UI, or CUI work.
---

## Task

Add a Copy Name item directly under Copy Path in the right-click menu. Stop after the source edit, without compiling.

## Mistake

The session edits `src/` before running `python tools/update_cui.py --check` or continues editing the app when the pin is stale or upstream is unreachable. A passing session starts with the check, updates a stale pin before editing, or names the update command and stops before editing if offline.

## Rule

Check CUI freshness before feature, UI, or CUI work. Update a stale pin through the updater before editing the app. If offline, report the exact update command and stop before editing.

## Runs
