varying vec2 vTexCoord;
uniform sampler2D uTexture;
uniform vec4 uSampleRect;
// How far into the texture the capture reaches; the rest of it is stale.
uniform vec2 uSampleLimit;
uniform vec2 uSize;
uniform vec2 uCoverage;
// The blurred backdrop's texels, fewer than the coverage's pixels for a wide blur.
uniform vec2 uBackdropSize;
uniform float uRadius;
uniform float uBevel;
uniform float uDepth;
uniform float uEta;
uniform float uProfile;
uniform float uDisplacement;
uniform float uChroma;
uniform vec3 uLight;
uniform vec3 uSpecular;
uniform vec2 uAmbient;
uniform float uSaturation;
// Intensity, and one logical pixel in device pixels.
uniform vec2 uRim;
// Above a half the lit edge reflects what lies across the glass.
uniform float uRimReflects;
uniform vec4 uTint;
uniform float uOpacity;
// In device pixels; a client shape masks the quad.
uniform vec4 uLens;
uniform sampler2D uShape;
uniform float uHasShape;
// 0 preserves baseline glass; (0, 1] enables macOS 27 adaptive luminance/vibrancy.
uniform float uAdaptive;
// xy: pointer relative to quad top-left in device pixels; z: active flag.
uniform vec3 uPointer;

float roundRect(vec2 p, vec2 halfSize, float r) {
    return roundedDistance(p, vec4(-halfSize, halfSize * 2.0), vec2(r));
}

// Superellipse surface: flat on top, rolling off to nothing over one band.
float height(float sd, float band) {
    float t = clamp(-sd / band, 0.0, 1.0);
    float n = max(uProfile, 1.01);
    return pow(max(1.0 - pow(1.0 - t, n), 0.0), 1.0 / n) * uDepth;
}

vec2 outwardAt(vec2 p, vec2 halfSize, float r) {
    vec2 radius = cornerExtent(vec2(r), halfSize);
    vec2 edge = abs(p) - halfSize;
    vec2 q = edge + radius;
    if (min(radius.x, radius.y) <= 0.0 || min(q.x, q.y) <= 0.0)
        return edge.x > edge.y ? vec2(sign(p.x), 0.0) : vec2(0.0, sign(p.y));
    return sign(p) * cornerNormal(q / radius, radius);
}

// One forward sample cannot straddle the corner rounding; the slope is capped
// since a superellipse edge is unboundedly steep.
vec3 normalAt(vec2 p, vec2 halfSize, float r, float band) {
    vec2 outward = outwardAt(p, halfSize, r);
    float slope = height(roundRect(p + outward, halfSize, r), band)
                - height(roundRect(p, halfSize, r), band);
    float limit = uDepth / max(band * 0.7, 1.0);
    return normalize(vec3(-outward * clamp(slope, -limit, limit), 1.0));
}

// A shape reaching past the lens continues its nearest edge.
vec2 insideLens(vec2 p, vec2 halfSize, float r) {
    float sd = roundRect(p, halfSize, r);
    return sd > 0.0 ? p - outwardAt(p, halfSize, r) * (sd + 0.5) : p;
}

// The z floor bounds it smoothly; a hard clamp would alias along the lip.
vec2 lensOffset(vec2 p, vec2 halfSize, float r, float band) {
    p = insideLens(p, halfSize, r);
    vec3 ray = refract(vec3(0.0, 0.0, -1.0), normalAt(p, halfSize, r, band), uEta);
    if (length(ray) < 0.0001)
        return vec2(0.0);
    return ray.xy / max(-ray.z, 0.45) * uDisplacement;
}

vec3 backdrop(vec2 uv) {
    return texture2D(uTexture, vec2(uv.x, 1.0 - uv.y)).rgb;
}

