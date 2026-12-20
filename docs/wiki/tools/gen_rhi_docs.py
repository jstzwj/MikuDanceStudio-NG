#!/usr/bin/env python3
"""Generate the MikuDanceStudio RHI developer reference.

The parser in ``rhi_parser.py`` extracts every public declaration from the RHI
headers. This script groups declarations, merges the hand-written Chinese
annotations in ``annotations.json`` and writes:

* ``docs/wiki/data/rhi-api.js``  - data consumed by the static reference site
* ``docs/wiki/data/rhi-api.json`` - the same data for tooling
* ``docs/wiki/reference/*.md``   - browsable Markdown reference (and GitHub wiki)
* ``docs/wiki/data/rhi-api.hash`` - digest of the generated payload for --check

Run from anywhere:

    python3 docs/wiki/tools/gen_rhi_docs.py
    python3 docs/wiki/tools/gen_rhi_docs.py --check
    python3 docs/wiki/tools/gen_rhi_docs.py --strict
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from collections import OrderedDict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from rhi_parser import Declaration, Member, Parameter, parse_header  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
INCLUDE = ROOT / "code" / "include" / "mikudancestudio"
RHI_INCLUDE = ROOT / "code" / "src" / "render" / "rhi" / "include" / "mikudancestudio"


def header_path(header: str) -> Path:
    if header.startswith("src/"):
        return ROOT / "code" / header
    private = RHI_INCLUDE / header
    return private if private.exists() else INCLUDE / header


def header_rel(header: str) -> str:
    return header_path(header).relative_to(ROOT).as_posix()
WIKI = ROOT / "docs" / "wiki"
DATA_DIR = WIKI / "data"
REFERENCE_DIR = WIKI / "reference"
GITHUB_WIKI_DIR = WIKI / "github-wiki"
ANNOTATIONS_PATH = Path(__file__).resolve().parent / "annotations.json"

REPO_URL = "https://github.com/jstzwj/MikuDanceStudio-NG"
REPO_BRANCH = "main"
GENERATOR_VERSION = 1

# ---------------------------------------------------------------------------
# Grouping
# ---------------------------------------------------------------------------

GROUPS = [
    {
        "id": "device",
        "title": "设备与能力",
        "english": "Device & capabilities",
        "description": "后端选择、设备抽象、能力查询、完成令牌和资源生命周期。应用代码通常不直接持有 Device，而是通过 SceneRenderer 或 ScenePreviewController 使用它。",
    },
    {
        "id": "resources",
        "title": "资源描述",
        "english": "Resource descriptions",
        "description": "句柄、缓冲区、纹理、采样器和显式历史状态。所有描述都是值语义，创建后由设备返回带 generation 的弱句柄。",
    },
    {
        "id": "raster",
        "title": "光栅与绘制",
        "english": "Raster state & draws",
        "description": "固定管线和模型批次共用的光栅、深度、混合、模板、视口与绘制描述。",
    },
    {
        "id": "frame",
        "title": "帧图与渲染通道",
        "english": "Frame graph & passes",
        "description": "RenderFrame 是不可变 CPU 帧快照：目标、资源版本和有序 Pass 都写成数据，交给 SceneRenderer 校验并提交。",
    },
    {
        "id": "material",
        "title": "材质与模型管线",
        "english": "Materials & model pipeline",
        "description": "MMD 模型/配饰的材质级输入、toon/sphere 级联、采样策略、阴影与后处理状态。",
    },
    {
        "id": "shader",
        "title": "着色器程序",
        "english": "Shader programs",
        "description": "通用着色器程序描述、反射布局、资源绑定和验证入口；MME/FX9 由上层前端生成本组中的描述。",
    },
    {
        "id": "scene",
        "title": "场景提交与预览",
        "english": "Scene submission & preview",
        "description": "场景层：Prepare/Submit/Collect、窗口预览控制器，以及屏幕纹理历史等场景级产物。",
    },
    {
        "id": "surface",
        "title": "窗口表面与交换链",
        "english": "Surfaces & swapchain",
        "description": "宿主窗口租约、交换链描述、表面健康状态和重建结果。平台窗口类型只在本组出现，不进入场景层。",
    },
    {
        "id": "assets",
        "title": "资产、图像与字节",
        "english": "Assets, images & bytes",
        "description": "内置资产、PNG/BMP/TGA 解码、mip 准备、RGBA 图像、共享快照字节和 half-float 转换。",
    },
    {
        "id": "backend",
        "title": "平台后端",
        "english": "Platform backends",
        "description": "D3D9 / D3D11 / D3D12 / Vulkan / Metal 的工厂、统计、诊断读取和后端专属辅助类型。",
    },
    {
        "id": "graphics",
        "title": "应用层图形接口",
        "english": "Graphics API",
        "description": "CommandBuffer / Graphics / SystemInfo / CommandBufferPool：应用层录制、调度、能力查询与命令缓冲区复用；RHI 类型不进入这一层。",
    },
    {
        "id": "preview_internal",
        "title": "交互预览内部实现",
        "english": "Interactive preview internals",
        "description": "应用内部的同设备预览接线，不属于公开 API；设备、借用上下文及帧租约有严格的线程和生命周期约束。",
    },
    {
        "id": "diagnostics",
        "title": "诊断与回放",
        "english": "Diagnostics & replay",
        "description": "仅在 MIKUDANCESTUDIO_DIAG 或 CPU 渲染移植路径中启用的历史审计、DX9 快照和真实批次捕获。普通渲染不得依赖本组。",
    },
]

HEADER_GROUP = {
    "graphics.hpp": "graphics",
    "graphics/types.hpp": "graphics",
    "graphics/command_buffer.hpp": "graphics",
    "graphics/command_buffer_pool.hpp": "graphics",
    "graphics/graphics.hpp": "graphics",
    "graphics/program.hpp": "graphics",
    "graphics/render_graph.hpp": "graphics",
    "graphics/system_info.hpp": "graphics",
    "graphics_host.hpp": "graphics",
    "graphics_scene.hpp": "graphics",
    "graphics_frame_compiler.hpp": "graphics",
    "ray_pt_preview_denoise.hpp": "graphics",
    "ray_pt_preview_svgf.hpp": "graphics",
    "src/render/graphics/borrowed_compute_host.hpp": "preview_internal",
    "src/render/rt/rt_resident_preview.hpp": "preview_internal",
    "rhi_backend.hpp": "device",
    "rhi_swapchain.hpp": "surface",
    "rhi_surface.hpp": "surface",
    "vulkan_surface.hpp": "surface",
    "rhi_render_pass.hpp": "frame",
    "rhi_frame_passes.hpp": "frame",
    "rhi_render_graph.hpp": "frame",
    "rhi_post_process.hpp": "frame",
    "rhi_shared_targets.hpp": "frame",
    "rhi_model_pipeline.hpp": "material",
    "rhi_material_textures.hpp": "material",
    "rhi_material_sampling.hpp": "material",
    "rhi_shader.hpp": "shader",
    "rhi_builtin_programs.hpp": "shader",
    "rhi_model_shader_constants.hpp": "shader",
    "rhi_model_replay.hpp": "scene",
    "rhi_scene_renderer.hpp": "scene",
    "rhi_scene_preview.hpp": "scene",
    "rhi_screen_texture.hpp": "scene",
    "rhi_preview_host.hpp": "scene",
    "screen_capture.hpp": "scene",
    "rhi_assets.hpp": "assets",
    "rhi_image.hpp": "assets",
    "rhi_snapshot_bytes.hpp": "assets",
    "rhi_float.hpp": "assets",
    "rhi_d3d9.hpp": "backend",
    "rhi_d3d11.hpp": "backend",
    "rhi_d3d12.hpp": "backend",
    "rhi_vulkan.hpp": "backend",
    "rhi_metal.hpp": "backend",
    "rhi_d3d9_mip_capture.hpp": "backend",
    "rhi_history_replay.hpp": "diagnostics",
    "rhi_scene_history.hpp": "diagnostics",
    "rhi_d3d9_replay_conversion.hpp": "diagnostics",
    "rhi_real_batch_capture.hpp": "diagnostics",
}

# rhi.hpp is the core contract and is split by topic instead of by header.
RHI_TYPE_GROUPS = {
    "device": [
        "Backend",
        "Capabilities",
        "RenderTargetLimits",
        "RasterCapabilities",
        "ShaderCapabilities",
        "DeviceState",
        "DeviceStatus",
        "ResourceLifecycleCapabilities",
        "CompletionToken",
        "CompletionState",
        "Device",
    ],
    "resources": [
        "BufferUsage",
        "IndexFormat",
        "TextureFormat",
        "TextureFormatCapabilities",
        "TextureDesc",
        "TextureDesc::Mips",
        "TexturePixels",
        "Handle",
        "SamplerFilter",
        "SamplerAddress",
        "SamplerDesc",
        "ClearColor",
        "TextureResidency",
        "HistoryRepresentation",
        "ColorResolveRule",
        "HistoryAccess",
        "HistoryResult",
        "HistoryDesc",
        "HistoryCapabilities",
        "HistoryIdentity",
        "HistoryData",
        "HistoryReplayEvent",
        "HistoryReplayBoundary",
    ],
    "raster": [
        "VertexLayout",
        "PrimitiveTopology",
        "CompareOp",
        "DepthComparison",
        "BlendFactor",
        "BatchCull",
        "BatchRasterState",
        "RasterCull",
        "FixedColorStage",
        "StencilOperation",
        "FixedPipelineState",
        "IndexedDraw",
        "NonIndexedDraw",
        "ModelCapabilities",
    ],
}

RHI_NAME_OVERRIDES = {
    "rhi::AdditionalVertexUvs": "raster",
    "rhi::IsModelVertexLayout": "raster",
    "rhi::SelectionBoxPipeline": "raster",
    "rhi::HudSpritePipeline": "raster",
    "rhi::IsDepthStencil": "resources",
    "rhi::TexturePixelBytes": "resources",
    "rhi::ValidHistoryDesc": "resources",
    "rhi::CanReplayHistory": "resources",
    "rhi::ValidHistoryData": "resources",
    "rhi::CanCaptureHistory": "resources",
    "rhi::CanRestoreHistory": "resources",
    "rhi::IsCurrentSubmission": "device",
    "rhi::ClassifyTexture": "resources",
    "rhi::CreateNullDevice": "device",
    "rhi::GraphicsTextureSlots": "device",
    "rhi::FramePassLimit": "frame",
}

HEADER_ORDER = [
    "rhi.hpp",
    "rhi_backend.hpp",
    "rhi_swapchain.hpp",
    "rhi_surface.hpp",
    "vulkan_surface.hpp",
    "rhi_render_pass.hpp",
    "rhi_frame_passes.hpp",
    "rhi_render_graph.hpp",
    "rhi_post_process.hpp",
    "rhi_shared_targets.hpp",
    "rhi_model_pipeline.hpp",
    "rhi_material_textures.hpp",
    "rhi_material_sampling.hpp",
    "rhi_shader.hpp",
    "rhi_builtin_programs.hpp",
    "rhi_model_shader_constants.hpp",
    "rhi_model_replay.hpp",
    "rhi_scene_renderer.hpp",
    "rhi_scene_preview.hpp",
    "rhi_screen_texture.hpp",
    "screen_capture.hpp",
    "rhi_preview_host.hpp",
    "rhi_assets.hpp",
    "rhi_image.hpp",
    "rhi_snapshot_bytes.hpp",
    "rhi_float.hpp",
    "rhi_d3d9.hpp",
    "rhi_d3d11.hpp",
    "rhi_d3d12.hpp",
    "rhi_vulkan.hpp",
    "rhi_metal.hpp",
    "rhi_history_replay.hpp",
    "rhi_scene_history.hpp",
    "rhi_d3d9_replay_conversion.hpp",
    "rhi_d3d9_mip_capture.hpp",
    "rhi_real_batch_capture.hpp",
    "graphics.hpp",
    "graphics/types.hpp",
    "graphics/command_buffer.hpp",
    "graphics/command_buffer_pool.hpp",
    "graphics/graphics.hpp",
    "graphics/program.hpp",
    "graphics/render_graph.hpp",
    "graphics/system_info.hpp",
    "graphics_host.hpp",
    "graphics_scene.hpp",
    "graphics_frame_compiler.hpp",
    "ray_pt_preview_denoise.hpp",
    "ray_pt_preview_svgf.hpp",
    "src/render/graphics/borrowed_compute_host.hpp",
    "src/render/rt/rt_resident_preview.hpp",
]

KIND_LABELS = {
    "enum": "枚举",
    "struct": "结构体",
    "class": "类",
    "alias": "别名",
    "function": "函数",
    "constant": "常量",
}

DIAGNOSTIC_HEADERS = {
    "rhi_history_replay.hpp",
    "rhi_scene_history.hpp",
    "rhi_d3d9_replay_conversion.hpp",
    "rhi_real_batch_capture.hpp",
    "rhi_d3d9_mip_capture.hpp",
}

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------


def sort_key(name: str) -> str:
    return re.sub(r"[^a-z0-9]", "", name.lower())


def anchor(name: str) -> str:
    value = re.sub(r"[^A-Za-z0-9_.-]+", "-", name).strip("-")
    return value or "member"


def normalize_type(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def decapitalize(name: str) -> str:
    if not name:
        return "value"
    return name[:1].lower() + name[1:]


def placeholder_for(param: Parameter, index: int) -> str:
    if param.name:
        return param.name
    text = normalize_type(param.type)
    compact = text.replace("const ", "").replace("volatile ", "")
    if "initializer_list" in compact:
        return "values"
    if "std::function" in compact or "callback" in compact.lower():
        return "callback"
    if "char" in compact and "*" in compact:
        return "text"
    if compact in {"const void *", "const void*", "void *", "void*"}:
        return "data"
    if "bool" in compact:
        return "flag"
    if "*" in compact:
        return "data"
    base = compact.split("::")[-1]
    base = re.sub(r"[<>&\[\]]", " ", base)
    words = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", base)
    if not words:
        return f"arg{index + 1}"
    base = words[-1]
    if re.fullmatch(r"(u?int\d+_t|size_t|ptrdiff_t)", base) or base in {
        "int",
        "unsigned",
        "float",
        "double",
        "long",
        "short",
    }:
        return "value"
    return decapitalize(base)


def call_arguments(params: list[Parameter]) -> str:
    used: dict[str, int] = {}
    names: list[str] = []
    for index, param in enumerate(params):
        name = placeholder_for(param, index)
        if name in used:
            used[name] += 1
            name = f"{name}{used[name]}"
        else:
            used[name] = 1
        names.append(name)
    return ", ".join(names)


def call_form(owner: str | None, member: Member) -> tuple[bool, str]:
    """Build a compact call example from a parsed member."""
    if member.kind != "method":
        return False, ""
    name = member.name
    if name.startswith("~") or name.startswith("operator"):
        return False, ""
    args = call_arguments(member.params)
    if owner and name == owner:
        expression = f"{owner} instance({args});"
        return True, expression
    if member.static:
        callee = f"{owner}::{name}" if owner else name
    else:
        callee = f"{decapitalize(owner or '')}.{name}" if owner else name
    if member.return_type in {"", "void"}:
        return True, f"{callee}({args});"
    return True, f"auto result = {callee}({args});"


def doc_value(annotation: dict, key: str, default=""):
    return annotation.get(key, default) if annotation else default


def merge_parameter(param: Parameter) -> dict:
    return {
        "type": param.type,
        "name": param.name,
        "default": param.default,
    }


def member_doc(annotation: dict, member: Member) -> str:
    if annotation:
        members = annotation.get("members", {})
        key = member.name
        if member.overload:
            key = f"{member.name}#{member.overload + 1}"
        if key in members:
            value = members[key]
            if isinstance(value, str):
                return value
            return value.get("summary", "")
    return member.doc or ""


def member_anchor(member: Member) -> str:
    suffix = f"-{member.overload + 1}" if member.overload else ""
    return f"member-{anchor(member.name)}{suffix}"


# ---------------------------------------------------------------------------
# Build the data model
# ---------------------------------------------------------------------------


class Builder:
    def __init__(self, annotations: dict):
        self.annotations = annotations
        self.annotations_types = annotations.get("types", {})
        self.annotations_functions = annotations.get("functions", {})
        self.groups = OrderedDict()
        for group in GROUPS:
            self.groups[group["id"]] = {
                **group,
                "types": [],
                "nested": [],
                "functions": [],
                "constants": [],
                "aliases": [],
            }
        self.types: dict[str, dict] = {}
        self.functions: list[dict] = []
        self.function_ids: set[str] = set()
        self.constants: list[dict] = []
        self.warnings: list[str] = []
        self.missing_annotations: set[str] = set()
        self.raw_types: list[tuple[Declaration, str]] = []
        self.raw_functions: list[tuple[Declaration, str]] = []

    # -- collection ---------------------------------------------------------
    def collect(self):
        for header in HEADER_ORDER:
            path = header_path(header)
            if not path.exists():
                raise SystemExit(f"missing header: {path}")
            declarations = parse_header(path, f"{header_rel(header)}")
            for declaration in declarations:
                if "detail" in declaration.namespace:
                    continue
                if declaration.kind in {"enum", "struct", "class", "alias"}:
                    self.raw_types.append((declaration, header))
                elif declaration.kind == "function":
                    self.raw_functions.append((declaration, header))
                elif declaration.kind == "constant":
                    self.raw_functions.append((declaration, header))

    def group_for(self, declaration: Declaration, header: str) -> str:
        override = RHI_NAME_OVERRIDES.get(declaration.key)
        if override:
            return override
        if header == "rhi.hpp" and declaration.scope == "":
            for group, names in RHI_TYPE_GROUPS.items():
                if declaration.name in names:
                    return group
        return HEADER_GROUP.get(header, "resources")

    # -- types --------------------------------------------------------------
    def build(self):
        self.collect()

        # Build every type record first so nested and cross links resolve.
        for declaration, header in self.raw_types:
            self.add_type(declaration, header)

        # Resolve groups. Top-level types choose by header/topic; nested types
        # inherit their parent and are linked from the parent page instead of
        # the sidebar.
        for key, record in self.types.items():
            if not record["scope"]:
                record["group"] = self._own_group(record)
        for key, record in self.types.items():
            if record["scope"]:
                parent_key = "::".join(record["key"].split("::")[:-1])
                parent = self.types.get(parent_key)
                if parent is not None:
                    parent["nested"].append(key)
                    record["group"] = parent["group"]
                    record["parent"] = parent_key
                    record["parentName"] = parent["name"]
                else:
                    record["group"] = "resources"

        for key, record in self.types.items():
            if record["scope"]:
                continue
            group = self.groups[record["group"]]
            if record["kind"] == "alias":
                group["aliases"].append(key)
            else:
                group["types"].append(key)

        for declaration, header in self.raw_functions:
            if declaration.kind == "constant":
                self.add_constant(declaration, header)
            else:
                self.add_function(declaration, header)

        self.finalize()

    def add_type(self, declaration: Declaration, header: str):
        key = declaration.key
        annotation = self.annotations_types.get(key, {})
        if not annotation.get("summary"):
            self.missing_annotations.add(f"type {key}")
        summary = annotation.get("summary") or declaration.doc or ""
        source_url = f"{REPO_URL}/blob/{REPO_BRANCH}/{header_rel(header)}#L{declaration.line}"
        members = []
        used_anchors: dict[str, int] = {}
        for member in declaration.members:
            if member.access != "public":
                continue
            base_anchor = f"member-{anchor(member.name)}"
            index = used_anchors.get(base_anchor, 0)
            used_anchors[base_anchor] = index + 1
            member_anchor_value = base_anchor + (f"-{index + 1}" if index else "")
            callable_value, call = call_form(
                declaration.name, member
            ) if member.kind == "method" else (False, "")
            record = {
                "kind": member.kind,
                "name": member.name,
                "anchor": member_anchor_value,
                "type": member.type,
                "default": member.default,
                "signature": member.signature,
                "returnType": member.return_type,
                "qualifiers": member.qualifiers,
                "modifiers": member.modifiers,
                "template": member.template,
                "virtual": member.virtual,
                "static": member.static,
                "pure": member.pure,
                "explicit": member.explicit,
                "params": [merge_parameter(param) for param in member.params],
                "doc": member_doc(annotation, member),
                "callable": callable_value,
                "call": call,
                "line": member.line,
                "sourceUrl": f"{REPO_URL}/blob/{REPO_BRANCH}/{header_rel(header)}#L{member.line}",
            }
            members.append(record)

        value_docs = annotation.get("values", {})
        values = [
            {
                "name": value.name,
                "value": value.value,
                "doc": value_docs.get(value.name) or value.doc,
                "line": value.line,
            }
            for value in declaration.values
        ]

        underlying = declaration.underlying
        record = {
            "id": key,
            "slug": "type-" + re.sub(r"[^a-z0-9]+", "-", key.lower()).strip("-"),
            "key": key,
            "name": declaration.name,
            "scope": declaration.scope,
            "namespace": "::".join(declaration.namespace),
            "parent": "",
            "parentName": "",
            "kind": declaration.kind,
            "kindLabel": KIND_LABELS.get(declaration.kind, declaration.kind),
            "header": f"{header_rel(header)}",
            "headerName": header,
            "line": declaration.line,
            "sourceUrl": source_url,
            "group": "",
            "summary": summary,
            "doc": declaration.doc,
            "notes": annotation.get("notes", []),
            "seeAlso": annotation.get("seeAlso", []),
            "usage": annotation.get("examples", []),
            "declaration": declaration.declaration,
            "template": declaration.template,
            "bases": declaration.bases,
            "underlying": underlying,
            "value": declaration.value,
            "members": members,
            "values": values,
            "nested": [],
            "diagnostic": header in DIAGNOSTIC_HEADERS,
        }
        if not summary:
            record["summary"] = f"`{declaration.name}` 是 {header} 中声明的{KIND_LABELS.get(declaration.kind, '类型')}。"
            self.warnings.append(f"no description for type {key}")
        self.types[key] = record

    def add_constant(self, declaration: Declaration, header: str):
        annotation = self.annotations_functions.get(
            declaration.key, self.annotations_types.get(declaration.key, {})
        )
        if not annotation.get("summary"):
            self.missing_annotations.add(f"constant {declaration.key}")
        group = self.group_for(declaration, header)
        record = {
            "id": declaration.key,
            "slug": "const-" + re.sub(r"[^a-z0-9]+", "-", declaration.key.lower()).strip("-"),
            "key": declaration.key,
            "name": declaration.name,
            "kind": "constant",
            "cat": "constant",
            "kindLabel": "常量",
            "namespace": "::".join(declaration.namespace),
            "header": f"{header_rel(header)}",
            "headerName": header,
            "line": declaration.line,
            "sourceUrl": f"{REPO_URL}/blob/{REPO_BRANCH}/{header_rel(header)}#L{declaration.line}",
            "group": group,
            "summary": annotation.get("summary") or declaration.doc or "",
            "doc": declaration.doc,
            "notes": annotation.get("notes", []),
            "seeAlso": annotation.get("seeAlso", []),
            "declaration": declaration.declaration,
            "value": declaration.value,
            "diagnostic": header in DIAGNOSTIC_HEADERS,
        }
        if not record["summary"]:
            self.warnings.append(f"no description for constant {declaration.key}")
        self.constants.append(record)
        self.groups[group]["constants"].append(record["id"])

    def add_function(self, declaration: Declaration, header: str):
        annotation = self.annotations_functions.get(declaration.key, {})
        if not annotation.get("summary"):
            self.missing_annotations.add(f"function {declaration.key}")
        summary = annotation.get("summary") or declaration.doc or ""
        group = self.group_for(declaration, header)
        overload = 0
        base_id = declaration.key
        while base_id in self.function_ids:
            base_id = f"{declaration.key}#{overload + 1}"
            overload += 1
        args = call_arguments(declaration.params)
        if declaration.return_type in {"", "void"}:
            call = f"{declaration.name}({args});"
        else:
            call = f"auto result = {declaration.name}({args});"
        record = {
            "id": base_id,
            "slug": "fn-" + re.sub(r"[^a-z0-9]+", "-", base_id.lower()).strip("-"),
            "key": declaration.key,
            "name": declaration.name,
            "kind": "function",
            "cat": "function",
            "kindLabel": "函数",
            "namespace": "::".join(declaration.namespace),
            "header": f"{header_rel(header)}",
            "headerName": header,
            "line": declaration.line,
            "sourceUrl": f"{REPO_URL}/blob/{REPO_BRANCH}/{header_rel(header)}#L{declaration.line}",
            "group": group,
            "summary": summary,
            "doc": declaration.doc,
            "notes": annotation.get("notes", []),
            "seeAlso": annotation.get("seeAlso", []),
            "examples": annotation.get("examples", []),
            "declaration": declaration.declaration,
            "template": declaration.template,
            "signature": declaration.declaration,
            "returnType": declaration.return_type,
            "params": [merge_parameter(param) for param in declaration.params],
            "call": call,
            "diagnostic": header in DIAGNOSTIC_HEADERS,
        }
        if not summary:
            record["summary"] = f"`{declaration.name}` 是 {header} 中声明的自由函数。"
            self.warnings.append(f"no description for function {declaration.key}")
        self.function_ids.add(base_id)
        self.functions.append(record)
        self.groups[group]["functions"].append(base_id)

    def _own_group(self, record: dict) -> str:
        header = record["headerName"]
        name = record["name"]
        if header == "rhi.hpp":
            for group, names in RHI_TYPE_GROUPS.items():
                if name in names:
                    return group
            return "resources"
        return HEADER_GROUP.get(header, "resources")

    def finalize(self):
        # Sort sidebar entries alphabetically, keeping aliases after types.
        for group in self.groups.values():
            group["types"].sort(key=lambda key: sort_key(self.types[key]["name"]))
            group["aliases"].sort(key=lambda key: sort_key(self.types[key]["name"]))
            group["functions"].sort(key=lambda fid: sort_key(
                next(fn["name"] for fn in self.functions if fn["id"] == fid)
            ))
            group["constants"].sort(key=lambda cid: sort_key(
                next(cn["name"] for cn in self.constants if cn["id"] == cid)
            ))

        type_count = sum(1 for record in self.types.values() if not record["scope"])
        nested_count = sum(1 for record in self.types.values() if record["scope"])
        member_count = sum(len(record["members"]) for record in self.types.values())
        enum_count = sum(len(record["values"]) for record in self.types.values())
        return {
            "generator": GENERATOR_VERSION,
            "repo": REPO_URL,
            "branch": REPO_BRANCH,
            "groups": list(self.groups.values()),
            "types": self.types,
            "functions": self.functions,
            "constants": self.constants,
            "stats": {
                "types": type_count,
                "nestedTypes": nested_count,
                "members": member_count,
                "enumValues": enum_count,
                "functions": len(self.functions),
                "constants": len(self.constants),
                "headers": len(HEADER_ORDER),
            },
        }


# ---------------------------------------------------------------------------
# Markdown
# ---------------------------------------------------------------------------


def md_escape(text: str) -> str:
    return text.replace("|", "\\|")


def github_anchor(name: str) -> str:
    slug = name.strip().lower()
    slug = re.sub(r"[^\w\u4e00-\u9fff -]", "", slug, flags=re.UNICODE)
    return slug.replace(" ", "-")


def page_link(group: dict, wiki: bool) -> str:
    return group["id"] if wiki else f"{group['id']}.md"


def type_anchor(record: dict, wiki: bool) -> str:
    return github_anchor(record["name"]) if wiki else record["slug"]


def render_markdown(data: dict, wiki: bool = False) -> dict[str, str]:
    pages: dict[str, str] = {}
    overview = data["overview"]
    types = data["types"]
    stats = data["stats"]
    home = [
        "# MikuDanceStudio NG · RHI 开发者参考",
        "",
        "> 本页由 `docs/wiki/tools/gen_rhi_docs.py` 从 RHI 头文件自动生成，"
        "请勿手工编辑。新增或修改类型后重新运行生成器。",
        "",
        overview.get("intro", ""),
        "",
        f"当前收录 **{stats['types']}** 个公开类型（另有 {stats['nestedTypes']} 个嵌套类型）、"
        f"**{stats['members']}** 个成员、**{stats['enumValues']}** 个枚举值、"
        f"**{stats['functions']}** 个自由函数。",
        "",
    ]
    if overview.get("quickstart"):
        home += ["## 快速开始", "", "```cpp", overview["quickstart"].rstrip(), "```", ""]
    if overview.get("principles"):
        home += ["## 设计原则", ""]
        for index, principle in enumerate(overview["principles"], 1):
            home.append(f"{index}. {principle}")
        home.append("")
    home += [
        "## 模块",
        "",
        "| 模块 | 内容 | 类型 |",
        "| --- | --- | --- |",
    ]
    for group in data["groups"]:
        home.append(
            f"| [{group['title']}]({page_link(group, wiki)}) | {group['english']} | "
            f"{len(group['types']) + len(group['aliases'])} |"
        )
    home += ["", "## 阅读建议", ""]
    for line in overview.get("readingOrder", []):
        home.append(f"1. {line}")
    home += ["", "## 文档约定", ""]
    for line in overview.get("conventions", []):
        home.append(f"- {line}")
    home += [
        "",
        "## 维护",
        "",
        "```sh",
        "python3 docs/wiki/tools/gen_rhi_docs.py",
        "python3 docs/wiki/tools/gen_rhi_docs.py --check",
        "```",
        "",
        "所有渲染相关新增类型都必须在本 wiki 中登记，并补充中文摘要与调用示例。",
        "",
    ]
    pages["Home"] = "\n".join(home)

    for group in data["groups"]:
        headers = sorted(
            {
                types[t]["headerName"]
                for t in group["types"] + group["aliases"]
                if t in types
            }
        )
        lines = [
            f"# {group['title']}",
            "",
            group["description"],
            "",
            ("头文件：" + ", ".join(f"`{header_rel(h)}`" for h in headers))
            if headers
            else "",
            "",
        ]
        public_types = [types[key] for key in group["types"]]
        aliases = [types[key] for key in group["aliases"]]
        if public_types:
            lines += ["## 类型", "", "| 类型 | 种类 | 说明 |", "| --- | --- | --- |"]
            for record in public_types:
                summary = md_escape(record["summary"]).split("。")[0]
                lines.append(
                    f"| [`{record['name']}`](#{type_anchor(record, wiki)}) | "
                    f"{record['kindLabel']} | {summary} |"
                )
            lines.append("")
            for record in public_types:
                lines.extend(render_type_markdown(record, wiki))
            nested_types = [
                record
                for record in types.values()
                if record["parent"] in group["types"]
            ]
            nested_types.sort(key=lambda record: sort_key(record["key"]))
            if nested_types:
                lines += ["## 嵌套类型", ""]
                for record in nested_types:
                    lines.extend(
                        render_type_markdown(
                            record,
                            wiki,
                            display_name=f"{record['parentName']}::{record['name']}",
                        )
                    )
        if aliases:
            lines += ["## 别名", ""]
            for record in aliases:
                lines.append(
                    f"- [`{record['name']}`](#{type_anchor(record, wiki)}) = "
                    f"`{record['underlying']}`"
                )
            lines.append("")
            for record in aliases:
                lines.extend(render_type_markdown(record, wiki))
        functions = [
            next(fn for fn in data["functions"] if fn["id"] == fid)
            for fid in group["functions"]
        ]
        if functions:
            lines += ["## 自由函数", ""]
            for fn in functions:
                lines.extend(render_function_markdown(fn))
        constants = [
            next(cn for cn in data["constants"] if cn["id"] == cid)
            for cid in group["constants"]
        ]
        if constants:
            lines += ["## 常量", ""]
            for constant in constants:
                lines += [
                    f"### `{constant['name']}`",
                    "",
                    f"```cpp\n{constant['declaration']}\n```",
                    "",
                    constant["summary"],
                    "",
                ]
        pages[group["id"]] = "\n".join(line for line in lines if line is not None)
    return pages


def render_type_markdown(
    record: dict, wiki: bool = False, display_name: str | None = None
) -> list[str]:
    kind = record["kindLabel"]
    title = display_name or record["name"]
    lines = []
    if wiki:
        lines += [f"### {title}", "", f"*{kind}*", ""]
    else:
        lines += [
            f"<a id=\"{record['slug']}\"></a>",
            "",
            f"### {title} <sub>{kind}</sub>",
            "",
        ]
    lines += [record["summary"], ""]
    if record["doc"] and record["doc"] != record["summary"]:
        lines += [f"> {record['doc']}", ""]
    if record["underlying"]:
        lines += [
            f"```cpp\nusing {record['name']} = {record['underlying']};\n```",
            "",
        ]
    else:
        lines += [f"```cpp\n{record['declaration']}\n```", ""]
    lines += [f"来源：[`{record['header']}:{record['line']}`]({record['sourceUrl']})", ""]
    if record["bases"]:
        lines += [
            "继承/实现：" + ", ".join(f"`{base}`" for base in record["bases"]),
            "",
        ]
    if record["usage"]:
        for example in record["usage"]:
            lines += [
                f"**{example.get('title', '调用示例')}**",
                "",
                "```cpp",
                example["code"].rstrip(),
                "```",
                "",
            ]
    if record["notes"]:
        lines += ["**注意**", ""]
        for note in record["notes"]:
            lines.append(f"- {note}")
        lines.append("")
    if record["values"]:
        lines += ["| 枚举值 | 值 | 说明 |", "| --- | --- | --- |"]
        for value in record["values"]:
            lines.append(
                f"| `{value['name']}` | `{value['value'] or '-'}` | "
                f"{md_escape(value['doc']) or '-'} |"
            )
        lines.append("")
    fields = [
        member
        for member in record["members"]
        if member["kind"] in {"field", "constant", "alias"}
    ]
    if fields:
        lines += ["| 成员 | 类型 | 默认值 | 说明 |", "| --- | --- | --- | --- |"]
        for member in fields:
            default = f"`{member['default']}`" if member["default"] else "-"
            description = md_escape(member["doc"]) or "-"
            lines.append(
                f"| `{member['name']}` | `{md_escape(member['type'])}` | {default} | {description} |"
            )
        lines.append("")
    methods = [member for member in record["members"] if member["kind"] == "method"]
    if methods:
        lines += ["**方法**", ""]
        for member in methods:
            lines += [
                f"<details><summary><code>{md_escape(member['signature'])}</code></summary>",
                "",
            ]
            if member["doc"]:
                lines += [member["doc"], ""]
            if member["params"]:
                lines += ["| 参数 | 类型 | 默认值 |", "| --- | --- | --- |"]
                for param in member["params"]:
                    default = f"`{param['default']}`" if param["default"] else "-"
                    lines.append(
                        f"| `{param['name'] or '-'}` | `{md_escape(param['type'])}` | {default} |"
                    )
                lines.append("")
            if member["callable"]:
                lines += ["```cpp", member["call"], "```", ""]
            lines += ["</details>", ""]
    if record["nested"]:
        lines += [
            "**嵌套类型**："
            + "、".join(f"`{name.split('::')[-1]}`" for name in record["nested"]),
            "",
        ]
    if record["seeAlso"]:
        lines += [
            "**相关类型**：" + "、".join(f"`{name}`" for name in record["seeAlso"]),
            "",
        ]
    lines += ["---", ""]
    return lines


def render_function_markdown(fn: dict) -> list[str]:
    lines = [
        f"#### `{fn['name']}`",
        "",
        fn["summary"],
        "",
        "```cpp",
        fn["declaration"],
        "```",
        "",
    ]
    if fn["params"]:
        lines += ["| 参数 | 类型 | 默认值 |", "| --- | --- | --- |"]
        for param in fn["params"]:
            default = f"`{param['default']}`" if param["default"] else "-"
            lines.append(
                f"| `{param['name'] or '-'}` | `{md_escape(param['type'])}` | {default} |"
            )
        lines += [""]
    if fn["returnType"]:
        lines += [f"返回：`{fn['returnType']}`", ""]
    lines += ["```cpp", fn["call"], "```", ""]
    lines += [f"来源：[`{fn['header']}:{fn['line']}`]({fn['sourceUrl']})", "", "---", ""]
    return lines


def build_data() -> dict:
    annotations = json.loads(ANNOTATIONS_PATH.read_text(encoding="utf-8"))
    builder = Builder(annotations)
    builder.build()
    data = builder.finalize()
    data["overview"] = annotations.get("overview", {})
    data["annotations"] = {
        "warnings": builder.warnings,
        "missingCurated": sorted(builder.missing_annotations),
    }
    return data


def serialize(data: dict) -> str:
    # Sorted keys keep --check stable. The site reads fields by name.
    return json.dumps(data, ensure_ascii=False, indent=2, sort_keys=True) + "\n"


def write_outputs(
    data: dict, check: bool, strict: bool, require_annotations: bool = False
) -> int:
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    REFERENCE_DIR.mkdir(parents=True, exist_ok=True)
    GITHUB_WIKI_DIR.mkdir(parents=True, exist_ok=True)
    payload = serialize(data)
    digest = hashlib.sha256(payload.encode("utf-8")).hexdigest()
    js = (
        "// Generated by docs/wiki/tools/gen_rhi_docs.py. Do not edit by hand.\n"
        "window.RHI_API = "
        + json.dumps(data, ensure_ascii=False, separators=(",", ":"))
        + ";\n"
    )
    markdown_pages = render_markdown(data, wiki=False)
    wiki_pages = render_markdown(data, wiki=True)
    markdown_index = render_markdown_index(data, markdown_pages)

    outputs = {
        DATA_DIR / "rhi-api.json": payload,
        DATA_DIR / "rhi-api.js": js,
        REFERENCE_DIR / "Home.md": markdown_pages["Home"],
        REFERENCE_DIR / "README.md": markdown_index,
    }
    for group in data["groups"]:
        outputs[REFERENCE_DIR / f"{group['id']}.md"] = markdown_pages[group["id"]]
        outputs[GITHUB_WIKI_DIR / f"{group['id']}.md"] = wiki_pages[group["id"]]
    outputs[GITHUB_WIKI_DIR / "Home.md"] = wiki_pages["Home"]
    outputs[GITHUB_WIKI_DIR / "_Sidebar.md"] = render_wiki_sidebar(data)
    outputs[GITHUB_WIKI_DIR / "_Footer.md"] = render_wiki_footer()

    stale: list[str] = []
    for path, content in outputs.items():
        if check:
            existing = path.read_text(encoding="utf-8") if path.exists() else ""
            if existing != content:
                stale.append(str(path.relative_to(ROOT)))
        else:
            path.write_text(content, encoding="utf-8")
    hash_path = DATA_DIR / "rhi-api.hash"
    if check:
        existing = hash_path.read_text(encoding="utf-8").strip() if hash_path.exists() else ""
        if existing != digest:
            stale.append(str(hash_path.relative_to(ROOT)))
    else:
        hash_path.write_text(digest + "\n", encoding="utf-8")

    failed = False
    if strict and data["annotations"]["warnings"]:
        for warning in data["annotations"]["warnings"]:
            print(f"strict: {warning}", file=sys.stderr)
        failed = True
    missing = data["annotations"]["missingCurated"]
    if require_annotations and missing:
        print(
            "missing curated annotations in docs/wiki/tools/annotations.json:",
            file=sys.stderr,
        )
        for item in missing:
            print(f"  {item}", file=sys.stderr)
        failed = True
    if stale:
        print("generated RHI reference is stale:", file=sys.stderr)
        for path in stale:
            print(f"  {path}", file=sys.stderr)
        print("run: python3 docs/wiki/tools/gen_rhi_docs.py", file=sys.stderr)
        failed = True
    if failed:
        return 1
    if not check:
        stats = data["stats"]
        print(
            f"generated {stats['types']} types (+{stats['nestedTypes']} nested), "
            f"{stats['members']} members, {stats['functions']} functions, "
            f"{stats['constants']} constants"
        )
    return 0


def render_wiki_sidebar(data: dict) -> str:
    lines = ["# RHI 参考", "", "[概览](Home)", ""]
    for group in data["groups"]:
        lines.append(f"[{group['title']}]({group['id']})")
    lines += [
        "",
        "---",
        "",
        f"[源码仓库]({REPO_URL})",
        "",
        "新增渲染类型请同步更新本 wiki。",
        "",
    ]
    return "\n".join(lines)


def render_wiki_footer() -> str:
    return (
        "MikuDanceStudio NG · RHI 开发者参考 · "
        "由 `docs/wiki/tools/gen_rhi_docs.py` 生成 · MIT License\n"
    )


def render_markdown_index(data: dict, pages: dict[str, str]) -> str:
    lines = [
        "# RHI 参考索引",
        "",
        "> 由 `docs/wiki/tools/gen_rhi_docs.py` 自动生成。",
        "",
        "| 页面 | 内容 |",
        "| --- | --- |",
    ]
    for group in data["groups"]:
        lines.append(f"| [{group['title']}]({group['id']}.md) | {group['description']} |")
    lines += [
        "",
        "交互式站点：`docs/wiki/index.html`（可直接打开，或在仓库根目录运行 "
        "`python3 -m http.server 8080` 后访问 `/docs/wiki/`）。",
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail if generated files are stale")
    parser.add_argument(
        "--strict",
        action="store_true",
        help="fail when a public declaration has neither a curated nor header description",
    )
    parser.add_argument(
        "--require-annotations",
        action="store_true",
        help="fail unless every public type, function and constant has a curated summary",
    )
    args = parser.parse_args()
    data = build_data()
    return write_outputs(
        data,
        check=args.check,
        strict=args.strict,
        require_annotations=args.require_annotations,
    )


if __name__ == "__main__":
    raise SystemExit(main())
