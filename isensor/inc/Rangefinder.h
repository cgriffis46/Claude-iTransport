#pragma once

// Pure interface: anything that can report the distance to a target, in
// meters (a time-of-flight sensor, an ultrasonic one, a lidar). NAN when
// there is no valid target in range, or no reading yet. The driver's own
// result says why (no target, too little signal, a fault); this is only
// the distance.
class Rangefinder {
public:
    virtual ~Rangefinder() = default;
    virtual float getRange() const = 0; // meters
};
