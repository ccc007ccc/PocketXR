// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from Blur Lab liquid_glass.wgsl (MIT), ff78b067.
// Copyright (c) 2026 Blur Lab contributors. See assets/licenses/blur-lab.txt.
// Shared by the Vulkan eye shader and the Android preview. The caller supplies
// eight material vectors, a sharp/filtered sampler and a card-to-UV basis.
// Distances are in logical card pixels with positive Y pointing down.
float glassDistance(vec2 p, vec2 size) {
    float r = size.y * form.x * 0.02;
    vec2 q = abs(p) - size + r;
    if (min(q.x, q.y) <= 0.0) return max(q.x, q.y) - r;
    float n = form.y * 0.1;
    vec2 v = pow(q / r, vec2(n));
    return r * (pow(v.x + v.y, 1.0 / n) - 1.0);
}

vec3 glassLinear(vec3 c) {
    // Cubic approximation avoids three powers per video tap.
    return max(c * (c * (c * 0.305306 + 0.682171) + 0.012523), c / 12.92);
}

vec3 glassEncoded(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

float glassShadow(vec2 p, vec2 size, float sigma) {
    float d = max(glassDistance(p - dropShape.zw, size) - dropShape.y, 0.0);
    return dropColor.w * 0.01 * exp(-0.5 * d * d / (sigma * sigma));
}

vec3 glassSurface(vec2 p, vec2 size, float opacity, vec3 source, vec2 dx, vec2 dy) {
    float depth = -glassDistance(p, size);
    vec3 under = source;
    vec3 shadow = glassLinear(dropColor.rgb / 255.0);
    if (form.w > 0.5) under = mix(under, dropColor.rgb / 255.0, glassShadow(p, size, dropShape.x));
    if (depth <= -1.6) return under;

    // One stationary superellipse. Use Blur Lab's SDF gradient at the bevel.
    vec2 offset = vec2(0.0);
    float filtered = 1.0;
    float reflection = 0.0;
    float highlight = 0.0;
    if (depth < optics.y) {
        vec2 ex = vec2(1.0, 0.0);
        vec2 normal = vec2(glassDistance(p + ex, size) - glassDistance(p - ex, size),
                           glassDistance(p + ex.yx, size) - glassDistance(p - ex.yx, size));
        normal /= max(length(normal), 0.0001);
        float ratio = clamp(depth / optics.y, 0.0, 1.0);
        float n = optics.z * 0.001;
        float s = (1.0 - ratio) * (1.0 - ratio);
        float incident = asin(s);
        float transmitted = asin(min(s / n, 1.0));
        // Bound displacement on the narrowest, title-only cards.
        offset = -normal * tan(incident - transmitted) * min(optics.y, size.y * 0.4);
        if (form.z < 0.5) filtered = ratio;

        float f = (n - 1.0) / (n + 1.0);
        float schlick = f * f + (1.0 - f * f) * pow(1.0 - cos(incident), 5.0);
        reflection = schlick * fresnel.y * 0.01 *
            pow(clamp(1.0 - depth / fresnel.x, 0.0, 1.0), 1.0 + fresnel.z * 0.01);

        // Rotate the normal instead of evaluating atan at the axes.
        float angle = (glare.z - 45.0) * 0.01745329252;
        vec2 axis = vec2(cos(angle), sin(angle));
        vec2 ray = vec2(dot(normal, axis), normal.x * axis.y - normal.y * axis.x);
        float side = ray.x + ray.y < 0.0 ? glassTint.w * 0.01 : 1.0;
        float angular = clamp((0.5 + ray.x * ray.y) * 1.2 * side * glare.x * 0.01, 0.0, 1.0);
        float falloff = 1.0 + glare.y * 0.01 - depth * 166.66667 / (fresnel.w * fresnel.w);
        highlight = pow(angular, 0.1 + glare.w * 0.02) * pow(clamp(falloff, 0.0, 1.0), 5.0);
    }

    vec2 shift = offset.x * dx + offset.y * dy;
    vec3 c = glassSample(p, shift, filtered);
    if (optics.w > 0.0 && dot(offset, offset) > 0.01) {
        float dispersion = optics.w * 0.02;
        c.r = glassSample(p, shift * (1.0 + dispersion), filtered).r;
        c.b = glassSample(p, shift * (1.0 - dispersion), filtered).b;
    }
    if (form.w > 0.5) {
        float sigma = length(vec2(dropShape.x, optics.x * 0.1 * filtered));
        c = mix(c, shadow, glassShadow(p + offset, size, sigma));
    }
    // Preserve the phone's perceptual opacity control over bright scenes.
    c = mix(c, glassLinear(glassTint.rgb / 255.0), 1.0 - pow(1.0 - opacity, 2.2));
    c = mix(c, vec3(1.0), reflection);
    c = mix(c, vec3(1.0), highlight);
    float inset = abs(glassDistance(p + vec2(-innerShade.z, innerShade.w), size));
    c *= 1.0 - exp(-inset / innerShade.x) * innerShade.y * 0.006;
    return mix(under, glassEncoded(c), smoothstep(-1.6, 1.6, depth));
}
