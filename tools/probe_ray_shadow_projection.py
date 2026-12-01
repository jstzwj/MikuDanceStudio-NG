"""Prepare a separate Ray effect tree for inspecting ShadowMapGen projection inputs."""
import argparse
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory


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


def prepare(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if destination.exists() or source in destination.parents:
        raise ValueError("choose a new directory outside the Ray input tree")
    textures = Path("Shader/textures.fxsub")
    shadow = Path("Shader/ShadowMap.fxsub")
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
    changes = {textures: replace_once(text, target, mrt), root: effect,
               shadow: (source / shadow).read_bytes() + PROBE}
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=destination.parent) as temp:
        tree = Path(temp) / "ray-mmd"
        shutil.copytree(source, tree, ignore=shutil.ignore_patterns(".git"))
        for path, content in changes.items():
            (tree / path).write_bytes(content)
        tree.rename(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="directory containing ray.fx")
    parser.add_argument("destination", type=Path, help="new diagnostic effect directory")
    args = parser.parse_args()
    prepare(args.source, args.destination)
