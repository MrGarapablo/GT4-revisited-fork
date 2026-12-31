# GT4 menu hooks for Lua mods

See the [overlay API](../engine/gt3r/docs/OVERLAYS.md) for installation, permissions and script limits.

## Added races (GT4, experimental)

Use API 2, `type = hud` and `events = on` in `[extension]`. Define `on_events_load()`. GT4 calls it offline whenever the
menus read their event list. The HUD callback is optional.

`on_events_load()` can run several times in one session. Ask for the same races every time, without random numbers or
anything else that changes between calls. Otherwise the menus and the race can disagree about the event's list.

| Call | Effect |
| --- | --- |
| `events.has_course(label)` | True when the disc or an enabled mod has that course. |
| `events.add_race(series, {id = name, course = label, laps = n})` | Asks for one more race in one of the disc's events of single races, such as `am_sunday`. `laps` is 1 to 99 and defaults to those of the event's first race. |

```lua
function on_events_load()
    if events.has_course("tsukuba") then
        events.add_race("am_sunday", {id = "tsukuba", course = "tsukuba", laps = 3})
    end
end
```

`id` is required: 1 to 32 characters from `a-z`, `0-9`, `_` and `-`, once per event in each mod. Results are saved under the
mod's folder name, the event and this `id`. They stay with the race when other mods are added, removed or reordered, and come
back when yours is turned on again. Keep the folder name and the `id` when you update the mod. A new `id` is a new race.

The new race copies the event's first one, with its entry rules, opponents and prize money, and goes after the last. The disc's
own races stay as they are. An added race counts for nothing else: completion, unlocks, achievements and the event's prize car
ask for the disc's own races alone.

Each mod can add up to 32 races. An unknown event or course is skipped with a warning in the log. A script error discards all
of that mod's races. Custom campaigns ignore them. A suspended race cannot be resumed once a change of mods removes it, puts
another race in its place or gives it another course.
