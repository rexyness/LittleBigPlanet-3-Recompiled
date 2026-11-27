// The shader refresh after an update (shadPS4 video_core/renderer_vulkan/lbp3_shader_refresh.h),
// offline against ground truth: refresh a cache written by an older translator, then compare each
// refreshed shader with what the current game built for the same shader and draw state.
//
//   shaderrefreshtest <old cache> <current cache> [game folder...]
//
// <old cache> is a COPY of a cache folder named CUSA00473 (it is rewritten), for example of
// user\shader_cache\CUSA00473_pre_single_20261114, from before the version-8 translator. <current
// cache> is a cache the current build wrote on the same GPU (only read). The game folders default
// to game_dir.txt's CUSA00473 and CUSA00473-patch. No GPU is used: translation needs only the
// GPU profile, read from the old cache's profile.bin.
//
// Passes when every refreshed shader that the current cache also has (same shader, equal draw
// state) is byte-identical to it. Also prints how many of the old cache's pipelines the boot
// preload could load before and after.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/serdes.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/specialization.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/lbp3_shader_refresh.h"
#include "video_core/renderer_vulkan/vk_pipeline_serialization.h"

namespace Core {
void InitElfInfo(const char* serial, u32 sdkVersion);  // gpu/shadps4_glue.cpp
}
namespace Vulkan {
bool LoadShaderMeta(Serialization::Archive& ar, Shader::Info& info, Shader::StageSpecialization& spec,
                    size_t& perm_idx);  // vk_pipeline_serialization.cpp
}

namespace fs = std::filesystem;

namespace {

std::vector<u8> ReadFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return f ? std::vector<u8>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>())
             : std::vector<u8>{};
}

bool Current(const std::vector<u8>& meta) {
    if (meta.size() < 8) return false;
    u32 v[2];
    std::memcpy(v, meta.data(), 8);
    return v[0] == Vulkan::Lbp3ShaderMetaVersion() && v[1] == Vulkan::Lbp3ShaderBinaryVersion();
}

struct Variant {
    std::unique_ptr<Shader::Info> info;
    Shader::StageSpecialization spec;
    fs::path spv;
};

// Every current entry of a cache folder, by shader.
std::unordered_map<u64, std::vector<Variant>> CurrentVariants(const fs::path& dir) {
    std::unordered_map<u64, std::vector<Variant>> out;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".meta") continue;
        auto bytes = ReadFile(e.path());
        if (!Current(bytes)) continue;
        Variant v;
        v.info = std::make_unique<Shader::Info>();
        size_t perm_idx{};
        Serialization::Archive ar{std::move(bytes)};
        if (!Vulkan::LoadShaderMeta(ar, *v.info, v.spec, perm_idx)) continue;
        v.spec.info = v.info.get();
        char name[64];
        std::snprintf(name, sizeof(name), "0x%016llx_%zu.spv", (unsigned long long)v.info->pgm_hash, perm_idx);
        v.spv = dir / name;
        out[v.info->pgm_hash].push_back(std::move(v));
    }
    return out;
}

// Pipelines whose every stage entry is current: what the boot preload can load (conflicts aside).
int LoadablePipelines(const fs::path& dir) {
    int n = 0;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".key") continue;
        const auto key = ReadFile(e.path());
        if (key.size() < 16) continue;
        u32 is_compute{};
        std::memcpy(&is_compute, key.data() + 4, 4);
        const int stages = is_compute ? 1 : 6;
        bool ok = key.size() >= size_t(8 + stages * 8);
        for (int s = 0; ok && s < stages; ++s) {
            u64 h{};
            std::memcpy(&h, key.data() + 8 + s * 8, 8);
            if (!h) continue;
            char name[32];
            std::snprintf(name, sizeof(name), "0x%016llx.meta", (unsigned long long)h);
            ok = Current(ReadFile(dir / name));
        }
        n += ok;
    }
    return n;
}

