# Lines to write

New moments start with an **empty** `lines` list in both packs' `dialogues.json`
(`verbatim` = Exact from chat, `composed` = Composed; Mixed merges both). An empty trigger is
skipped, so she just animates silently until you add lines. Everything you write is shown exactly
as written. `sakshictl reload` (or saving the file; it hot-reloads) picks them up.

| Trigger | Mood | When she says it |
|---|---|---|
| `dock_hello` | happy | you switch docked mode on (SUPER+ALT+Y / tray "Stay with me") |
| `dock_bye` | loving | you switch docked mode off, right before she leaves |

Later milestones will add more rows here (touch: `pat`, `poke`, `flung`, `moved`; PC awareness;
rituals; notifications), each also starting empty.
