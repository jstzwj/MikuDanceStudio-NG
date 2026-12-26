#include "mikudancestudio/ray_config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace mikudancestudio::ray {
namespace {

std::string Trim(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

std::string ToLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool ParseBool(std::string_view val, bool& out) {
    const std::string l = ToLower(Trim(val));
    if (l == "1" || l == "true" || l == "yes" || l == "on") {
        out = true;
        return true;
    }
    if (l == "0" || l == "false" || l == "no" || l == "off") {
        out = false;
        return true;
    }
    return false;
}

bool ParseFloat(std::string_view val, float& out) {
    const std::string s = Trim(val);
    if (s.empty())
        return false;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (!end || end == s.c_str())
        return false;
    out = v;
    return true;
}

bool ParseUint(std::string_view val, std::uint32_t& out) {
    const std::string s = Trim(val);
    if (s.empty())
        return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 10);
    if (!end || end == s.c_str())
        return false;
    out = static_cast<std::uint32_t>(v);
    return true;
}

template <std::size_t N> bool ParseFloatArray(std::string_view val, std::array<float, N>& out) {
    std::string s(val);
    for (char& c : s) {
        if (c == ',' || c == ';')
            c = ' ';
    }
    std::istringstream iss(s);
    std::array<float, N> tmp{};
    for (std::size_t i = 0; i < N; ++i) {
        if (!(iss >> tmp[i]))
            return false;
    }
    out = tmp;
    return true;
}

bool ParseTonemap(std::string_view val, RayTonemapOperator& out) {
    const std::string l = ToLower(Trim(val));
    if (l == "0" || l == "linear") {
        out = RayTonemapOperator::Linear;
        return true;
    }
    if (l == "1" || l == "reinhard") {
        out = RayTonemapOperator::Reinhard;
        return true;
    }
    if (l == "2" || l == "hable") {
        out = RayTonemapOperator::Hable;
        return true;
    }
    if (l == "3" || l == "uncharted2") {
        out = RayTonemapOperator::Uncharted2;
        return true;
    }
    if (l == "4" || l == "hejl" || l == "hejl2015") {
        out = RayTonemapOperator::Hejl2015;
        return true;
    }
    if (l == "5" || l == "aces") {
        out = RayTonemapOperator::ACES;
        return true;
    }
    if (l == "6" || l == "naughtydog") {
        out = RayTonemapOperator::NaughtyDog;
        return true;
    }
    return false;
}

bool ParseAA(std::string_view val, RayAntiAliasingMode& out) {
    const std::string l = ToLower(Trim(val));
    if (l == "0" || l == "off" || l == "none") {
        out = RayAntiAliasingMode::Off;
        return true;
    }
    if (l == "1" || l == "fxaa") {
        out = RayAntiAliasingMode::FXAA;
        return true;
    }
    if (l == "2" || l == "smaa_low") {
        out = RayAntiAliasingMode::SMAALow;
        return true;
    }
    if (l == "3" || l == "smaa_medium") {
        out = RayAntiAliasingMode::SMAAMedium;
        return true;
    }
    if (l == "4" || l == "smaa_high" || l == "smaa") {
        out = RayAntiAliasingMode::SMAAHigh;
        return true;
    }
    if (l == "5" || l == "smaa_ultra") {
        out = RayAntiAliasingMode::SMAAUltra;
        return true;
    }
    if (l == "6" || l == "taa") {
        out = RayAntiAliasingMode::TAA;
        return true;
    }
    return false;
}

bool ParseLightType(std::string_view val, RayLightType& out) {
    const std::string l = ToLower(Trim(val));
    if (l == "0" || l == "point") {
        out = RayLightType::Point;
        return true;
    }
    if (l == "1" || l == "spot") {
        out = RayLightType::Spot;
        return true;
    }
    if (l == "2" || l == "sphere" || l == "sphere_area") {
        out = RayLightType::SphereArea;
        return true;
    }
    if (l == "3" || l == "rect" || l == "rect_area" || l == "ltc") {
        out = RayLightType::RectArea;
        return true;
    }
    return false;
}

} // namespace

void ApplyHybridQuality(RayConfig& config, HybridRtQuality quality) {
    if (quality == HybridRtQuality::Config)
        return;
    const bool fast = quality == HybridRtQuality::Performance;
    config.hybridHalfRes = true;
    config.hybridShadowSamples = 1;
    config.hybridRtaoSamples = 1;
    config.hybridSsrPtSamples = 1;
    config.hybridSvgfAtrousIterations = fast ? 1 : 2;
    config.hybridSurfelRaysPerSurfel = fast ? 2 : 4;
    config.hybridSurfelTimeSlice = fast ? 8 : 4;
}

