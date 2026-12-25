// SPDX-License-Identifier: GPL-3.0-or-later
// The Android decoder exposes one YCbCr sampler per eye, without mipmaps.
layout(std140, set = 0, binding = 1) uniform NotificationMaterial {
    vec4 optics, form, glassTint, fresnel, glare, innerShade, dropShape, dropColor;
    vec4 kernel[6];
};

vec3 glassLinear(vec3 c);
vec3 glassTap(vec2 uv) {
    vec2 edge = 0.5 / vec2(rgb_rect.zw);
    return glassLinear(textureLod(rgb[0], clamp(uv, edge, 1.0 - edge), 0.0).rgb);
}

// Evaluate the product of two normalized 1D Gaussian kernels only under
// the card. All taps are local to this eye, including the dispersed rim.
vec3 glassSample(vec2 p, vec2 shift, float filtered) {
    vec2 uv = inUV.xy + shift;
    int pairs = int(kernel[0].z);
    if (pairs == 0 || filtered <= 0.0) return glassTap(uv);
    // Reuse the center for the sharp rim. Combine all four reflections
    // of a tap before weighting them, so the inner loop runs once for the
    // default material and at most 25 times for the largest radius.
    vec3 center = glassTap(uv);
    float w0 = kernel[0].y;
    vec3 sum = center * (w0 * w0);
    vec2 pixel = 1.0 / vec2(rgb_rect.zw);
    for (int j = 1; j <= pairs; ++j) {
        vec2 y = kernel[j].xy;
        vec2 stepX = vec2(y.x * pixel.x, 0.0);
        vec2 stepY = vec2(0.0, y.x * pixel.y);
        vec2 above = uv - stepY, below = uv + stepY;
        sum += (glassTap(uv - stepX) + glassTap(uv + stepX) +
                glassTap(above) + glassTap(below)) * (w0 * y.y);
        for (int i = 1; i <= pairs; ++i) {
            vec2 x = kernel[i].xy;
            vec2 dx = vec2(x.x * pixel.x, 0.0);
            sum += (glassTap(above - dx) + glassTap(above + dx) +
                    glassTap(below - dx) + glassTap(below + dx)) * (x.y * y.y);
        }
    }
    return mix(center, sum, filtered);
}

// GLASS_SURFACE

vec3 notification_backdrop(vec3 center) {
    // Derivatives must be taken before the per-fragment bounds check. Map
    // the refracted ray through this eye's foveation mesh and card plane.
    mat2 pixelToUV = mat2(dFdx(inUV.xy), dFdy(inUV.xy));
    vec3 pixel = vec3(gl_FragCoord.xy, 1.0);
    float w = dot(card_w.xyz, pixel);
    vec2 h = vec2(dot(card_x.xyz, pixel), -dot(card_y.xyz, pixel));
    // The CPU expands the bounds once per eye. Fragments outside the
    // card need only push constants, without fetching the material block.
    if (w <= 0.0 || any(greaterThan(abs(h), (card_shape.xy + card_y.w) * w))) return center;
    vec2 p = h / w;
    mat2 pixelToCard = transpose(mat2(card_x.xy - p.x * card_w.xy, -card_y.xy - p.y * card_w.xy)) / w;
    if (abs(determinant(pixelToCard)) < 1e-8) return center;
    mat2 cardToUV = pixelToUV * inverse(pixelToCard);
    vec3 color = glassSurface(p, card_shape.xy, card_x.w, center, cardToUV[0], cardToUV[1]);
    return mix(center, color, card_shape.w);
}
