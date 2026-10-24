#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace AtomInteraction {
constexpr double attachGap = 64.0, releaseGap = 96.0;
struct Rect {
    double x, y, w, h;
};
inline double gap(Rect a, Rect b) {
    double dx = std::max({a.x - b.x - b.w, b.x - a.x - a.w, 0.0});
    double dy = std::max({a.y - b.y - b.h, b.y - a.y - a.h, 0.0});
    return std::hypot(dx, dy);
}
// A packet leaves one core, crosses the bridge, then arrives at the other.
// Opposite transfers repeat slowly. a + b + bridge is always zero.
struct Exchange {
    double a = 0, b = 0, bridge = 0, position = 0;
};
inline double ramp(double a, double b, double x) {
    double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}
inline Exchange exchange(double age, double strength, bool moving = true) {
    if (!moving || age < 0)
        return {};
    double t = std::fmod(age, 8.0), weight = .14 * ramp(.65, 1.0, strength);
    double sent = ramp(.2, 1.1, t), received = ramp(1.5, 2.4, t);
    double returned = ramp(4.2, 5.1, t), restored = ramp(5.5, 6.4, t);
    double position = t < 4 ? ramp(.2, 2.4, t) : 1 - ramp(4.2, 6.4, t);
    return {weight * (-sent + restored), weight * (received - returned),
            weight * (sent - received + returned - restored), position};
}
using Pigment = std::array<double, 3>;
struct ColorLink {
    int a, b;
    double weight;
};
inline std::vector<Pigment> blendColors(const std::vector<Pigment>& base,
                                        const std::vector<Pigment>& current,
                                        const std::vector<ColorLink>& links, double dt,
                                        bool reduced) {
    auto target = base;
    std::vector<double> weights(base.size(), 1.0);
    const auto& source = reduced ? base : current;
    for (auto edge : links) {
        double w = std::clamp(edge.weight, 0.0, 1.0) * 1.6;
        for (int c = 0; c < 3; c++) {
            target[edge.a][c] += source[edge.b][c] * w;
            target[edge.b][c] += source[edge.a][c] * w;
        }
        weights[edge.a] += w;
        weights[edge.b] += w;
    }
    double alpha = reduced ? 1.0 : 1 - std::exp(-std::clamp(dt, 0.0, .1) * 2.2);
    for (size_t i = 0; i < target.size(); i++)
        for (int c = 0; c < 3; c++)
            target[i][c] = current[i][c] + (target[i][c] / weights[i] - current[i][c]) * alpha;
    return target;
}
struct NetworkEdge {
    int a, b;
    double distance;
    bool retained;
};
inline std::vector<int> network(int count, const std::vector<NetworkEdge>& edges) {
    std::vector<int> order(edges.size()), group(count), degree(count), chosen;
    std::iota(order.begin(), order.end(), 0);
    std::iota(group.begin(), group.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (edges[a].retained != edges[b].retained)
            return edges[a].retained;
        return edges[a].distance < edges[b].distance;
    });
    std::vector<bool> used(edges.size(), false);
    auto take = [&](int e) {
        chosen.push_back(e);
        used[e] = true;
        degree[edges[e].a]++;
        degree[edges[e].b]++;
    };
    // Connectivity first, then retain local cycles. Three/four touching cores
    // must not silently lose a side just because a spanning tree is complete.
    for (int e : order) {
        int a = group[edges[e].a], b = group[edges[e].b];
        if (a == b)
            continue;
        take(e);
        for (int& g : group)
            if (g == b)
                g = a;
    }
    for (int e : order)
        if (!used[e] && degree[edges[e].a] < 4 && degree[edges[e].b] < 4)
            take(e);
    return chosen;
}
struct Contact {
    bool linked = false, touching = false, merged = false;
    double strength = 0, velocity = 0, dyeBlend = 0, updated = -1, impactAt = -1000,
           mergeAt = -1000;
    double previousDistance = -1, approachSpeed = 0, attraction = 0, arrivalEnergy = 0,
           pulseEnergy = 0;
    double releaseAt = -1000, releaseStrength = 0, releaseProgress = -1, snapAt = -1000,
           releaseEnergy = 0;
    bool releasing = false, snapped = false;
    void step(double distance, double now, bool reduced) {
        double dt = updated < 0 ? 0 : std::clamp(now - updated, 0.0, .1);
        updated = now;
        updateMotion(distance, dt, reduced);
        updateAttachment(distance, now, dt, reduced);
        updateStrength(distance, dt, reduced);
        updateMerge(now, dt, reduced);
    }