bool ParseRayConfigText(std::string_view text, RayConfig& out, std::string* warning) {
    std::istringstream stream{std::string(text)};
    std::string line;
    std::size_t lineNo = 0;
    std::ostringstream warns;
    AmbientOcclusionMode ao = AmbientOcclusionMode::Inherit;
    bool hybridSpecified = false;

    auto warn = [&](const std::string& key) {
        warns << "line " << lineNo << ": invalid value for '" << key << "'\n";
    };

    while (std::getline(stream, line)) {
        ++lineNo;
        // Strip UTF-8 BOM on line 1
        if (lineNo == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        // Strip comments (# or //)
        if (const auto p = line.find('#'); p != std::string::npos)
            line.resize(p);
        if (const auto p = line.find("//"); p != std::string::npos)
            line.resize(p);
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed.front() == '[')
            continue;

        const auto eq = trimmed.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = ToLower(Trim(std::string_view(trimmed).substr(0, eq)));
        const std::string val = Trim(std::string_view(trimmed).substr(eq + 1));

        bool ok = true;
        if (key == "ao_mode") {
            const auto mode = ToLower(val);
            if (mode == "off")
                ao = AmbientOcclusionMode::Off;
            else if (mode == "gtao" || mode == "ssdo")
                ao = AmbientOcclusionMode::Gtao;
            else if (mode == "cortao")
                ao = AmbientOcclusionMode::Cortao;
            else if (mode == "rtao")
                ao = AmbientOcclusionMode::Rtao;
            else
                warn(key);
            continue;
        }
        if (key.rfind("svgf_", 0) == 0) {
            if (key == "svgf_enabled") {
                ok = ParseBool(val, out.svgfEnabled);
                out.svgfEnabledSpecified |= ok;
            } else if (key == "svgf_history_max")
                ok = ParseUint(val, out.svgfHistoryMax);
            else if (key == "svgf_depth_rel")
                ok = ParseFloat(val, out.svgfDepthRel);
            else if (key == "svgf_normal_dot")
                ok = ParseFloat(val, out.svgfNormalDot);
            else if (key == "svgf_alpha_min")
                ok = ParseFloat(val, out.svgfAlphaMin);
            if (!ok)
                warn(key);
            continue;
        }
        if (key.rfind("hybrid_", 0) == 0) {
            if (key == "hybrid_quality") {
                const auto preset = ToLower(Trim(val));
                if (preset == "balanced")
                    ApplyHybridQuality(out, HybridRtQuality::Balanced);
                else if (preset == "performance")
                    ApplyHybridQuality(out, HybridRtQuality::Performance);
                else
                    ok = false;
            } else if (key == "hybrid_rt_enabled") {
                ok = ParseBool(val, out.hybridRtEnabled);
                hybridSpecified |= ok;
            } else if (key == "hybrid_rt_shadows")
                ok = ParseBool(val, out.hybridRtShadows);
            else if (key == "hybrid_rtao") {
                ok = ParseBool(val, out.hybridRtao);
                if (ok && out.hybridRtao)
                    out.useCortao = false;
            } else if (key == "hybrid_surfel_gi")
                ok = ParseBool(val, out.hybridSurfelGi);
            else if (key == "hybrid_ssr_pt_fallback")
                ok = ParseBool(val, out.hybridSsrPtFallback);
            else if (key == "hybrid_svgf")
                ok = ParseBool(val, out.hybridSvgf);
            else if (key == "hybrid_half_res")
                ok = ParseBool(val, out.hybridHalfRes);
            else if (key == "hybrid_sun_angular_radius")
                ok = ParseFloat(val, out.hybridSunAngularRadius);
            else if (key == "hybrid_shadow_samples")
                ok = ParseUint(val, out.hybridShadowSamples);
            else if (key == "hybrid_rtao_radius")
                ok = ParseFloat(val, out.hybridRtaoRadius);
            else if (key == "hybrid_rtao_bias")
                ok = ParseFloat(val, out.hybridRtaoBias);
            else if (key == "hybrid_rtao_intensity")
                ok = ParseFloat(val, out.hybridRtaoIntensity);
            else if (key == "hybrid_rtao_samples")
                ok = ParseUint(val, out.hybridRtaoSamples);
            else if (key == "hybrid_svgf_atrous_iterations")
                ok = ParseUint(val, out.hybridSvgfAtrousIterations);
            else if (key == "hybrid_svgf_phi_color")
                ok = ParseFloat(val, out.hybridSvgfPhiColor);
            else if (key == "hybrid_svgf_phi_normal")
                ok = ParseFloat(val, out.hybridSvgfPhiNormal);
            else if (key == "hybrid_svgf_phi_depth")
                ok = ParseFloat(val, out.hybridSvgfPhiDepth);
            else if (key == "hybrid_svgf_temporal_alpha")
                ok = ParseFloat(val, out.hybridSvgfTemporalAlpha);
            else if (key == "hybrid_svgf_max_history")
                ok = ParseUint(val, out.hybridSvgfMaxHistory);
            else if (key == "hybrid_surfel_cell_size")
                ok = ParseFloat(val, out.hybridSurfelCellSize);
            else if (key == "hybrid_surfel_rays_per_surfel")
                ok = ParseUint(val, out.hybridSurfelRaysPerSurfel);
            else if (key == "hybrid_surfel_time_slice")
                ok = ParseUint(val, out.hybridSurfelTimeSlice);
            else if (key == "hybrid_surfel_ray_budget")
                ok = ParseUint(val, out.hybridSurfelRayBudget);
            else if (key == "hybrid_surfel_ray_guiding")
                ok = ParseBool(val, out.hybridSurfelRayGuiding);
            else if (key == "hybrid_surfel_gi_intensity")
                ok = ParseFloat(val, out.hybridSurfelGiIntensity);
            else if (key == "hybrid_surfel_max_radiance")
                ok = ParseFloat(val, out.hybridSurfelMaxRadiance);
            else if (key == "hybrid_ssr_pt_samples")
                ok = ParseUint(val, out.hybridSsrPtSamples);
            else if (key == "hybrid_ssr_max_radiance")
                ok = ParseFloat(val, out.hybridSsrMaxRadiance);
            if (!ok)
                warn(key);
            continue;
        }
        if (key == "enable_shadows")
            ok = ParseBool(val, out.enableShadows);
        else if (key == "enable_ssdo")
            ok = ParseBool(val, out.enableSSDO);
        else if (key == "enable_ssss")
            ok = ParseBool(val, out.enableSSSS);
        else if (key == "enable_ssr")
            ok = ParseBool(val, out.enableSSR);
        else if (key == "enable_bokeh_dof" || key == "enable_dof")
            ok = ParseBool(val, out.enableBokehDOF);
        else if (key == "enable_eye_adaptation")
            ok = ParseBool(val, out.enableEyeAdaptation);
        else if (key == "enable_bloom")
            ok = ParseBool(val, out.enableBloom);
        else if (key == "enable_fog")
            ok = ParseBool(val, out.enableFog);
        else if (key == "enable_outline")
            ok = ParseBool(val, out.enableOutline);
        else if (key == "transparent_forward" || key == "enable_transparent_forward")
            ok = ParseBool(val, out.transparentForward);
        else if (key == "rt_enabled" || key == "enable_software_rt" || key == "rt_shadows" ||
                 key == "rt_reflections" || key == "rt_ao_samples" ||
                 key == "rt_floor_reflectivity")
            ok = true; // Retired software-RT keys: ignored for older .ray.txt files.

        else if (key == "sun_direction")
            ok = ParseFloatArray(val, out.sunDirection);
        else if (key == "sun_color")
            ok = ParseFloatArray(val, out.sunColor);
        else if (key == "sun_intensity")
            ok = ParseFloat(val, out.sunIntensity);
        else if (key == "shadow_tint")
            ok = ParseFloatArray(val, out.shadowTint);
        else if (key == "env_shadow_strength")
            ok = ParseFloat(val, out.envShadowStrength);

        else if (key == "sky_zenith_color") {
            ok = ParseFloatArray(val, out.skyZenithColor);
            out.skyColorExplicit |= ok;
        } else if (key == "sky_horizon_color") {
            ok = ParseFloatArray(val, out.skyHorizonColor);
            out.skyColorExplicit |= ok;
        } else if (key == "sky_ground_color") {
            ok = ParseFloatArray(val, out.skyGroundColor);
            out.skyColorExplicit |= ok;
        } else if (key == "ibl_sky_color") {
            ok = ParseFloatArray(val, out.iblSkyColor);
            out.iblExplicit |= ok;
            out.iblColorsExplicit |= ok;
        } else if (key == "ibl_ground_color") {
            ok = ParseFloatArray(val, out.iblGroundColor);
            out.iblExplicit |= ok;
            out.iblColorsExplicit |= ok;
        } else if (key == "ibl_intensity" || key == "rt_env_intensity") {
            ok = ParseFloat(val, out.iblIntensity);
            out.iblExplicit |= ok;
        } else if (key == "packed_x_materials") {
            ok = ParseBool(val, out.packedXMaterials);
        } else if (key == "rt_glass_ior") {
            float ior = 0.f;
            ok = ParseFloat(val, ior) && ior >= 1.f && ior <= 3.f;
            if (ok)
                out.glassIorOverride = ior;
        } else if (key == "rt_emission_scale") {
            ok = ParseFloat(val, out.emissionScale);
        } else if (key == "skybox_texture" || key == "skybox_hdr" || key == "rt_env_map")
            out.skyboxTexturePath = Trim(val);
        else if (key == "skybox_rotation")
            ok = ParseFloat(val, out.skyboxRotation);
        else if (key == "skybox_exposure")
            ok = ParseFloat(val, out.skyboxExposure);

        else if (key == "shadow_map_size")
            ok = ParseUint(val, out.shadowMapSize);
        else if (key == "dynamic_cascade_fit")
            ok = ParseBool(val, out.dynamicCascadeFit);
        else if (key == "cascade_splits")
            ok = ParseFloatArray(val, out.cascadeSplits);
        else if (key == "cascade_extents")
            ok = ParseFloatArray(val, out.cascadeExtents);
        else if (key == "shadow_bias_min")
            ok = ParseFloat(val, out.shadowBiasMin);
        else if (key == "shadow_bias_max")
            ok = ParseFloat(val, out.shadowBiasMax);
        else if (key == "contact_shadow_strength")
            ok = ParseFloat(val, out.contactShadowStrength);
        else if (key == "shadow_blur_depth_scale")
            ok = ParseFloat(val, out.shadowBlurDepthScale);
        else if (key == "shadow_alpha_dither")
            ok = ParseBool(val, out.shadowAlphaDither);
        else if (key == "shadow_alpha_transparent")
            ok = ParseBool(val, out.shadowAlphaTransparent);

        else if (key == "ssdo_radius")
            ok = ParseFloat(val, out.ssdoRadius);
        else if (key == "ssdo_bias")
            ok = ParseFloat(val, out.ssdoBias);
        else if (key == "ssdo_intensity")
            ok = ParseFloat(val, out.ssdoIntensity);
        else if (key == "ssdo_max_distance")
            ok = ParseFloat(val, out.ssdoMaxDistance);
        else if (key == "ssdo_bounce_power")
            ok = ParseFloat(val, out.ssdoBouncePower);
        else if (key == "ssdo_blur_depth_scale")
            ok = ParseFloat(val, out.ssdoBlurDepthScale);

        else if (key == "ssss_width")
            ok = ParseFloat(val, out.ssssWidth);
        else if (key == "ssss_depth_falloff")
            ok = ParseFloat(val, out.ssssDepthFalloff);

        else if (key == "fog_density")
            ok = ParseFloat(val, out.fogDensity);
        else if (key == "fog_height_falloff")
            ok = ParseFloat(val, out.fogHeightFalloff);
        else if (key == "fog_base_height")
            ok = ParseFloat(val, out.fogBaseHeight);
        else if (key == "fog_max_distance")
            ok = ParseFloat(val, out.fogMaxDistance);
        else if (key == "fog_color")
            ok = ParseFloatArray(val, out.fogColor);
        else if (key == "fog_mie_strength")
            ok = ParseFloat(val, out.fogMieStrength);
        else if (key == "fog_mie_g")
            ok = ParseFloat(val, out.fogMieG);

        else if (key == "outline_color")
            ok = ParseFloatArray(val, out.outlineColor);
        else if (key == "outline_width")
            ok = ParseFloat(val, out.outlineWidth);
        else if (key == "outline_opacity")
            ok = ParseFloat(val, out.outlineOpacity);

        else if (key == "ssr_step_length")
            ok = ParseFloat(val, out.ssrStepLength);
        else if (key == "ssr_thickness")
            ok = ParseFloat(val, out.ssrThickness);
        else if (key == "ssr_min_smoothness")
            ok = ParseFloat(val, out.ssrMinSmoothness);
        else if (key == "ssr_intensity")
            ok = ParseFloat(val, out.ssrIntensity);

        else if (key == "dof_focal_distance")
            ok = ParseFloat(val, out.dofFocalDistance);
        else if (key == "dof_focal_region")
            ok = ParseFloat(val, out.dofFocalRegion);
        else if (key == "dof_aperture_scale")
            ok = ParseFloat(val, out.dofApertureScale);
        else if (key == "dof_blur_radius")
            ok = ParseFloat(val, out.dofBlurRadius);
        else if (key == "dof_sky_depth")
            ok = ParseFloat(val, out.dofSkyDepth);

        else if (key == "eye_key_value")
            ok = ParseFloat(val, out.eyeKeyValue);
        else if (key == "eye_min_exposure")
            ok = ParseFloat(val, out.eyeMinExposure);
        else if (key == "eye_max_exposure")
            ok = ParseFloat(val, out.eyeMaxExposure);
        else if (key == "eye_adaptation_speed")
            ok = ParseFloat(val, out.eyeAdaptationSpeed);

        else if (key == "bloom_threshold")
            ok = ParseFloat(val, out.bloomThreshold);
        else if (key == "bloom_exposure")
            ok = ParseFloat(val, out.bloomExposure);
        else if (key == "bloom_soft_knee")
            ok = ParseFloat(val, out.bloomSoftKnee);
        else if (key == "bloom_intensity")
            ok = ParseFloat(val, out.bloomIntensity);
        else if (key == "bloom_star_strength")
            ok = ParseFloat(val, out.bloomStarStrength);
        else if (key == "bloom_ghost_strength")
            ok = ParseFloat(val, out.bloomGhostStrength);
        else if (key == "bloom_streak_attenuation")
            ok = ParseFloat(val, out.bloomStreakAttenuation);
        else if (key == "bloom_tint")
            ok = ParseFloatArray(val, out.bloomTint);

        else if (key == "tonemap_operator" || key == "tonemap")
            ok = ParseTonemap(val, out.tonemapOperator);
        else if (key == "exposure")
            ok = ParseFloat(val, out.exposure);
        else if (key == "dispersion")
            ok = ParseFloat(val, out.dispersion);
        else if (key == "vignette")
            ok = ParseFloat(val, out.vignette);
        else if (key == "contrast")
            ok = ParseFloat(val, out.contrast);
        else if (key == "saturation")
            ok = ParseFloat(val, out.saturation);
        else if (key == "gamma")
            ok = ParseFloat(val, out.gamma);
        else if (key == "color_temperature" || key == "kelvin")
            ok = ParseFloat(val, out.colorTemperatureKelvin);
        else if (key == "color_balance")
            ok = ParseFloatArray(val, out.colorBalance);

        else if (key == "aa_mode" || key == "anti_aliasing")
            ok = ParseAA(val, out.aaMode);
        else if (key == "aa_edge_threshold")
            ok = ParseFloat(val, out.aaEdgeThreshold);
        else if (key == "aa_edge_threshold_min")
            ok = ParseFloat(val, out.aaEdgeThresholdMin);
        else if (key == "taa_blend_weight")
            ok = ParseFloat(val, out.taaBlendWeight);

        else if (key.rfind("light", 0) == 0 && key.size() > 6 && key[5] >= '0' && key[5] <= '3' &&
                 key[6] == '_') {
            const std::size_t idx = static_cast<std::size_t>(key[5] - '0');
            const std::string sub = key.substr(7);
            auto& l = out.lights[idx];
            if (sub == "enabled")
                ok = ParseBool(val, l.enabled);
            else if (sub == "type")
                ok = ParseLightType(val, l.type);
            else if (sub == "position")
                ok = ParseFloatArray(val, l.worldPosition);
            else if (sub == "direction")
                ok = ParseFloatArray(val, l.worldDirection);
            else if (sub == "color")
                ok = ParseFloatArray(val, l.color);
            else if (sub == "intensity")
                ok = ParseFloat(val, l.intensity);
            else if (sub == "range")
                ok = ParseFloat(val, l.range);
            else if (sub == "inner_cone_cos")
                ok = ParseFloat(val, l.innerConeCos);
            else if (sub == "outer_cone_cos")
                ok = ParseFloat(val, l.outerConeCos);
            else if (sub == "area_radius")
                ok = ParseFloat(val, l.areaRadius);
            else if (sub == "rect_half_height")
                ok = ParseFloat(val, l.rectHalfHeight);
            else if (sub == "ies_strength")
                ok = ParseFloat(val, l.iesStrength);
            else if (sub == "cast_shadow")
                ok = ParseBool(val, l.castShadow);
            else if (sub == "shadow_bias")
                ok = ParseFloat(val, l.shadowBias);
            else if (sub == "ies_profile" || sub == "ies_texture")
                l.iesProfilePath = Trim(val);
        } else if (key.rfind("material.", 0) == 0) {
            const std::size_t dot2 = key.find('.', 9);
            if (dot2 != std::string::npos && dot2 > 9 && dot2 + 1 < key.size()) {
                const std::string matKey = key.substr(9, dot2 - 9);
                const std::string field = key.substr(dot2 + 1);
                auto& ov = out.materialOverrides[matKey];
                if (field == "normal_map")
                    ov.normalMapPath = Trim(val);
                else if (field == "roughness_map")
                    ov.roughnessMapPath = Trim(val);
                else if (field == "metallic_map")
                    ov.metallicMapPath = Trim(val);
                else if (field == "ao_map")
                    ov.aoMapPath = Trim(val);
                else if (field == "emissive_map")
                    ov.emissiveMapPath = Trim(val);
                else if (field == "height_map" || field == "parallax_map")
                    ov.heightMapPath = Trim(val);
                else if (field == "albedo") {
                    std::array<float, 3> rgb{};
                    ok = ParseFloatArray(val, rgb);
                    if (ok)
                        ov.albedo = rgb;
                } else if (field == "smoothness") {
                    float f = 0.0f;
                    ok = ParseFloat(val, f);
                    if (ok)
                        ov.smoothness = f;
                } else if (field == "metalness") {
                    float f = 0.0f;
                    ok = ParseFloat(val, f);
                    if (ok)
                        ov.metalness = f;
                } else if (field == "emissive_intensity") {
                    float f = 0.0f;
                    ok = ParseFloat(val, f);
                    if (ok)
                        ov.emissiveIntensity = f;
                } else if (field == "normal_scale") {
                    float f = 1.0f;
                    ok = ParseFloat(val, f);
                    if (ok)
                        ov.normalScale = f;
                } else if (field == "parallax_scale") {
                    float f = 0.0f;
                    ok = ParseFloat(val, f);
                    if (ok)
                        ov.parallaxScale = f;
                } else if (field == "shading_model") {
                    const std::string lv = ToLower(Trim(val));
                    if (lv == "default" || lv == "0")
                        ov.shadingModel = RayShadingModel::Default;
                    else if (lv == "skin" || lv == "1")
                        ov.shadingModel = RayShadingModel::Skin;
                    else if (lv == "emissive" || lv == "2")
                        ov.shadingModel = RayShadingModel::Emissive;
                    else if (lv == "anisotropy" || lv == "3")
                        ov.shadingModel = RayShadingModel::Anisotropy;
                    else if (lv == "glass" || lv == "4")
                        ov.shadingModel = RayShadingModel::Glass;
                    else if (lv == "cloth" || lv == "5")
                        ov.shadingModel = RayShadingModel::Cloth;
                    else if (lv == "clearcoat" || lv == "clear_coat" || lv == "6")
                        ov.shadingModel = RayShadingModel::ClearCoat;
                    else if (lv == "subsurface" || lv == "7")
                        ov.shadingModel = RayShadingModel::Subsurface;
                    else if (lv == "cel" || lv == "8")
                        ov.shadingModel = RayShadingModel::Cel;
                    else
                        ok = false;
                }
            }
        }

        if (!ok)
            warn(key);
    }

    // Clamp critical values to safe ranges
    out.shadowMapSize = std::clamp(out.shadowMapSize, 64u, 4096u);
    out.exposure = std::max(out.exposure, 0.01f);
    out.svgfHistoryMax = std::clamp(out.svgfHistoryMax, 1u, 64u);
    out.svgfDepthRel = std::clamp(out.svgfDepthRel, .01f, .2f);
    out.svgfNormalDot = std::clamp(out.svgfNormalDot, .5f, 1.f);
    out.svgfAlphaMin = std::clamp(out.svgfAlphaMin, .01f, 1.f);
    out.hybridSunAngularRadius = std::clamp(out.hybridSunAngularRadius, 0.0f, 0.25f);
    out.hybridShadowSamples = std::clamp(out.hybridShadowSamples, 1u, 16u);
    // Explicit mode wins over both legacy flags, independent of line order.
    if (ao != AmbientOcclusionMode::Inherit) {
        out.SetAoMode(ao);
        if (out.hybridRtao && !hybridSpecified)
            out.hybridRtEnabled = true;
    }
    out.hybridRtaoRadius = std::clamp(out.hybridRtaoRadius, 0.05f, 100.0f);
    out.hybridRtaoBias = std::clamp(out.hybridRtaoBias, 0.0005f, 1.0f);
    out.hybridRtaoIntensity = std::clamp(out.hybridRtaoIntensity, 0.05f, 4.0f);
    out.hybridRtaoSamples = std::clamp(out.hybridRtaoSamples, 1u, 32u);
    out.hybridSvgfAtrousIterations = std::clamp(out.hybridSvgfAtrousIterations, 1u, 5u);
    out.hybridSvgfPhiColor = std::clamp(out.hybridSvgfPhiColor, 0.1f, 64.0f);
    out.hybridSvgfPhiNormal = std::clamp(out.hybridSvgfPhiNormal, 1.0f, 256.0f);
    out.hybridSvgfPhiDepth = std::clamp(out.hybridSvgfPhiDepth, 0.05f, 32.0f);
    out.hybridSvgfTemporalAlpha = std::clamp(out.hybridSvgfTemporalAlpha, 0.01f, 1.0f);
    out.hybridSvgfMaxHistory = std::clamp(out.hybridSvgfMaxHistory, 1u, 64u);
    out.hybridSurfelCellSize = std::clamp(out.hybridSurfelCellSize, 0.05f, 8.0f);
    out.hybridSurfelRaysPerSurfel = std::clamp(out.hybridSurfelRaysPerSurfel, 1u, 32u);
    out.hybridSurfelTimeSlice = std::clamp(out.hybridSurfelTimeSlice, 1u, 8u);
    out.hybridSurfelRayBudget = (std::min)(out.hybridSurfelRayBudget, 1048576u);
    out.hybridSurfelGiIntensity = std::clamp(out.hybridSurfelGiIntensity, 0.0f, 4.0f);
    out.hybridSurfelMaxRadiance = std::clamp(out.hybridSurfelMaxRadiance, 1.0f, 100.0f);
    out.hybridSsrPtSamples = std::clamp(out.hybridSsrPtSamples, 1u, 8u);
    out.hybridSsrMaxRadiance = std::clamp(out.hybridSsrMaxRadiance, 1.0f, 1000.0f);
    out.contrast = std::max(out.contrast, 0.05f);
    out.saturation = std::max(out.saturation, 0.0f);
    out.gamma = std::max(out.gamma, 0.1f);
    out.colorTemperatureKelvin = std::clamp(out.colorTemperatureKelvin, 1000.0f, 40000.0f);

    if (warning)
        *warning = warns.str();
    return true;
}

