#pragma once
namespace AtomShader {
constexpr const char* vertex = R"GLSL(#version 300 es
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
constexpr const char* fragment = R"GLSL(#version 300 es
precision highp float;
precision highp int;
out vec4 result;
uniform vec2 extent;
uniform vec2 origin;
uniform vec2 rasterSize;
uniform vec4 nodes[16];
uniform vec4 nodeColors[16];
// Current terminal content bounds in compositor coordinates.
uniform vec4 areas[16];
uniform vec4 drops[160];
uniform vec4 links[48];
// node A, node B, connection strength, seconds since the merge
uniform vec4 edges[48];
// Fractional core area transfer, connection strength, reserved, component
uniform vec4 effects[16];
// Facing direction, pre-contact attraction, signed approach speed.
uniform vec4 pulls[16];
// Release progress (-1 while connected), recoil age, impact energy, held strength.
uniform vec4 dynamics[48];
// Traveling packet position, packet area, contact age, motion weight.
uniform vec4 exchanges[48];
uniform int nodeCount;
uniform int edgeCount;
uniform float phase;
uniform vec3 palette[5];

// lavat's visual principle: sum squared-radius / squared-distance fields,
// then threshold the sum. No surface normals, lighting or painted textures.
float ball(vec2 p, vec2 center, float radius) {
    vec2 delta = p - center;
    return radius * radius / max(dot(delta, delta), .001);
}
float core(vec2 p, int index, vec4 area, float joined) {
    // Deform only the facing surface. The center and back remain anchored.
    p = nodes[index].xy + (p - nodes[index].xy) / sqrt(max(.75, 1.0 + effects[index].x));
    vec2 relative = p - nodes[index].xy;
    float along = dot(relative, pulls[index].xy), radius = nodes[index].z;
    float facing = smoothstep(radius * .08, radius * .75, along);
    float lateral = length(relative - pulls[index].xy * along);
    float gate = exp(-pow(lateral / max(radius * .65, 1.0), 2.0));
    float pull = radius * .16 * pulls[index].z * (1.0 + .35 * abs(pulls[index].w));
    p -= pulls[index].xy * pull * facing * gate;
    float density = 0.0;
    for (int i = 0; i < 10; i++) {
        vec4 drop = drops[index * 10 + i];
        density += ball(p, drop.xy, drop.z);
    }
    vec2 halfSize = area.zw * .5;
    float baseRadius = min(sqrt(area.z * area.w) * .07, min(area.z, area.w) * .24);
    vec2 outside = max(abs(p - (area.xy + halfSize)) - halfSize, vec2(0.0));
    float extent = max(outside.x, outside.y);
    density *= 1.0 - smoothstep(0.0, max(1.0, baseRadius * joined), extent);
    return density;
}
vec2 materialPoint(vec2 p, int group) {
    vec2 result = p;
    for (int i = 0; i < edgeCount; i++) {
        vec4 edge = edges[i];
        if (int(effects[int(edge.x)].w) != group)
            continue;
        vec2 start = links[i].xy, end = links[i].zw, ab = end - start;
        float span = length(ab);
        if (span < 1.0)
            continue;
        float halfSpan = span * .5;
        vec2 axis = ab / span, normal = vec2(-axis.y, axis.x), midpoint = (start + end) * .5;
        vec2 delta = p - midpoint;
        float along = dot(delta, axis), across = dot(delta, normal);
        float radius = min(nodes[int(edge.x)].z, nodes[int(edge.y)].z);
        for (int event = 0; event < 2; event++) {
            float age = event == 0 ? edge.w : dynamics[i].y;
            if (age < 0.0 || age >= 1.45)
                continue;
            float speed = (halfSpan + radius * 1.05) / 1.15;
            float width = max(12.0, radius * .16);
            float u = (abs(along) - age * speed) / width;
            float envelope = smoothstep(0.0, .06, age) * (1.0 - smoothstep(1.05, 1.45, age));
            // One short raised crest and its following trough, measured in pixels
            // rather than scaling the entire body. Keep the spine and core centers
            // fixed; the same warp moves the material boundary and its rim.
            float crest = exp(-u * u), trough = exp(-(u + 1.65) * (u + 1.65));
            float amplitude =
                clamp(radius * (.12 + .07 * dynamics[i].z), 12.0, 32.0) * (event == 0 ? 1.0 : -.65);
            float edgeGate = smoothstep(radius * .05, radius * .40, abs(across));
            float local = exp(-pow(abs(across) / max(radius * 1.7, 1.0), 4.0));
            float displacement = (crest - .55 * trough) * amplitude * envelope * edgeGate * local;
            result -= normal * sign(across) * displacement;
        }
    }
    vec2 displacement = result - p;
    float limit = 32.0;
    return p + displacement * min(1.0, limit / max(length(displacement), .001));
}
vec3 linearColor(vec3 c) {
    return mix(c / 12.92, pow((c + .055) / 1.055, vec3(2.4)), step(vec3(.04045), c));
}
vec3 displayColor(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - .055,
               step(vec3(.0031308), c));
}
void main() {
    vec2 p = origin + gl_FragCoord.xy / rasterSize * extent;
    float sums[16], peaks[16], bridges[16], charges[16], alphas[16], bridgeAlphas[16];
    vec2 samples[16];
    bool sampled[16];
    vec3 pigments[16], dye[16], peakDye[16], bridgeDye[16];
    float peakAlpha[16];
    float flow = .5 + .5 * sin(phase * .18);
    vec3 themeTint = mix(palette[1], palette[2], flow * .25);
    for (int i = 0; i < 16; i++) {
        dye[i] = vec3(0.0);
        peakDye[i] = vec3(0.0);
        bridgeDye[i] = vec3(0.0);
        peakAlpha[i] = 0.0;
    }
    for (int i = 0; i < nodeCount; i++) {
        pigments[i] = linearColor(mix(themeTint, nodeColors[i].rgb, nodeColors[i].w));
    }
    for (int i = 0; i < 16; i++) {
        sums[i] = 0.0;
        peaks[i] = 0.0;
        bridges[i] = 0.0;
        charges[i] = 0.0;
        alphas[i] = 0.0;
        bridgeAlphas[i] = 0.0;
        sampled[i] = false;
    }
    for (int i = 0; i < nodeCount; i++) {
        int group = int(effects[i].w);
        if (!sampled[group]) {
            samples[group] = materialPoint(p, group);
            sampled[group] = true;
        }
        float value = core(samples[group], i, areas[i], effects[i].y);
        vec3 color = pigments[i];
        dye[group] += color * value;
        sums[group] += value;
        if (value > peaks[group]) {
            peaks[group] = value;
            peakDye[group] = color * value;
            peakAlpha[group] = value * nodes[i].w;
        }
        charges[group] = max(charges[group], effects[i].y);
        alphas[group] += value * nodes[i].w;
    }
    for (int i = 0; i < edgeCount; i++) {
        vec4 edge = edges[i];
        int a = int(edge.x), b = int(edge.y), group = int(effects[a].w);
        float strength = edge.z;
        vec2 start = links[i].xy, end = links[i].zw;
        vec2 ab = end - start;
        float release = dynamics[i].x;
        float extension = strength;
        if (release >= 0.0)
            extension = max(extension, dynamics[i].w * (1.0 - smoothstep(.30, .88, release)));
        float reach = .5 * smoothstep(0.0, .7, extension);
        // Two continuous tapered lobes grow out from the cores. A capsule
        // potential avoids the singular bead centers of a chain of balls.
        float radius = min(nodes[a].z, nodes[b].z);
        float projection = clamp(dot(samples[group] - start, ab) / max(dot(ab, ab), 1.0), 0.0, 1.0);
        float growth = smoothstep(0.0, .8, extension);
        for (int side = 0; side < 2; side++) {
            float t = side == 0 ? min(projection, reach) : max(projection, 1.0 - reach);
            float size = radius * (.18 + .30 * pow(abs(t * 2.0 - 1.0), 2.0)) * growth;
            float span = length(ab), packetWidth = max(radius * .38, span * .10);
            float packet = exp(-pow((t - exchanges[i].x) * span / packetWidth, 2.0));
            // Split the stored bridge area across the two capsule fields.
            size += exchanges[i].y / (3.544908 * packetWidth) * packet;
            // The middle neck drains first; both attached ends subsequently
            // retract. No spawned droplets or detached particle simulation.
            if (release >= 0.0) {
                float neck = exp(-pow((t - .5) / .14, 2.0));
                size *= 1.0 - .98 * neck * smoothstep(0.0, .48, release);
            }
            vec2 delta = samples[group] - (start + ab * t);
            float value = size * size / max(dot(delta, delta) + size * size * .08, .001);
            float concentration = smoothstep(0.0, 1.0, t);
            bridgeDye[group] += value * mix(pigments[a], pigments[b], concentration);
            bridges[group] += value;
            bridgeAlphas[group] += value * mix(nodes[a].w, nodes[b].w, t);
        }
    }
    float field = 0.0, alpha = 0.0;
    int winner = 0;
    for (int i = 0; i < 16; i++) {
        float value = mix(peaks[i], sums[i], charges[i]) + bridges[i];
        if (value > field) {
            field = value;
            alpha = (mix(peakAlpha[i], alphas[i], charges[i]) + bridgeAlphas[i]) / max(value, .001);
            winner = i;
        }
    }
    if (field < 1.0) {
        result = vec4(0.0);
        return;
    }
    // Simple darker fill and a broad lighter rim, matching lavat.
    // Slow palette changes use the live theme, including its intermediate colors.
    vec3 tint =
        displayColor((mix(peakDye[winner], dye[winner], charges[winner]) + bridgeDye[winner]) /
                     max(field, .001));
    // A restrained display treatment, applied after linear-light mixing so
    // diffusion keeps its original pigments. No theme-specific reference hue.
    float luminance = dot(tint, vec3(.2126, .7152, .0722));
    tint = mix(vec3(luminance), tint, .84) * .92;
    vec3 body = tint * .74;
    vec3 rim = mix(tint, palette[3], .07);
    vec3 color = field > 1.65 ? body : rim;
    result = vec4(color * alpha, alpha);
}
)GLSL";
} // namespace AtomShader
