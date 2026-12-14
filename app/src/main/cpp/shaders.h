#pragma once

// Cinema/depth UVs are top-left origin. SurfaceTexture's matrix consumes GL
// bottom-left UVs and handles producer crop, rotation and vertical inversion.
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
uniform mat4 uVideoTransform;
uniform float uEyeSign;
uniform float uDepthStrength;
uniform int uMode3d;

float depthAt(vec2 p) {
    // DepthEma uploads GL bottom-left origin (row 0 = bottom), while vUv.y=0 is top!
    return texture(uDepthTex, vec2(clamp(p.x, 0.0, 1.0), 1.0 - clamp(p.y, 0.0, 1.0))).r;
}
float smoothDepth(vec2 p) {
    vec2 px = 1.0 / vec2(textureSize(uDepthTex, 0));
    float c = depthAt(p);
    float total = c * 4.0;
    float weight = 4.0;
    // Avoid mixing foreground and background across strong depth edges.
    for (int i = 0; i < 4; ++i) {
        vec2 offset = i == 0 ? vec2(px.x, 0) : i == 1 ? vec2(-px.x, 0)
                    : i == 2 ? vec2(0, px.y) : vec2(0, -px.y);
        float d = depthAt(p + offset);
        float w = 1.0 - smoothstep(0.04, 0.15, abs(d - c));
        total += d * w;
        weight += w;
    }
    return total / weight;
}
float disparity(float d) { return (d - 0.5) * uDepthStrength * uEyeSign; }
vec2 sourceUV(vec2 uv) {
    return (uVideoTransform * vec4(clamp(uv.x, 0.0, 1.0),
              1.0 - clamp(uv.y, 0.0, 1.0), 0.0, 1.0)).xy;
}
void main() {
    vec2 uv = vUv;
    if (uMode3d == 1 && uDepthStrength > 0.0) {
        float d = smoothDepth(uv);
        float shift = disparity(d);
        vec2 candidate = uv + vec2(shift, 0);
        float warpedDepth = depthAt(candidate);
        // Inverse-warp consistency: if a foreground/background jump leaves a
        // hole, prefer a nearby background sample over stretching foreground.
        float err = abs(candidate.x - disparity(warpedDepth) - uv.x);
        if (abs(warpedDepth - d) > 0.10 && err > 0.0015) {
            float stepX = max(1.0 / float(textureSize(uDepthTex, 0).x), abs(shift) * 0.5);
            float bestDepth = warpedDepth;
            for (int i = 1; i <= 3; ++i) {
                vec2 q = uv + vec2(float(i) * stepX * -uEyeSign, 0);
                float qDepth = depthAt(q);
                if (q.x >= 0.0 && q.x <= 1.0 && qDepth < bestDepth) {
                    candidate = q;
                    bestDepth = qDepth;
                }
            }
            // Fade the warp at unresolved edges rather than expose a hole.
            if (bestDepth >= warpedDepth - 0.03)
                candidate = mix(uv, candidate, 0.25);
        }
        float border = smoothstep(0.0, max(0.002, uDepthStrength * 0.5),
                                  min(uv.x, 1.0 - uv.x));
        uv = mix(uv, candidate, border);
    }
    fragColor = texture(uVideoTex, sourceUV(uv));
}
)GLSL";

// Bottom framebuffer row samples the TOP video row, so glReadPixels returns
// a top-down tightly packed RGBA image without a CPU vertical flip.
static const char* kSampleVertexShader = R"GLSL(#version 300 es
precision highp float;
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
}
)GLSL";
static const char* kSampleFragmentShader = R"GLSL(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform samplerExternalOES uVideoTex;
uniform mat4 uVideoTransform;
void main() {
    vec2 uv = (uVideoTransform * vec4(vUv.x, 1.0 - vUv.y, 0, 1)).xy;
    fragColor = vec4(texture(uVideoTex, uv).rgb, 1.0);
}
)GLSL";