bool LoadRayConfigFile(const std::filesystem::path& path, RayConfig& out, std::string* warning) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    out.baseDir = path.has_parent_path() ? path.parent_path() : std::filesystem::path{};
    return ParseRayConfigText(text, out, warning);
}

bool LoadRayConfigForScene(const std::filesystem::path& scenePath, RayConfig& out,
                           std::filesystem::path* loadedPath, std::string* warning) {
    std::vector<std::filesystem::path> candidates;
    if (!scenePath.empty()) {
        // Both spellings are in use: `<scene>.pmm.ray.txt` keeps the whole
        // project name, `<scene>.ray.txt` replaces the project extension (the
        // checked-in res/examples/RayTracing sidecars). Try both before the
        // directory-wide fallbacks.
        std::filesystem::path appended = scenePath;
        appended += ".ray.txt";
        candidates.push_back(appended);
        if (scenePath.has_extension()) {
            std::filesystem::path replaced = scenePath;
            replaced.replace_extension(".ray.txt");
            candidates.push_back(replaced);
        }
        if (scenePath.has_parent_path())
            candidates.push_back(scenePath.parent_path() / "ray.txt");
    }
    candidates.push_back(std::filesystem::path("ray.txt"));

    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            if (LoadRayConfigFile(candidate, out, warning)) {
                if (loadedPath)
                    *loadedPath = candidate;
                return true;
            }
        }
    }
    return false;
}

