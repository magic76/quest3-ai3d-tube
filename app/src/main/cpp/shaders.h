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
    // DepthEma uploads GL bottom-left origin (row 0 = bottom), while vUv.y=0 is top.
    return texture(uDepthTex, vec2(clamp(p.x, 0.0, 1.0), 1.0 - clamp(p.y, 0.0, 1.0))).r;
}

// Wide, soft 9-tap Gaussian depth blur: eliminates sharp foreground/background
// step discontinuities that cause visible "halo / glow" bands around people.
float softDepth(vec2 p) {
    vec2 stepUv = 2.5 / vec2(textureSize(uDepthTex, 0));
    float d = depthAt(p) * 0.250;
    d += depthAt(p + vec2( stepUv.x, 0.0)) * 0.125;
    d += depthAt(p + vec2(-stepUv.x, 0.0)) * 0.125;
    d += depthAt(p + vec2(0.0,  stepUv.y)) * 0.125;
    d += depthAt(p + vec2(0.0, -stepUv.y)) * 0.125;
    d += depthAt(p + vec2( stepUv.x,  stepUv.y)) * 0.0625;
    d += depthAt(p + vec2(-stepUv.x,  stepUv.y)) * 0.0625;
    d += depthAt(p + vec2( stepUv.x, -stepUv.y)) * 0.0625;
    d += depthAt(p + vec2(-stepUv.x, -stepUv.y)) * 0.0625;
    return d;
}

vec2 sourceUV(vec2 uv) {
    return (uVideoTransform * vec4(clamp(uv.x, 0.0, 1.0),
              1.0 - clamp(uv.y, 0.0, 1.0), 0.0, 1.0)).xy;
}

void main() {
    vec2 uv = vUv;
    if (uMode3d == 1 && uDepthStrength > 0.0) {
        // Pure smooth continuous parallax warp (no hard branch jumps = zero halo!)
        float d = softDepth(uv);
        float shift = (d - 0.5) * uDepthStrength * uEyeSign;
        float border = smoothstep(0.0, max(0.015, uDepthStrength * 1.5),
                                  min(uv.x, 1.0 - uv.x));
        uv.x = clamp(uv.x + shift * border, 0.001, 0.999);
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
