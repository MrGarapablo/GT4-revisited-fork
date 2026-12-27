#include "gt4r/race/proximity_radar.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gt4r::race {

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kFade = 2;                       // a car goes out over its last metres before the dial's rim
constexpr float kLevel = 4;                      // a car further above or below is on another road (a bridge)
constexpr float kLightFrom = 7;                  // the gap the ring lights from, at its narrowest
constexpr float kNarrow = 12 * kPi / 180, kWide = 45 * kPi / 180; // what a car lights either way of its bearing
constexpr float kRedFrom = 2, kRedFull = 0.6f;   // the gaps the red begins at and has all of it

float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float share(float v) { return std::clamp(v, 0.0f, 1.0f); }

// A box on the player's level: its reference point (across, along) and its heading.
struct Placed {
    float x, y, turn;
    RadarBox box;
    std::array<float, 2> to_level(float right, float ahead) const {
        const float c = std::cos(turn), s = std::sin(turn);
        return {x + right * c + ahead * s, y - right * s + ahead * c};
    }
    float distance(const std::array<float, 2>& p) const {
        const float c = std::cos(turn), s = std::sin(turn), dx = p[0] - x, dy = p[1] - y;
        const float right = dx * c - dy * s, ahead = dx * s + dy * c;
        return std::hypot(std::max(0.0f, std::fabs(right) - box.half_width), std::max({0.0f, ahead - box.front, -box.rear - ahead}));
    }
    std::array<std::array<float, 2>, 4> corners() const {
        return {to_level(-box.half_width, box.front), to_level(box.half_width, box.front), to_level(box.half_width, -box.rear), to_level(-box.half_width, -box.rear)};
    }
};

// Between two boxes apart, the least distance is at a corner of either.
float gap_between(const Placed& a, const Placed& b) {
    float least = 1e9f;
    for (const auto& p : a.corners()) least = std::min(least, b.distance(p));
    for (const auto& p : b.corners()) least = std::min(least, a.distance(p));
    return least;
}
} // namespace

Radar::Light Radar::ring(float bearing, float step) const {
    Light l;
    for (const Car& c : cars) {
        const float off = std::fabs(std::remainder(bearing - c.bearing, 2 * kPi));
        const float half = kNarrow + (kWide - kNarrow) * share((kLightFrom - c.gap) / (kLightFrom - kRedFull));
        const float lit = share((half - off) / step + 0.5f) * share(kLightFrom + 1 - c.gap) * c.opacity;
        // (From the middle outwards, a segment past the ends when all of it is.)
        const float red = c.near > 0 ? share(((half + 1.5f * step) * c.near - off) / step) : 0.0f;
        l.lit = std::max(l.lit, lit);
        l.red = std::max(l.red, lit > 0 ? red : 0.0f);
    }
    return l;
}

Radar proximity_radar(std::span<const CarState> cars, std::span<const RadarBox> boxes, size_t me) {
    Radar r;
    if (me >= cars.size() || boxes.size() < cars.size()) return r;
    const CarState& own = cars[me];
    r.own = boxes[me];
    for (size_t i = 0; i < cars.size(); ++i) {
        if (i == me) continue;
        const Vec3 d{cars[i].position.x - own.position.x, cars[i].position.y - own.position.y, cars[i].position.z - own.position.z};
        if (std::fabs(dot(d, own.up)) > kLevel) continue;
        Radar::Car c;
        c.box = boxes[i];
        c.along = dot(d, own.forward), c.across = dot(d, own.right);
        c.turn = std::atan2(dot(cars[i].forward, own.right), dot(cars[i].forward, own.forward));
        const Placed other{c.across, c.along, c.turn, c.box};
        float reach = 0;
        for (const auto& p : other.corners()) reach = std::max(reach, std::hypot(p[0], p[1]));
        c.opacity = share((Radar::kRadius - reach) / kFade);
        if (c.opacity <= 0) continue;
        c.gap = gap_between(Placed{0, 0, 0, r.own}, other);
        c.bearing = std::atan2(c.across, c.along);
        c.near = share((kRedFrom - c.gap) / (kRedFrom - kRedFull));
        r.opacity = std::max(r.opacity, c.opacity);
        r.cars.push_back(c);
    }
    return r;
}

} // namespace gt4r::race
