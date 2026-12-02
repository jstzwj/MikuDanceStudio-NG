"""Prepare a separate Ray effect tree for inspecting ShadowMapGen projection inputs."""
import argparse
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import time
from ray_shadow_uniform_control import control_matrices, matrix_literal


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


def prepare(source, destination, mode="projection", pixel=None, cascade=None, schedule=None):
    source, destination = source.resolve(), destination.resolve()
    if destination.exists() or source in destination.parents:
        raise ValueError("choose a new directory outside the Ray input tree")
    shadow = Path("Shader/ShadowMap.fxsub")
    if mode == "cascade":
        text = (source / shadow).read_bytes()
        marker = b"clip(coord.z);"
        changes = {shadow: replace_once(text, marker, marker + b"\nreturn (coord.w + 1) * 0.2;")}
    elif mode == "uniform-control":
        if not schedule:
            raise ValueError("uniform-control requires the matching pose's --schedule")
        projection, crops = control_matrices(source, schedule)
        text = replace_once((source / shadow).read_bytes(),
                            b"mul(matViewInverse, matLightViewProject);", matrix_literal(projection) + b";")
        changes = {shadow: replace_once(text, b"CreateLightCropParams(matLightViewFromCameraView, SHADOW_MAP_SIZE);",
                                       matrix_literal(crops) + b";")}
    else:
        changes = projection_inputs(source, shadow, mode, pixel, cascade)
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


def sampling_probe(shader, cascade=None):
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
    if cascade is not None:
        sampling += b"if (coord.w != %d) return float4(0,0,-1,0);\n" % (cascade - 1)
    return b"\n" + sampling + b"return float4(coord.xy, angle, receiverDepth);\n}\n" + pixel + wrapper


def tap_probe(pixel, cascade):
    # The previous pass wrote the receiver's actual UV, angle and depth. Give
    # each Poisson tap a column and fetch the four inputs at the same texel.
    x, y = pixel
    return f"""
void ShadowTapsPS(float2 uv:TEXCOORD0, out float4 a:COLOR0, out float4 b:COLOR1,
                  out float4 c:COLOR2, out float4 d:COLOR3) {{
    float4 address = float4(float2({x}.5, {y}.5) / ViewportSize, 0, 0);
    float2 coord = float2(tex2Dlod(TapInput0, address).r, tex2Dlod(TapInput1, address).r);
    float angle = tex2Dlod(TapInput2, address).r;
    float receiverDepth = tex2Dlod(TapInput3, address).r;
    int column = int(uv.x * ViewportSize.x);
    float2 offset = 0;
    [unroll] for (int i=0; i<SHADOW_POISSON_COUNT; ++i)
        if (i == column) offset = Poisson[i];
    float2 pos = coord + Rotate(offset * (2.0 / SHADOW_MAP_SIZE), float2(cos(angle), sin(angle)));
    float depth = tex2Dlod(PSSM{cascade}Samp, float4(pos, 0, 0)).r;
    a=pos.x; b=pos.y; c=depth; d=saturate(exp(-20 * (receiverDepth-depth)));
}}
""".encode("ascii")


def projection_inputs(source, shadow, mode, pixel=None, cascade=None):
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
    elif mode == "crop":
        if cascade not in range(1, 5):
            raise ValueError("crop requires --cascade 1..4")
        probe = replace_once(PROBE, b"v = float4(viewdir.xy, proj.xy);",
                             b"float4 crop = lightCropParams[%d];\n" % (cascade - 1) +
                             b"        v = float4(proj.xy, proj.xy * crop.xy + crop.zw);")
    if mode == "taps":
        if not pixel or not 0 <= pixel[0] < 320 or not 0 <= pixel[1] < 240 or cascade not in range(1, 5):
            raise ValueError("taps requires --pixel X Y in the 320x240 frame and --cascade 1..4")
        probe = sampling_probe(shader, cascade)
        outputs = (b"TapU", b"TapV", b"TapDepth", b"TapWeight")
        for i, (attachment, name) in enumerate(zip(attachments, outputs)):
            mrt += b"\n" + replace_once(floating, b"ShadowMapTemp", name)
            mrt += (b"\nsampler TapInput%d = sampler_state { Texture=<%s>; MinFilter=POINT; "
                    b"MagFilter=POINT; MipFilter=NONE; AddressU=CLAMP; AddressV=CLAMP; };" % (i, attachment))
        effect = replace_once(effect, b"ShadowMapBlurPS(ShadowMapSampTemp, float2(0.0f, ViewportOffset2.y))",
                              b"ShadowTapsPS()")
        # Override the vertical blur's attachment immediately before the draw.
        effect = replace_once(effect, b"Pass=ShadowBlurY;",
                              b"RenderColorTarget=TapU; RenderColorTarget1=TapV; "
                              b"RenderColorTarget2=TapDepth; RenderColorTarget3=TapWeight; Pass=ShadowBlurY; "
                              b"RenderColorTarget3=; RenderColorTarget2=; RenderColorTarget1=;")
        probe += tap_probe(pixel, cascade)
    return {textures: replace_once(text, target, mrt), root: effect,
            shadow: shader + probe}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="directory containing ray.fx")
    parser.add_argument("destination", type=Path, help="new diagnostic effect directory")
    parser.add_argument("--mode", choices=("projection", "receiver", "crop", "cascade", "sampling",
                                          "taps", "uniform-control"),
                        default="projection", help="read projection, receiver XYZ/depth, projected and "
                        "cropped XY, selected cascade (51/102/153/204 in shadow.r8), pre-filter inputs, "
                        "or all 25 PCF taps")
    parser.add_argument("--pixel", nargs=2, type=int, metavar=("X", "Y"), help="receiver for taps mode")
    parser.add_argument("--cascade", type=int, choices=range(1, 5), help="one-based cascade for taps or crop mode")
    parser.add_argument("--schedule", type=Path, help="matching frame's schedule.txt for the binary64 uniform control")
    args = parser.parse_args()
    prepare(args.source, args.destination, args.mode, args.pixel, args.cascade, args.schedule)
