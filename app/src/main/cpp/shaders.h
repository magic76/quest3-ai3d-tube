#pragma once

// GLSL ES 3.00 DIBR Stereoscopic 2D-to-3D Cinema Shader
// Module 3 (Workstream C) owns shader quality improvements (edge smoothing, hole filling, curved screen).

static const char* kCinemaVertexShader = R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;

uniform mat4 uMvp;
out vec2 vUv;

void main() {
    vUv = aUv;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)GLSL";

static const char* kCinemaFragmentShader = R"GLSL(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;

in vec2 vUv;
out vec4 fragColor;

uniform samplerExternalOES uVideoTex;
uniform sampler2D uDepthTex;
uniform float uEyeSign;       // -1.0 = left eye, +1.0 = right eye
uniform float uDepthStrength; // e.g. 0.025 (conservative stereo parallax)
uniform int uMode3d;          // 1 = 3D stereo, 0 = flat 2D

float sampleSmoothedDepth(vec2 uv) {
    vec2 px = vec2(1.0 / 256.0);
    float c = texture(uDepthTex, uv).r * 0.40;
    float n = texture(uDepthTex, uv + vec2(0.0, px.y)).r * 0.15;
    float s = texture(uDepthTex, uv - vec2(0.0, px.y)).r * 0.15;
    float e = texture(uDepthTex, uv + vec2(px.x, 0.0)).r * 0.15;
    float w = texture(uDepthTex, uv - vec2(px.x, 0.0)).r * 0.15;
    return c + n + s + e + w;
}

void main() {
    vec2 uv = vUv;
    if (uMode3d == 1) {
        // Depth in [0..1], centered around 0.5 so midrange sits at screen plane
        float depth = sampleSmoothedDepth(uv);
        float shift = (depth - 0.5) * uDepthStrength * uEyeSign;
        uv.x = clamp(uv.x + shift, 0.002, 0.998);
    }
    fragColor = texture(uVideoTex, uv);
}
)GLSL";
