#version 450
// AMD FidelityFX Super Resolution 1.0 - FP16 (mediump) EASU + RCAS (ported from Ludashi 6d431b6/6700541).
// Algorithm specification: AMD GPUOpen FidelityFX-FSR (ffx_fsr1.h), MIT License.
// Runs pure 5-tap RCAS when 1:1 (skips EASU), and true 12-tap directional EASU +
// zero-extra-fetch RCAS when upscaling inside the single-pass Vulkan renderer contract.

precision mediump float;
precision highp int;

layout(push_constant) uniform PC {
    float ndcX0;
    float ndcY0;
    float ndcX1;
    float ndcY1;
    int   useTexAlpha;
    float srcW;
    float srcH;
    float outW;
    float outH;
    int   effectId;
    float sharpness;
} pc;

layout(binding = 0) uniform mediump sampler2D texSampler;
layout(location = 0) in highp vec2 fragTexCoord;
layout(location = 0) out vec4 outColor;

const mediump float FSR_RCAS_LIMIT = 0.25 - (1.0 / 16.0);

mediump float fastRecip(mediump float x) {
    return 1.0 / max(abs(x), 1e-4);
}

mediump float lumaProxy(mediump vec3 rgb) {
    return (0.5 * rgb.b) + (0.5 * rgb.r) + rgb.g;
}

// Accumulates gradient direction and length feature from one 3x3 cross.
void fsrEasuSet(inout mediump vec2 dir, inout mediump float len, mediump vec2 pp,
                bool biS, bool biT, bool biU, bool biV,
                mediump float lA, mediump float lB, mediump float lC,
                mediump float lD, mediump float lE) {
    mediump float w = 0.0;
    if (biS) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT) w = pp.x * (1.0 - pp.y);
    if (biU) w = (1.0 - pp.x) * pp.y;
    if (biV) w = pp.x * pp.y;

    mediump float dc = lD - lC;
    mediump float cb = lC - lB;
    mediump float lenX = max(abs(dc), abs(cb));
    lenX = 1.0 / max(lenX, 1e-4);
    mediump float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = clamp(abs(dirX) * lenX, 0.0, 1.0);
    lenX *= lenX;
    len += lenX * w;

    mediump float ec = lE - lC;
    mediump float ca = lC - lA;
    mediump float lenY = max(abs(ec), abs(ca));
    lenY = 1.0 / max(lenY, 1e-4);
    mediump float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) * lenY, 0.0, 1.0);
    lenY *= lenY;
    len += lenY * w;
}

// Evaluates one elliptical Lanczos-2-like tap rotated along the detected edge.
void fsrEasuTap(inout mediump vec3 aC, inout mediump float aW, mediump vec2 off,
                mediump vec2 dir, mediump vec2 len, mediump float lob,
                mediump float clp, mediump vec3 c) {
    mediump vec2 v;
    v.x = (off.x * dir.x) + (off.y * dir.y);
    v.y = (off.x * (-dir.y)) + (off.y * dir.x);
    v *= len;
    mediump float d2 = min(dot(v, v), clp);

    mediump float wB = (0.4 * d2) - 1.0;
    mediump float wA = (lob * d2) - 1.0;
    wB *= wB;
    wA *= wA;
    wB = (1.5625 * wB) - 0.5625;
    mediump float w = wB * wA;

    aC += c * w;
    aW += w;
}

