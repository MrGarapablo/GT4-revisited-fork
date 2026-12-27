#include "test_framework.h"

#include "gt4r/race/proximity_radar.h"

#include <cmath>

using namespace gt4r;

namespace {
race::CarState car_at(float x, float z, float y = 0) {
    race::CarState c;
    c.position = {x, y, z};
    return c;
}
race::Radar radar_of(const race::CarState& me, const race::CarState& other) {
    const race::CarState cars[2] = {me, other};
    const race::RadarBox boxes[2];
    return race::proximity_radar(cars, boxes, 0);
}
bool near_to(float a, float b) { return std::fabs(a - b) < 1e-4f; }
} // namespace

constexpr float kDegree = 3.14159265f / 180, kStep = 10 * kDegree;

TEST(proximity_radar_gap) {
    // Alongside on the right, 1.3 m between the doors: part of what it lights is red.
    race::Radar r = radar_of(car_at(0, 0), car_at(3, 0));
    CHECK(r.cars.size() == 1 && r.opacity == 1);
    CHECK(near_to(r.cars[0].gap, 1.3f) && near_to(r.cars[0].bearing, 90 * kDegree));
    CHECK(near_to(r.cars[0].near, 0.5f));
    CHECK(r.ring(90 * kDegree, kStep).lit == 1 && r.ring(90 * kDegree, kStep).red == 1);
    CHECK(r.ring(120 * kDegree, kStep).lit > 0 && r.ring(120 * kDegree, kStep).red == 0);
    CHECK(r.ring(-90 * kDegree, kStep).lit == 0);
    // 3 m between them: lit, no red. Half a metre: red to its ends.
    r = radar_of(car_at(0, 0), car_at(-4.7f, 0));
    CHECK(r.ring(-90 * kDegree, kStep).lit > 0 && r.ring(-90 * kDegree, kStep).red == 0);
    r = radar_of(car_at(0, 0), car_at(-2.2f, 0));
    CHECK(r.cars[0].near == 1);
    for (int d = -180; d < 180; d += 10)
        if (const race::Radar::Light l = r.ring(float(d) * kDegree, kStep); l.lit > 0) CHECK(l.red == 1);
    // Overlapping boxes touch.
    CHECK(radar_of(car_at(0, 0), car_at(1, 1)).cars[0].gap == 0);
}

TEST(proximity_radar_ahead_and_behind) {
    race::Radar r = radar_of(car_at(0, 0), car_at(0, 6.2f)); // 2 m between the bumpers
    CHECK(r.opacity == 1 && near_to(r.cars[0].gap, 2) && r.ring(0, kStep).lit == 1 && r.ring(180 * kDegree, kStep).lit == 0);
    r = radar_of(car_at(0, 0), car_at(0, -5)); // (the ring is whole behind: +-180 are one bearing)
    CHECK(near_to(r.cars[0].gap, 0.8f));
    CHECK(r.ring(170 * kDegree, kStep).red == 1 && r.ring(-170 * kDegree, kStep).red == 1);
    // Too far, on a bridge above, alone, no such car: nothing.
    CHECK(radar_of(car_at(0, 0), car_at(0, -20)).cars.empty());
    CHECK(radar_of(car_at(0, 0), car_at(3, 0, 6)).cars.empty());
    const race::CarState one[1] = {car_at(0, 0)};
    const race::RadarBox box[1];
    CHECK(race::proximity_radar(one, box, 0).opacity == 0);
    CHECK(race::proximity_radar(one, box, 3).cars.empty());
}

TEST(proximity_radar_turned) {
    // The player heading along +x (his right is -z): a car at -z is to the right; across his way, its nose to the right.
    race::CarState me = car_at(10, 10);
    me.forward = {1, 0, 0}, me.right = {0, 0, -1};
    race::CarState other = car_at(10, 6);
    other.forward = {0, 0, -1}, other.right = {-1, 0, 0};
    const race::Radar r = radar_of(me, other);
    CHECK(r.cars.size() == 1 && near_to(r.cars[0].across, 4) && near_to(r.cars[0].along, 0));
    CHECK(near_to(r.cars[0].turn, 90 * kDegree));
    CHECK(near_to(r.cars[0].gap, 4 - 2.1f - 0.85f)); // (its tail to his door)
}