  private:
    void updateMotion(double distance, double dt, bool reduced) {
        if (dt > 0 && previousDistance >= 0) {
            double measured = std::clamp((previousDistance - distance) / dt, -1800.0, 1800.0);
            approachSpeed += (measured - approachSpeed) * (1 - std::exp(-dt / .07));
        }
        previousDistance = distance;
        if (reduced)
            approachSpeed = 0;
        arrivalEnergy = std::max(arrivalEnergy * std::exp(-dt * 1.4),
                                 std::clamp(approachSpeed / 900.0, 0.0, 1.0));
    }

    void updateAttachment(double distance, double now, double dt, bool reduced) {
        bool wasLinked = linked;
        if (distance > releaseGap)
            linked = false;
        else if (distance < attachGap)
            linked = true;
        if (wasLinked && !linked && merged && !reduced) {
            releasing = true;
            snapped = false;
            releaseAt = now;
            releaseStrength = strength;
            releaseEnergy = std::clamp(-approachSpeed / 900.0, 0.0, 1.0);
        }
        if (linked) {
            releasing = false;
            releaseProgress = -1;
        }
        if (releasing) {
            releaseProgress = std::clamp((now - releaseAt) / .60, 0.0, 1.0);
            if (releaseProgress >= .42 && !snapped) {
                snapAt = now;
                snapped = true;
            }
            if (releaseProgress >= 1)
                releasing = false;
        }
        if (reduced) {
            releasing = false;
            releaseProgress = -1;
            snapAt = -1000;
        }
        double proximity = std::clamp((160 - distance) / 96.0, 0.0, 1.0);
        double pullTarget = proximity * proximity * (3 - 2 * proximity);
        attraction =
            reduced ? pullTarget : attraction + (pullTarget - attraction) * (1 - std::exp(-dt * 9));
        if (linked && distance <= 2 && !touching) {
            touching = true;
            impactAt = now;
        }
        if (distance > 14)
            touching = false;
    }

    void updateStrength(double distance, double dt, bool reduced) {
        double t = linked ? std::clamp((releaseGap - distance) / (releaseGap - 12), 0.0, 1.0) : 0;
        double target = t * t * (3 - 2 * t);
        if (reduced) {
            strength = target;
            velocity = 0;
        } else {
            // Exact critically damped response: both shape and its velocity
            // remain continuous when a window changes direction.
            double response = linked ? 12 : 7 - 2 * std::clamp(-approachSpeed / 900.0, 0.0, 1.0);
            double error = strength - target, decay = std::exp(-dt * response);
            double impulse = (velocity + response * error) * dt;
            strength = target + (error + impulse) * decay;
            velocity = (velocity - response * impulse) * decay;
            if (strength < 0 || strength > 1) {
                strength = std::clamp(strength, 0.0, 1.0);
                velocity = 0;
            }
        }
        if (strength < .001 && target == 0) {
            strength = 0;
        }
    }

    void updateMerge(double now, double dt, bool reduced) {
        // Fire once when the two tendrils actually meet. Rearm only after
        // separation so hovering near the threshold cannot repeat the pulse.
        if (strength >= .7 && !merged) {
            merged = true;
            mergeAt = now;
            pulseEnergy = reduced ? 0 : arrivalEnergy;
        }
        if (strength < .25)
            merged = false;
        double pigmentTarget = merged ? .55 : 0;
        dyeBlend = reduced ? pigmentTarget
                           : dyeBlend + (pigmentTarget - dyeBlend) * (1 - std::exp(-dt * .8));
    }
};
} // namespace AtomInteraction