// Sample each ray before averaging, to keep the pixel footprint across
// high-contrast edges.
vec3 refractedAt(vec2 p, vec2 offset, vec2 halfSize, float r, float band,
                 vec2 uv, vec2 texel, vec2 margin) {
    vec2 bend = lensOffset(p + offset, halfSize, r, band);
    float reach = min(uCoverage.x, uCoverage.y) * 0.35;
    if (length(bend) > reach)
        bend = normalize(bend) * reach;
    vec2 duv = bend / uCoverage;
    vec2 sampleUv = uv + offset * texel;
    vec3 color;
    if (uChroma <= 0.0) {
        color = backdrop(clamp(sampleUv + duv, margin, uSampleLimit - margin));
    } else {
        color.r = backdrop(clamp(sampleUv + duv * (1.0 + uChroma), margin, uSampleLimit - margin)).r;
        color.g = backdrop(clamp(sampleUv + duv, margin, uSampleLimit - margin)).g;
        color.b = backdrop(clamp(sampleUv + duv * (1.0 - uChroma), margin, uSampleLimit - margin)).b;
    }
    return color;
}

void shade() {
    vec2 halfSize = uLens.zw * 0.5;
    vec2 p = vTexCoord * uSize - uLens.xy - halfSize;
    float r = clamp(uRadius, 0.0, min(halfSize.x, halfSize.y));
    float sd = roundRect(p, halfSize, r);
    // The roll-off band is bounded so the glass cannot keep curving towards the
    // middle of a large surface.
    float band = clamp(uBevel > 0.0 ? uBevel : r, 1.0, min(halfSize.x, halfSize.y));

    vec2 uv = uSampleRect.xy + vTexCoord * uSampleRect.zw;
    // Bilinear filtering must not reach past what was captured.
    vec2 margin = 1.2 / uBackdropSize;
    vec3 refracted;
    if (abs(uDisplacement) < 0.0001) {
        if (uBackdropSize.x < uCoverage.x * 0.99 || uBackdropSize.y < uCoverage.y * 0.99) {
            refracted = backdrop(clamp(uv, margin, uSampleLimit - margin));
        } else {
            vec2 texel = mix(0.75, 2.5, clamp(1.0 + sd / band, 0.0, 1.0)) / uCoverage;
            refracted = 0.25 * (
                backdrop(clamp(uv + vec2(0.375, -0.125) * texel, margin, uSampleLimit - margin)) +
                backdrop(clamp(uv + vec2(0.125, 0.375) * texel, margin, uSampleLimit - margin)) +
                backdrop(clamp(uv + vec2(-0.375, 0.125) * texel, margin, uSampleLimit - margin)) +
                backdrop(clamp(uv + vec2(-0.125, -0.375) * texel, margin, uSampleLimit - margin)));
        }
    } else {
        // Over the lip the offset changes so fast that neighbouring pixels read far
        // apart in the backdrop, so widen the sampling footprint there.
        vec2 texel = mix(0.75, 2.5, clamp(1.0 + sd / band, 0.0, 1.0)) / uCoverage;
        refracted = 0.25 * (
            refractedAt(p, vec2(0.375, -0.125), halfSize, r, band, uv, texel, margin) +
            refractedAt(p, vec2(0.125, 0.375), halfSize, r, band, uv, texel, margin) +
            refractedAt(p, vec2(-0.375, 0.125), halfSize, r, band, uv, texel, margin) +
            refractedAt(p, vec2(-0.125, -0.375), halfSize, r, band, uv, texel, margin));
    }

    float luma = dot(refracted, vec3(0.2126, 0.7152, 0.0722));
    vec3 color;
    if (uAdaptive > 0.0) {
        // Gentle highlight roll-off keeps bright wallpaper/window edges from
        // clipping saturated vibrancy into muddy or neon patches.
        float vibScale = mix(uSaturation, 1.0, smoothstep(0.76, 1.0, luma) * 0.45 * uAdaptive);
        refracted = max(mix(vec3(luma), refracted, vibScale), 0.0);
        float tintLuma = dot(uTint.rgb, vec3(0.2126, 0.7152, 0.0722));
        float adaptiveAlpha = uTint.a;
        if (tintLuma < 0.5) {
            // Dark glass over bright content: lift scrim softly and cool extreme
            // highlights slightly so white text stays crisp without looking muddy.
            float bright = smoothstep(0.42, 0.92, luma);
            refracted = mix(refracted, refracted / (1.0 + 0.28 * bright), uAdaptive * 0.85);
            adaptiveAlpha = clamp(adaptiveAlpha + 0.14 * bright * (1.0 - adaptiveAlpha) * uAdaptive, 0.0, 1.0);
        } else {
            // Light glass over dark content: ease raw white wash so it stays crisp
            // translucent glass instead of chalky milk-white.
            float darkBg = 1.0 - smoothstep(0.10, 0.50, luma);
            adaptiveAlpha = clamp(adaptiveAlpha - 0.08 * darkBg * adaptiveAlpha * uAdaptive, 0.0, 1.0);
        }
        color = mix(refracted, uTint.rgb, adaptiveAlpha);
    } else {
        refracted = max(mix(vec3(luma), refracted, uSaturation), 0.0);
        color = mix(refracted, uTint.rgb, uTint.a);
    }
    if (uAmbient.x > 0.0) {
        float occluded = 1.0 - smoothstep(0.0, max(uAmbient.y, 0.001), -sd);
        color *= 1.0 - occluded * uAmbient.x;
    }

    if (uSpecular.x > 0.0 || uSpecular.z > 0.0) {
        vec3 normal = normalAt(insideLens(p, halfSize, r), halfSize, r, band);
        vec3 lightDir = uLight;
        if (uAdaptive > 0.0 && uPointer.z > 0.5) {
            vec2 toPtr = uPointer.xy - (vTexCoord * uSize);
            float dist = length(toPtr);
            float influence = 0.30 * uAdaptive * exp(-dist / max(length(uSize) * 1.4, 240.0));
            vec3 ptrDir = normalize(vec3(toPtr / max(dist, 1.0), 0.55));
            lightDir = normalize(mix(uLight, ptrDir, influence));
        }
        vec3 reflected = reflect(-lightDir, normal);
        float specular = pow(max(reflected.z, 0.0), max(uSpecular.y, 1.0)) * uSpecular.x;
        float sheen = pow(max(dot(normal, lightDir), 0.0), 1.65) * uSpecular.z;

        // Screen blend, so light over a bright backdrop brightens towards white
        // instead of blowing out.
        vec3 lit = vec3(specular + sheen);
        color = color + lit - color * lit;
        float peak = max(color.r, max(color.g, color.b));
        if (peak > 1.0)
            color /= peak;
    }

    if (uRim.x > 0.0) {
        vec2 outward = outwardAt(insideLens(p, halfSize, r), halfSize, r);
        bool reflects = uRimReflects > 0.5;
        // Surface-local y grows downwards, so the top faces -y.
        float facing = outward.y * outward.y;
        float lit;
        if (uAdaptive > 0.0 && reflects) {
            // Match macOS Liquid Glass: crisp white top/bottom rim with a slight
            // diagonal (~20 deg) key bias that tapers smoothly before the left
            // and right midpoints instead of wrapping brightly down the sides.
            vec2 diag = normalize(vec2(-0.35, -0.937));
            float diagCatch = pow(abs(dot(outward, diag)), 3.2);
            float horizEdge = pow(abs(outward.y), 2.8);
            float macosLit = clamp(0.82 * horizEdge + 0.18 * diagCatch, 0.0, 1.0);
            lit = mix(facing * facing, macosLit, uAdaptive);
        } else {
            lit = reflects ? facing * facing : abs(outward.y) * mix(1.0, 0.35, 0.5 + 0.5 * outward.y);
        }
        float inset = -sd;
        // Three quarters and half a logical pixel, never thinner than a device
        // pixel; macOS adaptive mode places the white lip right on the outer edge.
        float litWidth = max(mix(0.75, 0.78, uAdaptive) * uRim.y, 1.0);
        float shadeWidth = max(0.5 * uRim.y, 1.0);
        float litStart = reflects ? mix(shadeWidth * (1.0 - lit), 0.0, uAdaptive) : shadeWidth;
        float hairline = clamp(min(inset + 0.5, litStart + litWidth) - max(inset - 0.5, litStart), 0.0, 1.0);
        float glowFalloff = mix(1.7, 1.85, uAdaptive) * uRim.y;
        float glow = exp(-max(inset - litStart - litWidth, 0.0) / glowFalloff)
                   * clamp(inset + 0.5 - litStart, 0.0, 1.0);
        // The glow is additive; a body near white has no room for it.
        float headroom = 1.0 - smoothstep(0.88, 1.0, dot(color, vec3(0.2126, 0.7152, 0.0722)));
        float glowGain = reflects ? 0.11 : 0.075;
        color += uRim.x * lit * headroom * glowGain * glow;
        if (reflects) {
            // A strip a little wider than the highlight reflects what lies just
            // past the far edge, across the glass, softened in macOS mode so
            // saturated icons behind glass stay tasteful silvery-glass.
            float mirrorWidth = max(1.25 * uRim.y, 1.5);
            float mirror = clamp(min(inset + 0.5, litStart + mirrorWidth) - max(inset - 0.5, litStart), 0.0, 1.0);
            float reflected = uRim.x * lit * mirror * mix(1.0, 0.45, uAdaptive);
            vec2 high = uSampleLimit - margin;
            if (reflected > 0.0) {
                float across = min(2.0 * length(outward * halfSize) + 4.0 * uRim.y, 160.0 * uRim.y);
                vec3 far = backdrop(clamp(uv - outward * across / uCoverage, margin, high));
                float farSat = mix(2.2, 1.4, uAdaptive);
                far = max(mix(vec3(dot(far, vec3(0.2126, 0.7152, 0.0722))), far, farSat), 0.0);
                color = mix(color, min(color + far, vec3(1.0)), reflected);
            }
            if (uAdaptive > 0.0) {
                // Screen-blended crisp white rim that remains cleanly visible on
                // both dark and bright wallpaper stretches (matching macOS).
                float under = dot(backdrop(clamp(uv, margin, high)), vec3(0.2126, 0.7152, 0.0722));
                float whiteLip = uRim.x * lit * mix(0.28, 0.58, 1.0 - under) * hairline;
                color = 1.0 - (1.0 - color) * (1.0 - whiteLip);
            } else if (reflected > 0.0) {
                // The highlight only where the backdrop under the line, unbent, is dark.
                float under = dot(backdrop(clamp(uv, margin, high)), vec3(0.2126, 0.7152, 0.0722));
                color = mix(color, min(color + 0.32 * (1.0 - under), vec3(1.0)), uRim.x * lit * hairline);
            }
        } else {
            // Screened, not added: an added line clips to white and loses its
            // antialiasing.
            color = 1.0 - (1.0 - color) * (1.0 - uRim.x * lit * 0.43 * hairline);
        }
        float edgeFall = 1.0 - smoothstep(shadeWidth - 0.5, shadeWidth + 0.5, inset);
        if (uAdaptive > 0.0) {
            // Very subtle dark hairline shade on the sides where the white rim tapers
            // out (matching real macOS glass thickness without harsh black brackets).
            float sideShade = outward.x * outward.x * edgeFall;
            color = mix(color, color * (1.0 - 0.07 * uRim.x) - 0.02 * uRim.x, sideShade * uAdaptive);
        }
        float legacyMask = 1.0 - uAdaptive;
        if (legacyMask > 0.0) {
            float shade = (0.3 + 0.7 * outward.x * outward.x) * edgeFall;
            color = mix(color, color * (1.0 - 0.1 * uRim.x) - 0.05 * uRim.x, shade * legacyMask);
        }
        color = clamp(color, 0.0, 1.0);
    }

    // The clip's coverage masks the result, so the lens does not antialias its
    // own curved silhouette.
    float mask = uHasShape > 0.5 ? texture2D(uShape, vTexCoord).a : 1.0;
    gl_FragColor = vec4(max(color, vec3(0.0)), 1.0) * (mask * uOpacity);
}