std::vector<fs::path> GameRoots() {
    fs::path game;
    if (const char* v = std::getenv("LBP3_GAME_DIR"); v && *v) {
        game = v;
    } else if (std::ifstream f("game_dir.txt"); f) {
        std::string line;
        std::getline(f, line);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        game = line;
    }
    return {game / "CUSA00473-patch", game / "CUSA00473"};
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: shaderrefreshtest <old cache copy\\CUSA00473> <current cache> [game folder...]\n");
        return 2;
    }
    const fs::path old_cache = fs::absolute(argv[1]);
    const fs::path current_cache = fs::absolute(argv[2]);
    if (old_cache.filename() != "CUSA00473") {
        std::printf("the old cache copy must be a folder named CUSA00473 (the serial names it)\n");
        return 2;
    }
    std::vector<fs::path> roots;
    for (int i = 3; i < argc; ++i) roots.emplace_back(argv[i]);
    if (roots.empty()) roots = GameRoots();

    const auto profile_bytes = ReadFile(old_cache / "profile.bin");
    if (profile_bytes.size() != sizeof(Shader::Profile)) {
        std::printf("profile.bin: %zu bytes, expected %zu\n", profile_bytes.size(), sizeof(Shader::Profile));
        return 2;
    }
    Shader::Profile profile{};
    std::memcpy(&profile, profile_bytes.data(), sizeof(profile));

    const int loadable_before = LoadablePipelines(old_cache);

    // The storage opens <LBP3_SHADER_CACHE_DIR>\<serial>.
    _putenv_s("LBP3_SHADER_CACHE_DIR", old_cache.parent_path().string().c_str());
    Core::InitElfInfo("CUSA00473", 0x02000000);
    auto& db = Storage::DataBase::Instance();
    db.Open();
    const auto r = Vulkan::Lbp3ShaderRefresh::Run(profile, roots);
    db.Close();
    std::printf("refresh: %s%s; %u entries, %u stale: %u refreshed, %u not in the game files, %u current "
                "under another index, %u geometry or tessellation, %u rescaled for another render size, "
                "%u older layout, %u failed; "
                "%.1f s reading the game files, %.1f s translating\n",
                r.ran ? "ran" : "didn't run", r.skipped.empty() ? "" : (" (" + r.skipped + ")").c_str(),
                r.metas, r.stale, r.refreshed, r.no_code, r.duplicate, r.other_stage, r.other_rescale,
                r.unreadable,
                r.failed, r.find_seconds, r.translate_seconds);

    const int loadable_after = LoadablePipelines(old_cache);
    std::printf("pipelines the preload can load: %d before, %d after\n", loadable_before, loadable_after);

    // Ground truth: the same shader with equal draw state in the current cache.
    const auto refreshed = CurrentVariants(old_cache);
    const auto current = CurrentVariants(current_cache);
    int identical = 0, different = 0, unpaired = 0, unpaired_shader_seen = 0;
    for (const auto& [pgm, variants] : refreshed) {
        const auto it = current.find(pgm);
        for (const auto& v : variants) {
            const Variant* match = nullptr;
            if (it != current.end()) {
                for (const auto& c : it->second) {
                    if (c.spec == v.spec) {
                        match = &c;
                        break;
                    }
                }
            }
            if (!match) {
                ++unpaired;
                unpaired_shader_seen += it != current.end();
                continue;
            }
            if (ReadFile(v.spv) == ReadFile(match->spv)) {
                ++identical;
            } else {
                ++different;
                std::printf("DIFFERENT %016llx: %s vs %s\n", (unsigned long long)pgm,
                            v.spv.filename().string().c_str(), match->spv.filename().string().c_str());
            }
        }
    }
    std::printf("refreshed shaders against the current cache: %d identical, %d different, %d with no "
                "equal entry there (%d of them a shader it has under other draw state)\n",
                identical, different, unpaired, unpaired_shader_seen);
    const bool pass = r.ran && different == 0 && identical > 0;
    std::printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
