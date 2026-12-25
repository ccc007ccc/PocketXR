// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <GLES3/gl31.h>
#include <stdexcept>
#include <string>

namespace pocketxr {
inline GLuint shader(GLenum type, const char *source) {
    GLuint s = glCreateShader(type); glShaderSource(s, 1, &source, nullptr); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]{}; glGetShaderInfoLog(s, sizeof(log), nullptr, log); glDeleteShader(s); throw std::runtime_error(log); }
    return s;
}
struct LayerProgram {
    GLuint id;
    GLint corners, rectangle, flip, slice, gamma, use_alpha, color_scale, color_bias, output_size;
    GLint eye_to_layer, tangents, surface, cylinder, scale_bias;
};
// Shared by the compositor and direct-to-NV12 projection compute shader.
inline constexpr char layer_filter[]=R"(
    vec4 filterLayer(vec2 st) {
        vec2 t = rectangle.xy + vec2(st.x, mix(st.y, 1.0-st.y, flip)) * rectangle.zw;
        vec4 c;
        vec2 size = vec2(textureSize(image,0).xy);
        vec2 source = abs(rectangle.zw)*size;
        // Only minified projection layers. Keep UI quads and 1:1 streams unchanged.
        if (output_size.x > 0.0 && all(greaterThan(source,output_size+vec2(0.5)))) {
            vec2 stepUV = abs(rectangle.zw)/output_size;
            vec2 low = min(rectangle.xy,rectangle.xy+rectangle.zw) + 0.5/size;
            vec2 high = max(rectangle.xy,rectangle.xy+rectangle.zw) - 0.5/size;
            vec2 ratio = source/output_size;
            // At exactly 2:1 the bilinear centre already averages four texels.
            if (all(lessThan(abs(source-2.0*output_size),vec2(0.5)))) {
                c = sampleEye(t);
            } else {
                vec2 d = min(0.25*stepUV,0.5*(stepUV-1.0/size)+0.083333/size);
                vec2 a = max(t-d,low), b = min(t+d,high);
                c = 0.25*(sampleEye(a)+sampleEye(b)+sampleEye(vec2(a.x,b.y))+sampleEye(vec2(b.x,a.y)));
            }
            // Bounded luma detail, in the same pass as downsampling. Never
            // sample beyond the subimage into another eye or an unused border.
            vec2 a = max(t-stepUV,low), b = min(t+stepUV,high);
            vec3 blur = 0.25*(sampleEye(vec2(a.x,t.y)).rgb+sampleEye(vec2(b.x,t.y)).rgb+
                             sampleEye(vec2(t.x,a.y)).rgb+sampleEye(vec2(t.x,b.y)).rgb);
            vec3 luma = vec3(0.2126,0.7152,0.0722);
            float y = dot(c.rgb,luma);
            float detail = dot(c.rgb-blur,luma);
            float gain = 0.48*smoothstep(1.0,1.45,min(ratio.x,ratio.y));
            float limit = clamp(0.35*min(y,1.0-y),0.0,0.045);
            c.rgb = clamp(c.rgb + clamp(gain*detail,-limit,limit)*mix(1.0,c.a,use_alpha),0.0,1.0);
        } else {
            c = sampleEye(t);
        }
        if (gamma > 0.5) c.rgb = mix(12.92*c.rgb, 1.055*pow(max(c.rgb,vec3(0.0)),vec3(1.0/2.4))-0.055, step(vec3(0.0031308),c.rgb));
        return c;
    })";
inline LayerProgram program(bool array, bool curved=false) {
    const char *vertex = R"(#version 300 es
        uniform vec4 corners[4]; out vec2 uv;
        void main() {
            int indices[6] = int[6](0,1,2,2,1,3);
            int i = indices[gl_VertexID];
            uv = vec2(float(i & 1), float(i >> 1)); gl_Position = corners[i];
        })";
    std::string fragment = R"(#version 300 es
        precision highp float;
        in vec2 uv; out vec4 color;
        uniform vec4 rectangle; uniform float flip, slice, gamma, use_alpha;
        uniform vec4 color_scale, color_bias;
        uniform vec2 output_size;
        )";
    fragment += array ? "uniform highp sampler2DArray image;\n" : "uniform sampler2D image;\n";
    fragment += array ? "vec4 sampleEye(vec2 p) { return texture(image,vec3(p,slice)); }\n" :
                        "vec4 sampleEye(vec2 p) { return texture(image,p); }\n";
    fragment += layer_filter;
    // Only the panorama program pays for ray intersections. Work in units of
    // the layer radius. Zero inverse radius means a surface at infinity.
    if (curved) fragment += R"(
    uniform mat4 eye_to_layer;
    uniform vec4 tangents, surface, scale_bias;
    uniform bool cylinder;
    vec2 layerUV() {
        vec3 ray = mat3(eye_to_layer) * vec3(mix(tangents.xy,tangents.zw,uv),-1.0);
        vec3 origin = eye_to_layer[3].xyz * surface.x;
        vec3 mask = cylinder ? vec3(1,0,1) : vec3(1);
        float a = dot(ray*mask,ray);
        float b = dot(ray*mask,origin);
        float c = dot(origin*mask,origin)-1.0;
        float disc = b*b-a*c;
        if (a < 1e-10 || disc < 0.0) discard;
        // The inside face is the farther intersection.
        float distanceAlongRay = (sqrt(disc)-b)/a;
        if (distanceAlongRay <= 0.0) discard;
        vec3 hit = origin + distanceAlongRay*ray;
        float lon = atan(hit.x,-hit.z);
        float y = cylinder ? hit.y : asin(clamp(hit.y,-1.0,1.0));
        vec2 st = vec2(0.5+lon/surface.y, (y-surface.z)/(surface.w-surface.z));
        st = st*scale_bias.xy + scale_bias.zw;
        if (any(lessThan(st,vec2(0))) || any(greaterThan(st,vec2(1)))) discard;
        return st;
    })";
    else fragment += "vec2 layerUV() { return uv; }\n";
    fragment += R"(
    void main() {
        vec2 st = layerUV();
        vec4 c = filterLayer(st);
    )";
    fragment += "c.a = mix(1.0,c.a,use_alpha); color = c * color_scale + color_bias; }";
    GLuint vs = shader(GL_VERTEX_SHADER, vertex), fs = shader(GL_FRAGMENT_SHADER, fragment.c_str());
    GLuint p = glCreateProgram(); glAttachShader(p, vs); glAttachShader(p, fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs); GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(p);
        throw std::runtime_error("Compositor shader link failed");
    }
    // Uniform locations and the sampler binding belong to this linked program.
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "image"), 0);
    glUseProgram(0);
    return {p, glGetUniformLocation(p, "corners"), glGetUniformLocation(p, "rectangle"),
            glGetUniformLocation(p, "flip"), glGetUniformLocation(p, "slice"),
            glGetUniformLocation(p, "gamma"), glGetUniformLocation(p, "use_alpha"),
            glGetUniformLocation(p, "color_scale"), glGetUniformLocation(p, "color_bias"),
            glGetUniformLocation(p, "output_size"),glGetUniformLocation(p,"eye_to_layer"),
            glGetUniformLocation(p,"tangents"),glGetUniformLocation(p,"surface"),
            glGetUniformLocation(p,"cylinder"),glGetUniformLocation(p,"scale_bias")};
}

} // namespace pocketxr