bool RayConfig::HasIblColors() const {
    static const RayConfig defaults;
    return iblColorsExplicit || iblSkyColor != defaults.iblSkyColor ||
           iblGroundColor != defaults.iblGroundColor;
}

std::array<std::array<float, 3>, 3> RayConfig::LightingSkyColors() const {
    if (!HasIblColors())
        return {skyZenithColor, skyHorizonColor, skyGroundColor};
    // Legacy two-colour probes supply the endpoints, including programmatic overrides.
    std::array<float, 3> horizon{};
    for (std::size_t i = 0; i < 3; ++i)
        horizon[i] = 0.5f * (iblSkyColor[i] + iblGroundColor[i]);
    return {iblSkyColor, horizon, iblGroundColor};
}

std::string SerializeRayConfigText(const RayConfig& c) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(4);
    auto vec3 = [&](const char* k, const std::array<float, 3>& v) {
        o << k << " = " << v[0] << ", " << v[1] << ", " << v[2] << "\n";
    };
    auto vec4 = [&](const char* k, const std::array<float, 4>& v) {
        o << k << " = " << v[0] << ", " << v[1] << ", " << v[2] << ", " << v[3] << "\n";
    };
    o << "# MikuDanceStudio-NG Ray-MMD Configuration (plain text)\n";
    o << "enable_shadows = " << (c.enableShadows ? "true" : "false") << "\n";
    const auto ao = c.AoMode();
    const char* mode = ao == AmbientOcclusionMode::Off      ? "off"
                       : ao == AmbientOcclusionMode::Rtao   ? "rtao"
                       : ao == AmbientOcclusionMode::Cortao ? "cortao"
                                                            : "gtao";
    o << "ao_mode = " << mode << "\n";
    o << "enable_ssdo = " << (c.enableSSDO ? "true" : "false") << "\n";
    o << "enable_ssss = " << (c.enableSSSS ? "true" : "false") << "\n";
    o << "enable_ssr = " << (c.enableSSR ? "true" : "false") << "\n";
    o << "enable_bokeh_dof = " << (c.enableBokehDOF ? "true" : "false") << "\n";
    o << "enable_eye_adaptation = " << (c.enableEyeAdaptation ? "true" : "false") << "\n";
    o << "enable_bloom = " << (c.enableBloom ? "true" : "false") << "\n";
    o << "enable_fog = " << (c.enableFog ? "true" : "false") << "\n";
    o << "enable_outline = " << (c.enableOutline ? "true" : "false") << "\n";
    o << "transparent_forward = " << (c.transparentForward ? "true" : "false") << "\n";
    vec3("sun_direction", c.sunDirection);
    vec3("sun_color", c.sunColor);
    o << "sun_intensity = " << c.sunIntensity << "\n";
    vec3("shadow_tint", c.shadowTint);
    o << "env_shadow_strength = " << c.envShadowStrength << "\n";
    const RayConfig defaults;
    if (c.skyColorExplicit || c.skyZenithColor != defaults.skyZenithColor ||
        c.skyHorizonColor != defaults.skyHorizonColor ||
        c.skyGroundColor != defaults.skyGroundColor) {
        vec3("sky_zenith_color", c.skyZenithColor);
        vec3("sky_horizon_color", c.skyHorizonColor);
        vec3("sky_ground_color", c.skyGroundColor);
    }
    if (c.HasIblColors()) {
        vec3("ibl_sky_color", c.iblSkyColor);
        vec3("ibl_ground_color", c.iblGroundColor);
    }
    if (c.iblExplicit || c.HasIblColors() || c.iblIntensity != defaults.iblIntensity) {
        o << "ibl_intensity = " << c.iblIntensity << "\n";
    }
    if (c.glassIorOverride)
        o << "rt_glass_ior = " << *c.glassIorOverride << "\n";
    if (c.packedXMaterials)
        o << "packed_x_materials = true\n";
    o << "rt_emission_scale = " << c.emissionScale << "\n";
    if (!c.skyboxTexturePath.empty())
        o << "skybox_texture = " << c.skyboxTexturePath << "\n";
    o << "skybox_rotation = " << c.skyboxRotation << "\n";
    o << "skybox_exposure = " << c.skyboxExposure << "\n";
    o << "shadow_map_size = " << c.shadowMapSize << "\n";
    o << "dynamic_cascade_fit = " << (c.dynamicCascadeFit ? "true" : "false") << "\n";
    vec4("cascade_splits", c.cascadeSplits);
    vec4("cascade_extents", c.cascadeExtents);
    o << "shadow_bias_min = " << c.shadowBiasMin << "\n";
    o << "shadow_bias_max = " << c.shadowBiasMax << "\n";
    o << "contact_shadow_strength = " << c.contactShadowStrength << "\n";
    o << "shadow_alpha_dither = " << (c.shadowAlphaDither ? "true" : "false") << "\n";
    o << "shadow_alpha_transparent = " << (c.shadowAlphaTransparent ? "true" : "false") << "\n";
    o << "ssdo_radius = " << c.ssdoRadius << "\n";
    o << "ssdo_bias = " << c.ssdoBias << "\n";
    o << "ssdo_intensity = " << c.ssdoIntensity << "\n";
    o << "ssdo_max_distance = " << c.ssdoMaxDistance << "\n";
    o << "ssss_width = " << c.ssssWidth << "\n";
    o << "ssss_depth_falloff = " << c.ssssDepthFalloff << "\n";
    o << "fog_density = " << c.fogDensity << "\n";
    o << "fog_height_falloff = " << c.fogHeightFalloff << "\n";
    o << "fog_base_height = " << c.fogBaseHeight << "\n";
    o << "fog_max_distance = " << c.fogMaxDistance << "\n";
    vec3("fog_color", c.fogColor);
    o << "fog_mie_strength = " << c.fogMieStrength << "\n";
    o << "fog_mie_g = " << c.fogMieG << "\n";
    vec3("outline_color", c.outlineColor);
    o << "outline_width = " << c.outlineWidth << "\n";
    o << "outline_opacity = " << c.outlineOpacity << "\n";
    o << "ssr_step_length = " << c.ssrStepLength << "\n";
    o << "ssr_thickness = " << c.ssrThickness << "\n";
    o << "ssr_min_smoothness = " << c.ssrMinSmoothness << "\n";
    o << "ssr_intensity = " << c.ssrIntensity << "\n";
    o << "dof_focal_distance = " << c.dofFocalDistance << "\n";
    o << "dof_focal_region = " << c.dofFocalRegion << "\n";
    o << "dof_aperture_scale = " << c.dofApertureScale << "\n";
    o << "dof_blur_radius = " << c.dofBlurRadius << "\n";
    o << "bloom_threshold = " << c.bloomThreshold << "\n";
    o << "bloom_exposure = " << c.bloomExposure << "\n";
    o << "bloom_soft_knee = " << c.bloomSoftKnee << "\n";
    o << "bloom_intensity = " << c.bloomIntensity << "\n";
    o << "bloom_star_strength = " << c.bloomStarStrength << "\n";
    o << "bloom_ghost_strength = " << c.bloomGhostStrength << "\n";
    vec3("bloom_tint", c.bloomTint);
    o << "tonemap_operator = " << static_cast<int>(c.tonemapOperator) << "\n";
    o << "exposure = " << c.exposure << "\n";
    o << "dispersion = " << c.dispersion << "\n";
    o << "vignette = " << c.vignette << "\n";
    o << "contrast = " << c.contrast << "\n";
    o << "saturation = " << c.saturation << "\n";
    o << "gamma = " << c.gamma << "\n";
    o << "color_temperature = " << c.colorTemperatureKelvin << "\n";
    vec3("color_balance", c.colorBalance);
    o << "aa_mode = " << static_cast<int>(c.aaMode) << "\n";
    o << "aa_edge_threshold = " << c.aaEdgeThreshold << "\n";
    o << "aa_edge_threshold_min = " << c.aaEdgeThresholdMin << "\n";
    o << "taa_blend_weight = " << c.taaBlendWeight << "\n";
    if (c.svgfEnabledSpecified || c.svgfEnabled)
        o << "svgf_enabled = " << (c.svgfEnabled ? "true" : "false") << "\n";
    o << "svgf_history_max = " << c.svgfHistoryMax << "\n";
    o << "svgf_depth_rel = " << c.svgfDepthRel << "\n";
    o << "svgf_normal_dot = " << c.svgfNormalDot << "\n";
    o << "svgf_alpha_min = " << c.svgfAlphaMin << "\n";
    o << "hybrid_rt_enabled = " << (c.hybridRtEnabled ? "true" : "false") << "\n";
    o << "hybrid_rt_shadows = " << (c.hybridRtShadows ? "true" : "false") << "\n";
    o << "hybrid_rtao = " << (c.hybridRtao ? "true" : "false") << "\n";
    o << "hybrid_surfel_gi = " << (c.hybridSurfelGi ? "true" : "false") << "\n";
    o << "hybrid_ssr_pt_fallback = " << (c.hybridSsrPtFallback ? "true" : "false") << "\n";
    o << "hybrid_svgf = " << (c.hybridSvgf ? "true" : "false") << "\n";
    o << "hybrid_half_res = " << (c.hybridHalfRes ? "true" : "false") << "\n";
    o << "hybrid_sun_angular_radius = " << c.hybridSunAngularRadius << "\n";
    o << "hybrid_shadow_samples = " << c.hybridShadowSamples << "\n";
    o << "hybrid_rtao_radius = " << c.hybridRtaoRadius << "\n";
    o << "hybrid_rtao_bias = " << c.hybridRtaoBias << "\n";
    o << "hybrid_rtao_intensity = " << c.hybridRtaoIntensity << "\n";
    o << "hybrid_rtao_samples = " << c.hybridRtaoSamples << "\n";
    o << "hybrid_svgf_atrous_iterations = " << c.hybridSvgfAtrousIterations << "\n";
    o << "hybrid_svgf_phi_color = " << c.hybridSvgfPhiColor << "\n";
    o << "hybrid_svgf_phi_normal = " << c.hybridSvgfPhiNormal << "\n";
    o << "hybrid_svgf_phi_depth = " << c.hybridSvgfPhiDepth << "\n";
    o << "hybrid_svgf_temporal_alpha = " << c.hybridSvgfTemporalAlpha << "\n";
    o << "hybrid_svgf_max_history = " << c.hybridSvgfMaxHistory << "\n";
    o << "hybrid_surfel_cell_size = " << c.hybridSurfelCellSize << "\n";
    o << "hybrid_surfel_rays_per_surfel = " << c.hybridSurfelRaysPerSurfel << "\n";
    o << "hybrid_surfel_time_slice = " << c.hybridSurfelTimeSlice << "\n";
    o << "hybrid_surfel_ray_budget = " << c.hybridSurfelRayBudget << "\n";
    o << "hybrid_surfel_ray_guiding = " << (c.hybridSurfelRayGuiding ? "true" : "false") << "\n";
    o << "hybrid_surfel_gi_intensity = " << c.hybridSurfelGiIntensity << "\n";
    o << "hybrid_surfel_max_radiance = " << c.hybridSurfelMaxRadiance << "\n";
    o << "hybrid_ssr_pt_samples = " << c.hybridSsrPtSamples << "\n";
    o << "hybrid_ssr_max_radiance = " << c.hybridSsrMaxRadiance << "\n";
    return o.str();
}

} // namespace mikudancestudio::ray
