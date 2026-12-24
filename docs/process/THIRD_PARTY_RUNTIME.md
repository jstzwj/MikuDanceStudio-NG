# Runtime components

The editor is distributed under the repository's MIT license. Dynamically
linked Qt remains replaceable by a compatible shared build.

* Qt 6.8.3 (qtbase, qtmultimedia and platform dependencies): LGPLv3/GPL alternatives
  and component-specific third-party notices. License texts are in `Qt/`.
  Corresponding source: https://download.qt.io/archive/qt/6.8/6.8.3/submodules/
  Third-party attribution: https://doc.qt.io/qt-6.8/licenses-used-in-qt.html
* The spectral sensor and reconstruction tables sample and transform the International
  Commission on Illumination's 2019 CIE 1931 2-degree colour-matching functions and
  D65 daylight distribution. The adapted table is licensed under CC BY-SA 4.0.
  [Observer data](https://doi.org/10.25039/CIE.DS.xvudnb9b) ?
  [D65 data](https://doi.org/10.25039/CIE.DS.hjfjmt59) ?
  [License](https://creativecommons.org/licenses/by-sa/4.0/)
* Bullet 2.75: zlib license, `Bullet/LICENSE.txt`; unmodified source is retained
  under this repository's `code/recipes/bullet275/bullet-src` directory.
* CORTAO screen-space ambient occlusion, adapted from Daniel Isheden's MIT-licensed
  reference implementation. See [upstream source](https://github.com/theagentd/CORTAO/tree/420b168d88dd6f9276077ba62f3711cac9d7b46c)
  and `CORTAO/LICENSE`.
* stb_image: MIT/public-domain alternatives, full notice in `stb_image.h`.
* DXC, for runtime FX compilation and Vulkan/Metal: upstream res/licenses/notices in `DXC/`.
  Pinned binary source: https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.8.2505.1
  macOS source revision: b106a961d09221b3c5bdb37be45b679257da08b8.
* SPIRV-Cross, native Metal builds: Apache-2.0/MIT alternatives; statically linked
  MSL compiler, full notice in `SPIRV-Cross/LICENSE`.
  Source: https://github.com/KhronosGroup/SPIRV-Cross/tree/a0fba56c34a6700f1724bf9b751da5b488a3775c
* MoltenVK 1.4.2, macOS builds with Vulkan: Apache-2.0; notices in `MoltenVK/`.
  Source: https://github.com/KhronosGroup/MoltenVK/tree/v1.4.2
* Windows includes Microsoft's redistributable compiler runtime. Linux system
  graphics/audio services and GPU drivers remain host dependencies.
* Linux native WAV output uses the dynamically linked PulseAudio client library
  (LGPL-2.1-or-later), also compatible with PipeWire's PulseAudio service.
  Development builds require `libpulse-dev` (API >=13); installed systems need
  `libpulse.so.0` and a running audio service. Source and license:
  https://gitlab.freedesktop.org/pulseaudio/pulseaudio

Offline video/audio export uses Qt's FFmpeg multimedia plugin and its deployed shared libraries;
their corresponding source and notices are available in the Qt multimedia source
archive for this exact Qt version. No external ffmpeg executable is required or shipped.
No external models, Ray assets or original
MMD executable are included in this distribution.
