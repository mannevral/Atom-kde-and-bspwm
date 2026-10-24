#include "../atom/interaction.hpp"
#include <cassert>
#include <cmath>
using namespace AtomInteraction;
int main() {
    assert(gap({0, 0, 100, 100}, {150, 0, 100, 100}) == 50);
    assert(gap({0, 0, 100, 100}, {50, 50, 100, 100}) == 0);
    assert(std::abs(gap({0, 0, 100, 100}, {130, 140, 100, 100}) - 50) < .001);
    Contact c;
    c.step(200, 0, false);
    assert(!c.linked && c.strength == 0);
    c.step(60, .1, false);
    assert(c.linked && c.strength > 0 && c.strength < 1);
    c.step(70, .2, false);
    assert(c.linked); // no chatter at the entry threshold
    c.step(0, .3, false);
    assert(c.touching && c.impactAt == .3);
    c.step(1, .4, false);
    assert(c.impactAt == .3); // no repeated pulses while touching
    c.step(20, .5, false);
    assert(!c.touching);
    c.step(0, .6, false);
    assert(c.impactAt == .6);
    double before = c.strength;
    c.step(200, .7, false);
    assert(!c.linked && c.strength > 0 && c.strength < before);
    for (int i = 8; i < 30; i++)
        c.step(200, i * .1, false);
    assert(c.strength == 0);
    c.step(0, 3, true);
    assert(c.linked && c.strength == 1 && c.merged && c.mergeAt == 3);
    c.step(1, 3.05, true);
    assert(c.mergeAt == 3); // one arrival per merge
    c.step(200, 3.1, true);
    assert(!c.linked && c.strength == 0 && !c.merged);
    c.step(0, 3.2, true);
    assert(c.mergeAt == 3.2);
    Contact wave;
    wave.step(0, 0, false);
    for (int i = 1; i <= 20; i++)
        wave.step(0, i * .05, false);
    assert(wave.merged && wave.mergeAt > 0 && wave.mergeAt < .3);
    double first = wave.mergeAt;
    wave.step(65, 1.1, false);
    wave.step(0, 1.2, false);
    assert(wave.mergeAt == first); // holding the connection does not retrigger it
    for (int i = 13; i <= 30; i++)
        wave.step(200, i * .1, false);
    assert(!wave.merged);
    for (int i = 31; i <= 40; i++)
        wave.step(0, i * .1, false);
    assert(wave.mergeAt > first); // a new connection emits a new wave

    Contact nearby;
    nearby.step(200, 0, false);
    for (int i = 1; i <= 20; i++)
        nearby.step(100, i * .02, false);
    assert(!nearby.linked && nearby.strength == 0 && nearby.attraction > .4);
    Contact slow, fast;
    slow.step(160, 0, false);
    fast.step(160, 0, false);
    for (int i = 1; i <= 80; i++)
        slow.step(std::max(0., 160 - i * 2.), i * .02, false);
    for (int i = 1; i <= 8; i++)
        fast.step(std::max(0., 160 - i * 20.), i * .02, false);
    for (int i = 9; i <= 40; i++)
        fast.step(0, i * .02, false);
    assert(slow.merged && fast.merged && fast.pulseEnergy > slow.pulseEnergy + .2);
    double lastMerge = fast.mergeAt;
    fast.step(200, .82, false);
    assert(fast.releasing && fast.releaseProgress == 0 && fast.releaseStrength > .9 &&
           fast.releaseEnergy > 0);
    for (int i = 42; i <= 56; i++)
        fast.step(200, i * .02, false);
    assert(fast.snapped && fast.snapAt > .82 && fast.mergeAt == lastMerge);
    double snap = fast.snapAt;
    for (int i = 57; i <= 80; i++)
        fast.step(200, i * .02, false);
    assert(!fast.releasing && fast.snapAt == snap);
    fast.step(0, 1.62, true);
    fast.step(200, 1.64, true);
    assert(!fast.releasing && fast.releaseProgress < 0 && fast.snapAt < 0 &&
           fast.approachSpeed == 0);

    // Area leaving a donor is either in transit or already in the receiver.
    for (int i = 0; i < 1600; i++) {
        auto f = exchange(i * .01, .95);
        assert(std::abs(f.a + f.b + f.bridge) < 1e-12);
        assert(f.bridge >= -1e-12 && f.position >= 0 && f.position <= 1);
        assert(std::abs(f.a) <= .14 && std::abs(f.b) <= .14);
    }
    auto outbound = exchange(1.3, 1), arrived = exchange(3, 1), home = exchange(7, 1);
    assert(outbound.a < 0 && outbound.bridge > 0 && outbound.b == 0);
    assert(arrived.a < 0 && arrived.b > 0 && arrived.bridge == 0);
    assert(home.a == 0 && home.b == 0 && home.bridge == 0);
    assert(exchange(3, 1, false).a == 0 && exchange(3, .3).bridge == 0);

    std::vector<NetworkEdge> triangle = {{0, 1, 0, true}, {1, 2, 0, true}, {0, 2, 0, false}};
    assert(network(3, triangle).size() == 3);
    auto four = triangle;
    four.push_back({0, 3, 0, false});
    four.push_back({1, 3, 0, false});
    four.push_back({2, 3, 0, false});
    assert(network(4, four).size() == 6);
    std::vector<NetworkEdge> dense;
    for (int a = 0; a < 16; a++)
        for (int b = a + 1; b < 16; b++)
            dense.push_back({a, b, double(b - a), false});
    auto net = network(16, dense);
    assert(net.size() <= 48 && net.size() >= 15);
    std::vector<Pigment> bases = {Pigment{1, 0, 0}, Pigment{0, 0, 1}, Pigment{0, 1, 0}};
    auto state = bases;
    std::vector<ColorLink> pair = {{0, 1, .55}}, triple = {{0, 1, .55}, {1, 2, .55}, {0, 2, .55}};
    for (int i = 0; i < 100; i++)
        state = blendColors(bases, state, pair, .02, false);
    auto colorBefore = state;
    state = blendColors(bases, state, triple, 0, false);
    assert(state == colorBefore);
    state = blendColors(bases, state, triple, .016, false);
    for (size_t i = 0; i < state.size(); i++)
        for (int c = 0; c < 3; c++)
            assert(std::abs(state[i][c] - colorBefore[i][c]) < .04);
    for (int i = 0; i < 300; i++)
        state = blendColors(bases, state, triple, .02, false);
    assert(state[0][1] > .1 && state[1][1] > .1 && state[2][0] > .1 && state[2][2] > .1);
    auto reversed = triple;
    std::reverse(reversed.begin(), reversed.end());
    auto resultA = blendColors(bases, state, triple, .02, false),
         resultB = blendColors(bases, state, reversed, .02, false);
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 3; c++)
            assert(std::abs(resultA[i][c] - resultB[i][c]) < 1e-12);
    for (int i = 0; i < 300; i++)
        state = blendColors(bases, state, {}, .02, false);
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 3; c++)
            assert(std::abs(state[i][c] - bases[i][c]) < .0001);
}