// AMD FidelityFX RCAS on a 5-tap cross, FP16-safe (1e-4 guards prevent subnormal FTZ).
mediump vec3 fsrRcas5(mediump vec3 e, mediump vec3 b, mediump vec3 d,
                      mediump vec3 f, mediump vec3 h, mediump float sharp) {
    mediump float bL = lumaProxy(b);
    mediump float dL = lumaProxy(d);
    mediump float eL = lumaProxy(e);
    mediump float fL = lumaProxy(f);
    mediump float hL = lumaProxy(h);

    mediump float nz = 0.25 * (bL + dL + fL + hL) - eL;
    mediump float maxL = max(max(max(bL, dL), max(fL, hL)), eL);
    mediump float minL = min(min(min(bL, dL), min(fL, hL)), eL);
    nz = clamp(abs(nz) / max(maxL - minL, 1e-4), 0.0, 1.0);
    nz = -0.5 * nz + 1.0;

    mediump vec3 mn4 = min(min(b, d), min(f, h));
    mediump vec3 mx4 = max(max(b, d), max(f, h));

    const mediump vec2 peakC = vec2(1.0, -4.0);
    mediump vec3 hitMin = mn4 / max(4.0 * mx4, vec3(1e-4));
    mediump vec3 hitMax = (peakC.x - mx4) / min(4.0 * mn4 + peakC.y, vec3(-1e-4));
    mediump vec3 lobeRGB = max(-hitMin, hitMax);
    mediump float lobe = max(-FSR_RCAS_LIMIT, min(max(max(lobeRGB.r, lobeRGB.g), lobeRGB.b), 0.0));

    mediump float stops = mix(2.0, 0.0, clamp(sharp, 0.0, 1.0));
    mediump float scale = exp2(-stops);
    lobe *= scale * nz;

    mediump float rcpL = 1.0 / max(4.0 * lobe + 1.0, 1e-4);
    return clamp((lobe * (b + d + f + h) + e) * rcpL, 0.0, 1.0);
}

