// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "render/renderer.h"

#include <algorithm>
#include <cmath>

namespace cutefish::render {

namespace {
std::optional<Color> s_opaqueBackdrop;
GlobalGlassOverride s_globalGlassOverride;
std::optional<base::PointF> s_globalGlassPointer;

constexpr double kGlassPace[] = {0.000, 0.048, 0.116, 0.174, 0.249, 0.314, 0.361,
                                 0.398, 0.435, 0.469, 0.500, 0.587, 0.630, 0.666,
                                 0.701, 0.739, 0.781, 0.827, 0.879, 0.931, 1.000};

float glassQuantized(double value)
{
    return float(std::round(value * 256.0) / 256.0);
}

float tintQuantized(double value)
{
    return glassQuantized(std::round(std::clamp(value, 0.0, 1.0) * 65535.0) / 65535.0);
}
}

std::optional<Color> opaqueBackdrop()
{
    return s_opaqueBackdrop;
}

void setOpaqueBackdrop(std::optional<Color> color)
{
    s_opaqueBackdrop = color;
}

void setGlobalGlassOverride(const GlobalGlassOverride &override)
{
    GlobalGlassOverride clamped = override;
    clamped.blur = float(std::clamp(std::isfinite(clamped.blur) ? double(clamped.blur) : 0.5, 0.0, 1.0));
    s_globalGlassOverride = clamped;
}

const GlobalGlassOverride &globalGlassOverride()
{
    return s_globalGlassOverride;
}

void setGlobalGlassPointer(std::optional<base::PointF> logicalPosition)
{
    s_globalGlassPointer = logicalPosition;
}

std::optional<base::PointF> globalGlassPointer()
{
    return s_globalGlassPointer;
}

double glassRampAmount(double tint)
{
    const int last = int(std::size(kGlassPace)) - 1;
    const double x = std::clamp(tint, 0.0, 1.0) * last;
    const int i = std::min(int(std::floor(x)), last - 1);
    return kGlassPace[i] + (x - i) * (kGlassPace[i + 1] - kGlassPace[i]);
}

double glassRampBlend(double amount, double clearValue, double defaultValue, double tintedValue)
{
    const double d0 = 2.0 * (defaultValue - clearValue);
    const double d1 = 2.0 * (tintedValue - defaultValue);
    const double middle = d0 * d1 > 0 ? 2.0 * d0 * d1 / (d0 + d1) : 0.0;
    const bool upper = amount > 0.5;
    const double t = upper ? 2.0 * amount - 1.0 : 2.0 * amount;
    const double y0 = upper ? defaultValue : clearValue;
    const double y1 = upper ? tintedValue : defaultValue;
    const double m0 = 0.5 * (upper ? middle : d0);
    const double m1 = 0.5 * (upper ? d1 : middle);
    const double t2 = t * t;
    const double t3 = t2 * t;
    return (2.0 * t3 - 3.0 * t2 + 1.0) * y0 + (t3 - 2.0 * t2 + t) * m0
            + (3.0 * t2 - 2.0 * t3) * y1 + (t3 - t2) * m1;
}

GlassParams applyGlobalGlass(const GlassParams &builtIn, bool dark, float rim, float maxBevel,
                             float maxDepth, float maxDisplacement)
{
    if (!s_globalGlassOverride.macos || opaqueBackdrop())
        return builtIn;
    const double amount = glassRampAmount(s_globalGlassOverride.blur);
    const auto blend = [amount](double clear, double middle, double tinted) {
        return glassRampBlend(amount, clear, middle, tinted);
    };
    GlassParams glass = builtIn;
    glass.enabled = true;
    glass.blurSigma = glassQuantized(blend(2.4, 4.5, 10.0));
    glass.bevel = glassQuantized(std::min(double(maxBevel), builtIn.bevel > 0 ? double(builtIn.bevel) : double(maxBevel)));
    glass.depth = glassQuantized(std::min(double(maxDepth), builtIn.depth > 0 ? double(builtIn.depth) : double(maxDepth)));
    glass.profile = glassQuantized(2.5);
    glass.displacement = glassQuantized(std::min(double(maxDisplacement), blend(30.0, 22.0, 4.0)));
    glass.chroma = glassQuantized(blend(0.035, 0.02, 0.0));
    glass.saturation = glassQuantized(blend(1.45, 1.25, 1.08));
    glass.specularIntensity = glassQuantized(blend(0.22, 0.14, 0.04));
    glass.shininess = glassQuantized(blend(52.0, 38.0, 18.0));
    glass.sheen = glassQuantized(blend(0.08, 0.05, 0.02));
    glass.ambientOcclusion = glassQuantized(blend(0.035, 0.025, 0.015));
    glass.ambientOcclusionRadius = glassQuantized(blend(4.0, 3.5, 3.0));
    glass.rim = glassQuantized(std::max(double(builtIn.rim), double(rim)));
    glass.rimStyle = GlassRim::Reflection;
    glass.adaptive = glassQuantized(1.0);
    if (dark) {
        glass.tintRed = tintQuantized(0.11);
        glass.tintGreen = tintQuantized(0.12);
        glass.tintBlue = tintQuantized(0.15);
        glass.tintAlpha = tintQuantized(blend(0.14, 0.32, 0.60));
    } else {
        glass.tintRed = tintQuantized(0.98);
        glass.tintGreen = tintQuantized(0.99);
        glass.tintBlue = tintQuantized(1.0);
        glass.tintAlpha = tintQuantized(blend(0.16, 0.34, 0.64));
    }
    return glass;
}

const Renderer::TextureSet& Renderer::cachedTextureSet(const std::string& key,
                                                       const std::function<TextureSet()>& make)
{
    const auto found =
        std::find_if(m_textureCache.begin(), m_textureCache.end(), [&](const auto& item) {
            return item.key == key;
        });
    if (found != m_textureCache.end()) {
        m_textureCache.splice(m_textureCache.begin(), m_textureCache, found);
        return m_textureCache.front().textures;
    }

    // Factory only rasterizes/uploads; it must not call back into the scene.
    auto textures = make();
    ++m_textureCacheMisses;
    if (m_textureCache.size() == textureCacheLimit)
        m_textureCache.pop_back();
    m_textureCache.push_front({key, std::move(textures)});
    return m_textureCache.front().textures;
}

} // namespace cutefish::render
