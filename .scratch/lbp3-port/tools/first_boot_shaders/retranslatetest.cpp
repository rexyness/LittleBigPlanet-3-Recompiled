// EXPERIMENT (first-boot shader builds), not for the repo: can a cached shader be translated again
// with no game running? For each live meta in a shadPS4 shader cache, take the shader's PS4 code
// from the game files (extracted by scan_game_shaders.py), the draw-time state from the meta
// (runtime info, bindings, flat user data, fetch shader data, vertex input classes) and the GPU
// profile from profile.bin, translate it, and compare the SPIR-V with the cached one.
//
// retranslatetest <cache_dir> <code_dir> [first] [count] [--stage vs|ps|cs|gs] [--dump <dir>]
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "common/serdes.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/lbp3_offline.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/runtime_info.h"
#include "shader_recompiler/specialization.h"

namespace Vulkan {
bool LoadShaderMeta(Serialization::Archive& ar, Shader::Info& info,
                    Shader::StageSpecialization& spec, size_t& perm_idx);
}

namespace fs = std::filesystem;

static std::vector<u8> ReadFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static const char* StageName(Shader::SwStage s) {
    switch (s) {
    case Shader::SwStage::Fragment: return "ps";
    case Shader::SwStage::Vertex: return "vs";
    case Shader::SwStage::Geometry: return "gs";
    case Shader::SwStage::Compute: return "cs";
    default: return "other";
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: retranslatetest <cache_dir> <code_dir> [first] [count] [--stage s] [--dump dir]\n");
        return 2;
    }
    const fs::path cache_dir = argv[1], code_dir = argv[2];
    size_t first = argc > 3 && argv[3][0] != '-' ? std::stoul(argv[3]) : 0;
    size_t count = argc > 4 && argv[4][0] != '-' ? std::stoul(argv[4]) : SIZE_MAX;
    std::string only_stage;
    fs::path dump_dir;
    for (int i = 3; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--stage") only_stage = argv[i + 1];
        if (std::string(argv[i]) == "--dump") dump_dir = argv[i + 1];
    }

    const auto profile_bytes = ReadFile(cache_dir / "profile.bin");
    if (profile_bytes.size() != sizeof(Shader::Profile)) {
        std::printf("profile.bin: %zu bytes, expected %zu\n", profile_bytes.size(), sizeof(Shader::Profile));
        return 2;
    }
    Shader::Profile profile{};
    std::memcpy(&profile, profile_bytes.data(), sizeof(profile));

    // Live metas only (both versions current), in name order so runs are repeatable.
    std::vector<fs::path> metas;
    for (const auto& e : fs::directory_iterator(cache_dir)) {
        if (e.path().extension() != ".meta") continue;
        metas.push_back(e.path());
    }
    std::sort(metas.begin(), metas.end());

    struct Tally { int same = 0, differ = 0, no_code = 0, no_spv = 0, stale = 0; };
    std::map<std::string, Tally> tally;
    size_t index = 0, done = 0;
    for (const auto& meta_path : metas) {
        auto bytes = ReadFile(meta_path);
        Serialization::Archive ar{std::move(bytes)};
        Shader::Info saved{};
        Shader::StageSpecialization spec{};
        size_t perm_idx{};
        if (!Vulkan::LoadShaderMeta(ar, saved, spec, perm_idx)) {
            ++tally["stale"].stale;
            continue;
        }
        const std::string stage = StageName(saved.sw_stage);
        if (!only_stage.empty() && stage != only_stage) continue;
        if (index++ < first) continue;
        if (done >= count) break;
        ++done;
        auto& t = tally[stage];

        char name[64];
        std::snprintf(name, sizeof(name), "%016llx.bin", (unsigned long long)saved.pgm_hash);
        const auto code_bytes = ReadFile(code_dir / name);
        // One line per variant, for counting whole pipelines: RESULT <meta name> <stage> <result>
        const std::string variant = meta_path.stem().string();
        if (code_bytes.empty()) {
            ++t.no_code;
            std::printf("RESULT %s %s nocode\n", variant.c_str(), stage.c_str());
            continue;
        }
        std::snprintf(name, sizeof(name), "0x%016llx_%zu.spv", (unsigned long long)saved.pgm_hash, perm_idx);
        const auto cached_bytes = ReadFile(cache_dir / name);
        if (cached_bytes.empty()) {
            ++t.no_spv;
            continue;
        }

        std::vector<u32> code(code_bytes.size() / 4);
        std::memcpy(code.data(), code_bytes.data(), code.size() * 4);
        std::array<u32, Shader::ShaderParams::NumShaderUserData> ud{};
        for (size_t i = 0; i < ud.size() && i < saved.flattened_ud_buf.size(); ++i) {
            ud[i] = saved.flattened_ud_buf[i];
        }
        const Shader::ShaderParams params{.user_data = ud, .code = code, .hash = saved.pgm_hash};
        Shader::Info info(saved.hw_stage, saved.sw_stage, params);

        // The V#s of the vertex inputs: only their number class and swizzle are saved.
        std::vector<AmdGpu::Buffer> attribs;
        for (const auto& a : spec.vs_attribs) {
            AmdGpu::Buffer b{};
            b.data_format = u32(AmdGpu::DataFormat::Format32_32_32_32);
            b.num_format = a.num_class == AmdGpu::NumberClass::Sint   ? u32(AmdGpu::NumberFormat::Sint)
                           : a.num_class == AmdGpu::NumberClass::Uint ? u32(AmdGpu::NumberFormat::Uint)
                                                                      : u32(AmdGpu::NumberFormat::Float);
            b.dst_sel_x = u32(a.dst_select.r);
            b.dst_sel_y = u32(a.dst_select.g);
            b.dst_sel_z = u32(a.dst_select.b);
            b.dst_sel_w = u32(a.dst_select.a);
            attribs.push_back(b);
        }
        Shader::Lbp3Offline::Preset preset{};
        preset.flat_buf = &saved.flattened_ud_buf;
        if (!spec.fetch_shader_data.Empty()) {
            preset.fetch = &spec.fetch_shader_data;
            preset.attribs = &attribs;
        }
        Shader::Lbp3Offline::g_preset = &preset;

        auto runtime_info = spec.runtime_info;
        auto binding = spec.start;
        Shader::Pools pools;
        const auto program = Shader::TranslateProgram(code, pools, info, runtime_info, profile);
        const auto spv = Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, program, binding);
        Shader::Lbp3Offline::g_preset = nullptr;

        const bool same = spv.size() * 4 == cached_bytes.size() &&
                          std::memcmp(spv.data(), cached_bytes.data(), cached_bytes.size()) == 0;
        if (same) {
            ++t.same;
        } else {
            ++t.differ;
            std::printf("DIFFER %s %016llx perm %zu: %zu vs cached %zu bytes\n", stage.c_str(),
                        (unsigned long long)saved.pgm_hash, perm_idx, spv.size() * 4, cached_bytes.size());
            if (!dump_dir.empty()) {
                fs::create_directories(dump_dir);
                std::snprintf(name, sizeof(name), "%016llx_%zu.new.spv", (unsigned long long)saved.pgm_hash, perm_idx);
                std::ofstream(dump_dir / name, std::ios::binary)
                    .write(reinterpret_cast<const char*>(spv.data()), spv.size() * 4);
            }
        }
        std::printf("RESULT %s %s %s\n", variant.c_str(), stage.c_str(), same ? "same" : "differ");
        std::fflush(stdout);
    }

    for (const auto& [stage, t] : tally) {
        std::printf("%-6s same %d, differ %d, no game code %d, no cached spv %d, stale %d\n",
                    stage.c_str(), t.same, t.differ, t.no_code, t.no_spv, t.stale);
    }
    return 0;
}
