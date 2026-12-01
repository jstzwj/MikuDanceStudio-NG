"""Prepare a separate Ray effect tree for inspecting ShadowMapGen projection inputs."""
import argparse
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import time


PROBE = b"""
void ShadowInputsPS(float2 uv:TEXCOORD0, float3 viewdir:TEXCOORD1,
                    out float4 a:COLOR0, out float4 b:COLOR1,
                    out float4 c:COLOR2, out float4 d:COLOR3) {
    float4 v = 0;
    if (uv.y * ViewportSize.y < 1) {
        float x = uv.x * ViewportSize.x;
        if (x < 1) v = matLightProjectFromCameraView._11_21_31_41;
        else if (x < 2) v = matLightProjectFromCameraView._12_22_32_42;
        else if (x < 3) v = float4(lightCropParams[0].xy, lightCropParams[1].xy);
        else if (x < 4) v = float4(lightCropParams[0].zw, lightCropParams[1].zw);
        else if (x < 5) v = float4(lightCropParams[2].xy, lightCropParams[3].xy);
        else if (x < 6) v = float4(lightCropParams[2].zw, lightCropParams[3].zw);
        else if (x < 7) v = matLightViewFromCameraView._13_23_33_43;
        else if (x < 8) v = float4(SunDirection, 1);
        else if (x < 9) v = matViewInverse[3];
        else if (x < 10) v = matProjectInverse._11_22_33_44;
        else if (x < 11) v = matLightView[3];
        else if (x < 12) v = matViewInverse._11_22_33_44;
    } else {
        float depth = tex2Dlod(Gbuffer8Map, float4(uv,0,0)).r;
        float3 view = normalize(viewdir);
        float3 receiver = view * depth / view.z;
        float4 proj = mul(float4(receiver,1), matLightProjectFromCameraView);
        v = float4(viewdir.xy, proj.xy);
    }
    a = v.x; b = v.y; c = v.z; d = v.w;
}
"""


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"expected one occurrence of {old!r} in the input Ray version")
    return source.replace(old, new)


def prepare(source, destination, mode="projection"):
    source, destination = source.resolve(), destination.resolve()
    if destination.exists() or source in destination.parents:
        raise ValueError("choose a new directory outside the Ray input tree")
    shadow = Path("Shader/ShadowMap.fxsub")
    if mode == "cascade":
        text = (source / shadow).read_bytes()
        marker = b"clip(coord.z);"
        changes = {shadow: replace_once(text, marker, marker + b"\nreturn (coord.w + 1) * 0.2;")}
    else:
        changes = projection_inputs(source, shadow, mode)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=destination.parent) as temp:
        tree = Path(temp) / "ray-mmd"
        shutil.copytree(source, tree, ignore=shutil.ignore_patterns(".git"))
        for path, content in changes.items():
            (tree / path).write_bytes(content)
        # Windows scanners can briefly hold the copied shader tree open.
        for attempt in range(5):
            try:
                tree.rename(destination)
                break
            except PermissionError:
                if destination.exists() or attempt == 4:
                    raise
                time.sleep(.25 * 2 ** attempt)


def sampling_probe(shader):
    # Reuse the authored cascade selection, depth bias and GBuffer decode.
    # Read all four values before Poisson filtering can mask their differences.
    begin = shader.index(b"float ShadingShadow(")
    end = shader.index(b"float2 rotation =", begin)
    sampling = replace_once(shader[begin:end], b"float ShadingShadow(", b"float4 SampleInputs(")
    begin = shader.index(b"float4 ShadowMapGenPS(")
    end = shader.index(b"#if SHADOW_BLUR_COUNT", begin)
    pixel = replace_once(shader[begin:end], b"ShadowMapGenPS(", b"ShadowValues(")
    pixel = replace_once(pixel, b"ShadingShadow(material", b"SampleInputs(material")
    wrapper = b"""
void ShadowInputsPS(float2 uv:TEXCOORD0, float3 viewdir:TEXCOORD1,
                    out float4 a:COLOR0, out float4 b:COLOR1,
                    out float4 c:COLOR2, out float4 d:COLOR3) {
    float4 v = ShadowValues(uv, viewdir);
    a=v.x; b=v.y; c=v.z; d=v.w;
}
"""
    return b"\n" + sampling + b"return float4(coord.xy, angle, receiverDepth);\n}\n" + pixel + wrapper


def projection_inputs(source, shadow, mode):
    textures = Path("Shader/textures.fxsub")
    root = Path("ray.fx")
    text = (source / textures).read_bytes()
    start = text.index(b"texture ShadowMapTemp :")
    target = text[start:text.index(b">;", start) + 2]
    floating = replace_once(target, b'"L8"', b'"R32F"')
    attachments = (b"ShadowMapTemp", b"ProbeY", b"ProbeZ", b"ProbeW")
    mrt = b"\n".join(replace_once(floating, b"ShadowMapTemp", name) for name in attachments)
    effect = replace_once((source / root).read_bytes(),
                          b"ShadowMapBlurPS(ShadowMapSamp, float2(ViewportOffset2.x, 0.0f))",
                          b"ShadowInputsPS()")
    effect = replace_once(effect, b"RenderColorTarget=ShadowMapTemp; Pass=ShadowBlurX;",
                          b"RenderColorTarget=ShadowMapTemp; RenderColorTarget1=ProbeY; "
                          b"RenderColorTarget2=ProbeZ; RenderColorTarget3=ProbeW; Pass=ShadowBlurX; "
                          b"RenderColorTarget3=; RenderColorTarget2=; RenderColorTarget1=;")
    shader = (source / shadow).read_bytes()
    probe = PROBE
    if mode == "sampling":
        probe = sampling_probe(shader)
    elif mode == "receiver":
        probe = replace_once(PROBE, b"float4(viewdir.xy, proj.xy)", b"float4(receiver, depth)")
    return {textures: replace_once(text, target, mrt), root: effect,
            shadow: shader + probe}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="directory containing ray.fx")
    parser.add_argument("destination", type=Path, help="new diagnostic effect directory")
    parser.add_argument("--mode", choices=("projection", "receiver", "cascade", "sampling"),
                        default="projection", help="read projection, receiver XYZ/depth, selected cascade "
                        "(51/102/153/204 in shadow.r8), or pre-filter UV/rotation/biased depth")
    args = parser.parse_args()
    prepare(args.source, args.destination, args.mode)
