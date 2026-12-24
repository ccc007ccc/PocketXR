// SPDX-License-Identifier: GPL-3.0-or-later
// Inserted in the PocketXR reprojection fragment shader. Each eye has its
// own decoder image. Explicit LOD avoids implicit derivatives at the mask edge.
vec3 notification_sample(vec2 uv)
{
    vec2 edge = 0.5 / vec2(rgb_rect.zw);
    return textureLod(rgb[0], clamp(uv, edge, 1.0 - edge), 0.0).rgb;
}

vec3 notification_backdrop(vec3 center)
{
    vec3 pixel = vec3(gl_FragCoord.xy, 1.0);
    float w = dot(card_w.xyz, pixel);
    vec2 p = abs(vec2(dot(card_x.xyz, pixel), dot(card_y.xyz, pixel)));
    if (w <= 0.0 || any(greaterThanEqual(p, card_shape.xy * w)))
        return center;

    // Inset the feathered edge under the rounded outline of NotificationCard.
    vec2 corner = max(p / w - card_shape.xy + 26.0, 0.0);
    float coverage = 1.0 - smoothstep(23.0, 26.0, length(corner));
    if (coverage <= 0.0)
        return center;

    // Binomial [1 4 6 4 1] in each dimension. Linear filtering combines
    // neighboring weights into 5, 6, 5 with taps at +/-1.2 texels at low.
    // Wider settings spread the same nine taps, reusing the original center.
    vec2 stepUV = max(vec2(1.2) / vec2(rgb_rect.zw), vec2(card_shape.z / 1280.0));
    vec2 dx = vec2(stepUV.x, 0.0), dy = vec2(0.0, stepUV.y);
    vec2 uv = inUV.xy;
    vec3 sides = notification_sample(uv - dx) + notification_sample(uv + dx)
               + notification_sample(uv - dy) + notification_sample(uv + dy);
    vec3 corners = notification_sample(uv - dx - dy) + notification_sample(uv - dx + dy)
                 + notification_sample(uv + dx - dy) + notification_sample(uv + dx + dy);
    vec3 blurred = (36.0 * center + 30.0 * sides + 25.0 * corners) / 256.0;
    return mix(center, blurred, coverage * card_shape.w);
}