void main() {
    highp vec2 srcSize = max(vec2(pc.srcW, pc.srcH), vec2(1.0));
    highp vec2 dstSize = max(vec2(pc.outW, pc.outH), vec2(1.0));
    ivec2 maxCoord = ivec2(max(int(srcSize.x + 0.5) - 1, 0), max(int(srcSize.y + 0.5) - 1, 0));
    mediump float sharp = clamp(pc.sharpness, 0.0, 1.0);

    // 1:1 resolution: skip EASU completely and run pure FP16 5-tap RCAS.
    if (abs(srcSize.x - dstSize.x) < 0.5 && abs(srcSize.y - dstSize.y) < 0.5) {
        ivec2 coord = clamp(ivec2(floor(fragTexCoord * srcSize)), ivec2(0), maxCoord);
        mediump vec4 e4 = texelFetch(texSampler, coord, 0);
        mediump vec3 b  = texelFetch(texSampler, clamp(coord + ivec2( 0, -1), ivec2(0), maxCoord), 0).rgb;
        mediump vec3 d  = texelFetch(texSampler, clamp(coord + ivec2(-1,  0), ivec2(0), maxCoord), 0).rgb;
        mediump vec3 f  = texelFetch(texSampler, clamp(coord + ivec2( 1,  0), ivec2(0), maxCoord), 0).rgb;
        mediump vec3 h  = texelFetch(texSampler, clamp(coord + ivec2( 0,  1), ivec2(0), maxCoord), 0).rgb;
        mediump vec3 rgb = fsrRcas5(e4.rgb, b, d, f, h, sharp);
        outColor = vec4(rgb, (pc.useTexAlpha != 0) ? e4.a : 1.0);
        return;
    }

    // Upscaling path: keep coordinate math highp so large displays never quantize texel positions.
    highp vec2 pp = fragTexCoord * srcSize - vec2(0.5);
    highp vec2 fp = floor(pp);
    mediump vec2 ppM = vec2(pp - fp);
    ivec2 base = ivec2(fp);

    // 12-tap neighborhood centered around (fp.x, fp.y):
    //     b c
    //   e f g h
    //   i j k l
    //     n o
    mediump vec3 b = texelFetch(texSampler, clamp(base + ivec2( 0, -1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 c = texelFetch(texSampler, clamp(base + ivec2( 1, -1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 e = texelFetch(texSampler, clamp(base + ivec2(-1,  0), ivec2(0), maxCoord), 0).rgb;
    mediump vec4 f4 = texelFetch(texSampler, clamp(base + ivec2( 0,  0), ivec2(0), maxCoord), 0);
    mediump vec3 f = f4.rgb;
    mediump vec3 g = texelFetch(texSampler, clamp(base + ivec2( 1,  0), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 h = texelFetch(texSampler, clamp(base + ivec2( 2,  0), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 i = texelFetch(texSampler, clamp(base + ivec2(-1,  1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 j = texelFetch(texSampler, clamp(base + ivec2( 0,  1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 k = texelFetch(texSampler, clamp(base + ivec2( 1,  1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 l = texelFetch(texSampler, clamp(base + ivec2( 2,  1), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 n = texelFetch(texSampler, clamp(base + ivec2( 0,  2), ivec2(0), maxCoord), 0).rgb;
    mediump vec3 o = texelFetch(texSampler, clamp(base + ivec2( 1,  2), ivec2(0), maxCoord), 0).rgb;

    mediump float bL = lumaProxy(b);
    mediump float cL = lumaProxy(c);
    mediump float eL = lumaProxy(e);
    mediump float fL = lumaProxy(f);
    mediump float gL = lumaProxy(g);
    mediump float hL = lumaProxy(h);
    mediump float iL = lumaProxy(i);
    mediump float jL = lumaProxy(j);
    mediump float kL = lumaProxy(k);
    mediump float lL = lumaProxy(l);
    mediump float nL = lumaProxy(n);
    mediump float oL = lumaProxy(o);

    mediump vec2 dir = vec2(0.0);
    mediump float len = 0.0;
    fsrEasuSet(dir, len, ppM, true,  false, false, false, bL, eL, fL, gL, jL);
    fsrEasuSet(dir, len, ppM, false, true,  false, false, cL, fL, gL, hL, kL);
    fsrEasuSet(dir, len, ppM, false, false, true,  false, fL, iL, jL, kL, nL);
    fsrEasuSet(dir, len, ppM, false, false, false, true,  gL, jL, kL, lL, oL);

    mediump vec2 dir2 = dir * dir;
    mediump float dirR = dir2.x + dir2.y;
    bool zro = dirR < (1.0 / 32768.0);
    dirR = inversesqrt(max(dirR, 1.0 / 32768.0));
    dirR = zro ? 1.0 : dirR;
    dir.x = zro ? 1.0 : dir.x;
    dir *= dirR;

    len = len * 0.5;
    len *= len;
    mediump float stretch = dot(dir, dir) * fastRecip(max(abs(dir.x), abs(dir.y)));
    mediump vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    mediump float lob = 0.5 + (((1.0 / 4.0) - 0.04) - 0.5) * len;
    mediump float clp = 1.0 / max(lob, 1e-4);

    mediump vec3 min4 = min(min(f, g), min(j, k));
    mediump vec3 max4 = max(max(f, g), max(j, k));

    mediump vec3 aC = vec3(0.0);
    mediump float aW = 0.0;
    fsrEasuTap(aC, aW, vec2( 0.0, -1.0) - ppM, dir, len2, lob, clp, b);
    fsrEasuTap(aC, aW, vec2( 1.0, -1.0) - ppM, dir, len2, lob, clp, c);
    fsrEasuTap(aC, aW, vec2(-1.0,  1.0) - ppM, dir, len2, lob, clp, i);
    fsrEasuTap(aC, aW, vec2( 0.0,  1.0) - ppM, dir, len2, lob, clp, j);
    fsrEasuTap(aC, aW, vec2( 0.0,  0.0) - ppM, dir, len2, lob, clp, f);
    fsrEasuTap(aC, aW, vec2(-1.0,  0.0) - ppM, dir, len2, lob, clp, e);
    fsrEasuTap(aC, aW, vec2( 1.0,  1.0) - ppM, dir, len2, lob, clp, k);
    fsrEasuTap(aC, aW, vec2( 2.0,  1.0) - ppM, dir, len2, lob, clp, l);
    fsrEasuTap(aC, aW, vec2( 2.0,  0.0) - ppM, dir, len2, lob, clp, h);
    fsrEasuTap(aC, aW, vec2( 1.0,  0.0) - ppM, dir, len2, lob, clp, g);
    fsrEasuTap(aC, aW, vec2( 1.0,  2.0) - ppM, dir, len2, lob, clp, o);
    fsrEasuTap(aC, aW, vec2( 0.0,  2.0) - ppM, dir, len2, lob, clp, n);

    mediump vec3 easu = clamp(min(max4, max(min4, aC / max(aW, 1e-4))), 0.0, 1.0);
    // Zero-extra-fetch inline RCAS over the already-loaded 2x2 quad (single-pass contract).
    mediump vec3 rgb = (sharp > 0.01) ? fsrRcas5(easu, f, g, j, k, sharp) : easu;
    outColor = vec4(rgb, (pc.useTexAlpha != 0) ? f4.a : 1.0);
}
