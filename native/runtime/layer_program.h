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
    GLint corners, rectangle, flip, slice, gamma, use_alpha, color_scale, color_bias;
};
inline LayerProgram program(bool array) {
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
        )";
    fragment += array ? "uniform highp sampler2DArray image;\n" : "uniform sampler2D image;\n";
    fragment += "void main() { vec2 t = rectangle.xy + vec2(uv.x, mix(uv.y, 1.0-uv.y, flip)) * rectangle.zw;\n";
    fragment += array ? "vec4 c = texture(image,vec3(t,slice));\n" : "vec4 c = texture(image,t);\n";
    fragment += "if (gamma > 0.5) c.rgb = mix(12.92*c.rgb, 1.055*pow(max(c.rgb,vec3(0.0)),vec3(1.0/2.4))-0.055, step(vec3(0.0031308),c.rgb));\n"
                "c.a = mix(1.0,c.a,use_alpha); color = c * color_scale + color_bias; }";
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
            glGetUniformLocation(p, "color_scale"), glGetUniformLocation(p, "color_bias")};
}

} // namespace pocketxr
