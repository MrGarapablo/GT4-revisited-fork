#pragma once

// Ours: the proximity radar of the race display ([race] proximity_radar), the cars close to the player's seen from above. What it
// shows is worked out here from the cars' places; RaceHud draws it with the disc's own tire diagram picture.

#include "gt4r/race/simulation.h"

#include <span>
#include <vector>

namespace gt4r::race {

// A car's extents about its reference point, in metres.
struct RadarBox {
    float front = 2.1f, rear = 2.1f, half_width = 0.85f;
};

struct Radar {
    static constexpr float kRadius = 12; // the dial's, in metres, about the player's car
    struct Car {
        float along = 0, across = 0; // metres ahead of and to the right of the player's car, in its own axes
        float turn = 0;              // its heading against the player's, radians, + to the right
        RadarBox box;
        float opacity = 1;           // going out at the dial's rim
        float gap = 0;               // metres between the two cars' boxes (0 touching)
        float bearing = 0;           // where it is about the player's car, radians, 0 ahead, + to the right
        float near = 0;              // 0 clear .. 1 so close that all it lights of the ring is red
    };
    RadarBox own;
    std::vector<Car> cars;
    float opacity = 0; // of the whole: 0 with no car close by

    // The ring about the dial at a bearing: each car lights it about its own, the wider the closer it is, and red spreads from
    // the middle of what it lights over the last metres. `step`: a segment's width, radians.
    struct Light {
        float lit = 0, red = 0; // 0 .. 1; `red` the share of `lit` that is red
    };
    Light ring(float bearing, float step) const;
};

// The radar of car `me`. `boxes`: a box a car.
Radar proximity_radar(std::span<const CarState> cars, std::span<const RadarBox> boxes, size_t me);

} // namespace gt4r::race
