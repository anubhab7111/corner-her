# Art decisions (made by Anubhab — follow these, do not re-ask)

- Facing: front-facing, toward the viewer (centre). Do NOT mirror for left corners (keeps hair parting). Set `mirror_on_left` default to false and update the README "facing left" note.
- neutral.png is the reference everything aligns to. neutral_alt.png = backup neutral (use only if a frame of neutral.png fails cleanup).
- happy: happy.png + loving_alt.png (second happy frame).
- loving: loving.png, with hug.png and teary.png as variants inside the loving mood (no new moods, no new triggers).
- talk.png: regenerated, matches neutral exactly — use as-is.
- blink.png, wave1.png, wave2.png: regenerated and final. sleepy.png: being replaced (pipeline must pick it up on re-run).
- Canvas size: undecided — show 64×64 vs native ~128 previews side by side and let me choose.
- Still to ask me: palette colour count, overlays (sparkles/Zzz/anger/hearts) look, speech bubble style.
