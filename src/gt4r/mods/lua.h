#pragma once

#include "overlay/overlay.h"

namespace gt4r::mods {
using gt3r::s64;

// A race an approved script adds to an event. `id` is the author's: with the mod and the series it names the race for good,
// wherever it ends up in the event.
struct EventRaceAddition {
    std::string mod, series, id, course;
    int laps = 0; // 0: the event's first race's
};

class Host final : public gt3r::overlay::Host {
public:
    Host();
    // Offline only. The races the approved scripts add, in the mods' order; a script that fails adds none.
    bool events_active() const;
    std::vector<EventRaceAddition> collect_event_races(const std::function<bool(std::string_view)>& has_course);
};

} // namespace gt4r::mods
