// SPDX-License-Identifier: GPL-2.0-or-later
// LBP3 Recompiled, EXPERIMENT (first-boot shader builds): translate a shader with no game running.
// Translation normally reads three things from game memory through pointers in the user data: the
// fetch shader, the vertex attributes' V#s, and the tables the SRT walker flattens. An offline tool
// sets these from the shader cache's saved metadata instead. Null (the default) changes nothing.
#pragma once

#include <vector>
#include "shader_recompiler/frontend/fetch_shader.h"
#include "video_core/amdgpu/resource.h"

namespace Shader::Lbp3Offline {

struct Preset {
    const std::vector<u32>* flat_buf = nullptr;          // instead of running the SRT walker
    const Gcn::FetchShaderData* fetch = nullptr;         // instead of parsing the fetch shader
    const std::vector<AmdGpu::Buffer>* attribs = nullptr; // per fetch attribute, instead of its V#
};

extern thread_local const Preset* g_preset;

} // namespace Shader::Lbp3Offline
