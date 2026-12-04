// thps_p8_pipeline_cook: the pipeline half of "Prepare graphics" (owner decision 2026-11-20, shader cooking before Play;
// recomp/gui/src/native_pipeline_cook.h has the store layout, key and receipt).
//
//   thps_p8_pipeline_cook --recipe <native-pipeline-recipe-v1.tsv> --set <translated set dir> [--shaders <dir>]...
//                         (--output <dir> | --publish <store>) [--nice N]
//   thps_p8_pipeline_cook --identify
//
// The recipe names pipelines by their presenter cache key (pipeline_cache_key.h: every creation input, the shaders by SPIR-V digest and
// word count) and carries no shader code. The cook finds each key's shaders among the player's translated set (and the stage's own
// native-shaders), writes the native_pipeline_prewarm file (native-pipelines-v1.bin: the shaders once, then the keys - the format
// plume_backend.cpp's PipelinePrewarm reads and appends), and then opens a render session with native_pipeline_prewarm=3 and
// native_vk_pipeline_cache=1 on those files: the session's own prewarm thread creates every pipeline with the presenter's calls on this
// device, through the VkPipelineCache, which the session saves when it ends. A later game session reads both files: the prewarm thread
// re-creates every pipeline at session start from the cache (a hit, no compile), and a draw that gets there first is a cache hit too.
//
// It then writes receipt.json (native_pipeline_cook.h) last, keyed by the set (the set directory's name), the recipe, this tool and the
// device it cooked on. --publish <store> cooks into <store>/<key>.partial and renames it to <store>/<key> (a bench seeding a user data
// directory); the launcher passes --output <store>/<expected key>.partial and checks the receipt's key before it renames.
//
// Protocol on stdout, one line each (the launcher parses it; diagnostics go to stderr):
//   phase read | phase cook
//   progress <done> <total>
//   device vendor=<hex> device=<hex> driver=<n> uuid=<32 hex> name=<name>
//   result ok key=<cook key> pipelines=<n> created=<n> failed=<n> unresolved=<n> cache_bytes=<n> cook_ms=<n>
//   result error <exit code> | result cancelled
// Exit: 0 ok, 1 usage, 2 the recipe is unreadable or names nothing usable, 3 the session refused the file it was given (internal),
// 4 a write failed, 5 cancelled (SIGTERM / SIGINT; the caller removes the output), 6 no Vulkan device / the session failed.
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include "spirv_output_swap.h"
#include "renderer.h"
#include "native_pipeline_cook.h"
#include "native_translation_set.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#if !defined(_WIN32)
#include <sys/resource.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace fs = std::filesystem;
using thps::native_renderer::RenderSession;
using thps::native_renderer::RenderSessionOptions;

namespace {

std::atomic<bool> g_cancel{false};
extern "C" void on_signal(int) { g_cancel.store(true); }

void say(const std::string& line) {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
[[noreturn]] void finish_error(int code, const char* why) {
    std::fprintf(stderr, "thps_p8_pipeline_cook: %s\n", why);
    say("result error " + std::to_string(code));
    std::exit(code);
}
[[noreturn]] void finish_cancelled() {
    say("result cancelled");
    std::_Exit(5);   // no teardown: the caller removes the output directory
}

// The prewarm file's record checksum (plume_backend.cpp PipelinePrewarm::check_bytes).
uint64_t check_bytes(const uint8_t* data, size_t size) noexcept {
    uint64_t hash = 0x84222325CBF29CE4ull ^ uint64_t(size);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 0x100000001B3ull;
    return hash ^ (hash >> 31);
}
constexpr char kMagic[8] = {'T', 'H', 'P', '8', 'P', 'P', 'L', '\0'};
constexpr uint32_t kFileVersion = 1, kTagShader = 0x52444853u /* SHDR */, kTagPipeline = 0x45504950u /* PIPE */;
constexpr uint32_t kDigestMarker = 0xD16E5701u;

struct ShaderRef {
    uint32_t format = 0;
    std::string entry;
    uint32_t words = 0;
    uint64_t digest = 0;
};
struct RecipeKey {
    uint32_t flags = 0;
    std::vector<uint8_t> key;
    ShaderRef vertex, pixel;
};

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// The key's two shader references: schema 2, then (format, entry, words, digest marker, digest lo, hi) for the vertex and pixel shaders.
bool read_shader_refs(RecipeKey& k) {
    size_t at = 0;
    const auto u32 = [&](uint32_t& v) {
        if (at + 4 > k.key.size()) return false;
        std::memcpy(&v, k.key.data() + at, 4);
        at += 4;
        return true;
    };
    uint32_t schema = 0;
    if (!u32(schema) || schema != 2) return false;
    for (ShaderRef* s : {&k.vertex, &k.pixel}) {
        uint32_t entry = 0, marker = 0, lo = 0, hi = 0;
        if (!u32(s->format) || !u32(entry) || entry == 0 || entry > 256 || at + entry > k.key.size()) return false;
        s->entry.assign(reinterpret_cast<const char*>(k.key.data() + at), entry);
        at += entry;
        if (!u32(s->words) || !u32(marker) || marker != kDigestMarker || !u32(lo) || !u32(hi)) return false;
        s->digest = uint64_t(lo) | (uint64_t(hi) << 32);
        if (!s->digest || !s->words || s->words > 262144) return false;
    }
    return true;
}

// "<flags>\t<key hex>" per line; '#' lines are comments.
std::vector<RecipeKey> read_recipe(const fs::path& path, uint64_t* malformed) {
    std::ifstream in(path);
    if (!in) finish_error(2, "the recipe cannot be read");
    std::vector<RecipeKey> keys;
    std::set<std::pair<uint32_t, std::vector<uint8_t>>> seen;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto tab = line.find('\t');
        RecipeKey k;
        bool ok = tab != std::string::npos && tab > 0 && (line.size() - tab - 1) % 2 == 0;
        if (ok) {
            const std::string flags = line.substr(0, tab);
            ok = flags == "0" || flags == "1";
            k.flags = flags == "1" ? 1u : 0u;
        }
        for (size_t i = tab + 1; ok && i + 1 < line.size(); i += 2) {
            const int hi = hex_value(line[i]), lo = hex_value(line[i + 1]);
            ok = hi >= 0 && lo >= 0;
            k.key.push_back(uint8_t(hi << 4 | lo));
        }
        ok = ok && read_shader_refs(k);
        if (!ok) {
            ++*malformed;
            continue;
        }
        if (!seen.emplace(k.flags, k.key).second) continue;
        keys.push_back(std::move(k));
    }
    return keys;
}

std::vector<uint32_t> read_words(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto size = in.tellg();
    if (size <= 0 || size % 4) return {};
    std::vector<uint32_t> words(size_t(size) / 4);
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(words.data()), size)) return {};
    return words;
}

void put32(std::vector<uint8_t>& out, uint32_t v) {
    const size_t at = out.size();
    out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}
bool write_record(std::FILE* f, uint32_t tag, const std::vector<uint8_t>& payload) {
    const uint32_t head[2] = {tag, uint32_t(payload.size())};
    const uint64_t sum = check_bytes(payload.data(), payload.size());
    return std::fwrite(head, sizeof head, 1, f) == 1 && (payload.empty() || std::fwrite(payload.data(), payload.size(), 1, f) == 1) &&
           std::fwrite(&sum, sizeof sum, 1, f) == 1;
}

std::string identity_line(const RenderSession::DeviceIdentity& id) {
    char head[96];
    std::snprintf(head, sizeof head, "device vendor=%04x device=%04x driver=%u uuid=", id.vendor_id, id.device_id, id.driver_version);
    std::string line = head;
    static constexpr char kHex[] = "0123456789abcdef";
    for (uint8_t b : id.cache_uuid) {
        line.push_back(kHex[b >> 4]);
        line.push_back(kHex[b & 15]);
    }
    std::string name = id.name;
    for (char& c : name)
        if (c == ' ' || c == '\t' || c == '"' || c == '\\' || static_cast<unsigned char>(c) < 32) c = '_';
    return line + " name=" + name;
}

int usage() {
    std::fprintf(stderr,
                 "usage: thps_p8_pipeline_cook --recipe <tsv> --set <translated set dir> [--shaders <dir>]... (--output <dir> | --publish <store>) [--nice N]\n"
                 "       thps_p8_pipeline_cook --identify\n");
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    fs::path recipe, set_dir, output, publish;
    std::vector<fs::path> shader_dirs;
    int nice_value = 0;
    bool identify = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == "--identify") identify = true;
        else if (a == "--recipe") { if (const char* v = value()) recipe = v; else return usage(); }
        else if (a == "--set") { if (const char* v = value()) set_dir = v; else return usage(); }
        else if (a == "--shaders") { if (const char* v = value()) shader_dirs.emplace_back(v); else return usage(); }
        else if (a == "--output") { if (const char* v = value()) output = v; else return usage(); }
        else if (a == "--publish") { if (const char* v = value()) publish = v; else return usage(); }
        else if (a == "--nice") { if (const char* v = value()) nice_value = std::atoi(v); else return usage(); }
        else return usage();
    }
    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);
#if !defined(_WIN32)
    if (nice_value > 0) (void)setpriority(PRIO_PROCESS, 0, std::min(nice_value, 19));
#endif
    if (identify) {
        try {
            RenderSession session{RenderSessionOptions{}};
            say(identity_line(session.device_identity()));
            say("result ok");
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "thps_p8_pipeline_cook: %s\n", error.what());
            finish_error(6, "no Vulkan device");
        }
    }
    if (recipe.empty() || set_dir.empty() || output.empty() == publish.empty()) return usage();
    const auto started = std::chrono::steady_clock::now();
    namespace pc = thps::pipeline_cook;
    pc::CookReceipt receipt;
    receipt.inputs.set_key = fs::path(set_dir).lexically_normal().filename().string();
    if (receipt.inputs.set_key.empty()) receipt.inputs.set_key = fs::path(set_dir).lexically_normal().parent_path().filename().string();
    if (!thps::native_translation::IsSetKey(receipt.inputs.set_key)) finish_error(2, "the set directory is not named by its key");
    std::error_code self_ec;
#if defined(_WIN32)
    // Windows: this executable's own path (there is no /proc; under Wine, /proc/self/exe would name the Wine loader).
    fs::path self;
    {
        wchar_t module[32768];
        const DWORD length = GetModuleFileNameW(nullptr, module, DWORD(sizeof module / sizeof module[0]));
        if (length == 0 || length >= sizeof module / sizeof module[0]) self_ec = std::make_error_code(std::errc::filename_too_long);
        else self = fs::path(std::wstring(module, length));
    }
#elif defined(__APPLE__)
    char self_raw[4096];
    std::uint32_t self_raw_size = sizeof self_raw;
    const fs::path self = _NSGetExecutablePath(self_raw, &self_raw_size) == 0 ? fs::canonical(self_raw, self_ec) : fs::path();
    if (self.empty()) self_ec = std::make_error_code(std::errc::no_such_file_or_directory);
#else
    const fs::path self = fs::canonical("/proc/self/exe", self_ec);
#endif
    if (self_ec || !thps::native_translation::Sha256File(self, &receipt.inputs.tool_sha256) ||
        !thps::native_translation::Sha256File(recipe, &receipt.inputs.recipe_sha256))
        finish_error(2, "the recipe or this tool cannot be hashed");

    say("phase read");
    uint64_t malformed = 0;
    std::vector<RecipeKey> keys = read_recipe(recipe, &malformed);
    if (keys.empty()) finish_error(2, "the recipe names no pipeline");
    // Which shaders are wanted, by word count first (a file whose size differs is never read).
    std::map<uint64_t, const ShaderRef*> wanted;
    std::set<uint32_t> wanted_sizes;
    for (const auto& k : keys)
        for (const ShaderRef* s : {&k.vertex, &k.pixel}) {
            wanted.emplace(s->digest, s);
            wanted_sizes.insert(s->words);
        }
    std::unordered_map<uint64_t, std::vector<uint32_t>> found;
    std::vector<fs::path> dirs{set_dir};
    dirs.insert(dirs.end(), shader_dirs.begin(), shader_dirs.end());
    uint64_t scanned = 0;
    for (const fs::path& dir : dirs) {
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (g_cancel.load()) finish_cancelled();
            const fs::path& p = it->path();
            if (p.extension() != ".spv") continue;
            std::error_code size_ec;
            const auto size = it->file_size(size_ec);
            // A fragment program is read whatever its size: the single-output variants below differ from it in length (all fragment
            // programs together are ~19 MB of a 425 MB set).
            const bool fragment = p.filename().string().ends_with(".frag.spv");
            if (size_ec || size % 4 || (!fragment && !wanted_sizes.count(uint32_t(size / 4)))) continue;
            std::vector<uint32_t> words = read_words(p);
            ++scanned;
            if (words.empty()) continue;
            const uint64_t digest = thps::native_renderer::digest_spirv(words);
            // native_offscreen_pass: an MRT fragment program's outputs are drawn as passes of their own, by the same words with output
            // locations 0 and 1 exchanged, or (native_offscreen_single_output) by a program declaring one output alone (spirv_output_swap.h);
            // those variants' pipelines are cooked from the translated program they derive from.
            if (fragment) {
                for (int kind = 0; kind < 3; ++kind) {
                    auto variant = kind == 2 ? thps::native_renderer::spirv_swap_output_locations01(words)
                                             : thps::native_renderer::spirv_single_output(words, uint32_t(kind));
                    if (variant.empty()) continue;
                    const uint64_t variant_digest = thps::native_renderer::digest_spirv(variant);
                    if (wanted.count(variant_digest) && !found.count(variant_digest)) found.emplace(variant_digest, std::move(variant));
                }
            }
            if (wanted.count(digest) && !found.count(digest)) found.emplace(digest, std::move(words));
        }
        if (ec && dir == set_dir) finish_error(2, "the translated set cannot be listed");
    }
    std::vector<const RecipeKey*> usable;
    uint64_t unresolved = 0;
    for (const auto& k : keys) {
        if (found.count(k.vertex.digest) && found.count(k.pixel.digest)) usable.push_back(&k);
        else ++unresolved;
    }
    std::fprintf(stderr, "thps_p8_pipeline_cook: recipe %zu keys (%llu malformed), %zu usable, %llu unresolved; %zu of %zu shaders found (%llu files read)\n",
                 keys.size(), (unsigned long long)malformed, usable.size(), (unsigned long long)unresolved, found.size(), wanted.size(),
                 (unsigned long long)scanned);
    if (usable.empty()) finish_error(2, "no recipe pipeline has its shaders in the translated set");

    // The prewarm file: the shaders once, then the pipelines.
    std::error_code ec;
    if (!publish.empty()) {
        // The key needs the device, known once the session is open: cook into a fixed work directory and rename it at the end (the
        // session names its files only in logs).
        output = publish / (std::string("cook") + pc::kPartialSuffix);
        fs::remove_all(output, ec);
    }
    fs::create_directories(output, ec);
    const fs::path prewarm = output / "native-pipelines-v1.bin";
    const fs::path vk_cache = output / "native-vk-pipeline-cache-v1.bin";
    fs::remove(prewarm, ec);
    fs::remove(vk_cache, ec);
    {
        std::FILE* f = std::fopen(prewarm.c_str(), "wb");
        if (!f) finish_error(4, "cannot create the prewarm file");
        const uint32_t head[2] = {kFileVersion, 2u};
        bool ok = std::fwrite(kMagic, sizeof kMagic, 1, f) == 1 && std::fwrite(head, sizeof head, 1, f) == 1;
        std::set<uint64_t> written;
        for (const RecipeKey* k : usable)
            for (const ShaderRef* s : {&k->vertex, &k->pixel}) {
                if (!written.insert(s->digest).second) continue;
                const auto& words = found.at(s->digest);
                std::vector<uint8_t> payload;
                put32(payload, uint32_t(s->digest));
                put32(payload, uint32_t(s->digest >> 32));
                put32(payload, s->format);
                put32(payload, uint32_t(s->entry.size()));
                payload.insert(payload.end(), s->entry.begin(), s->entry.end());
                put32(payload, uint32_t(words.size()));
                const size_t at = payload.size();
                payload.resize(at + words.size() * 4);
                std::memcpy(payload.data() + at, words.data(), words.size() * 4);
                ok = ok && write_record(f, kTagShader, payload);
            }
        for (const RecipeKey* k : usable) {
            std::vector<uint8_t> payload;
            put32(payload, k->flags);
            payload.insert(payload.end(), k->key.begin(), k->key.end());
            ok = ok && write_record(f, kTagPipeline, payload);
        }
        ok = std::fflush(f) == 0 && ok;
        ok = std::fclose(f) == 0 && ok;
        if (!ok) finish_error(4, "writing the prewarm file failed");
    }

    say("phase cook");
    say("progress 0 " + std::to_string(usable.size()));
    RenderSession::PipelinePrewarmProgress progress;
    std::unique_ptr<RenderSession> session;
    try {
        RenderSessionOptions options;
        options.pipeline_cache = true;
        options.vk_pipeline_cache = 1;
        options.vk_pipeline_cache_file = vk_cache.string();
        options.pipeline_prewarm = 3;
        options.pipeline_prewarm_file = prewarm.string();
        options.pipeline_prewarm_threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
        session = std::make_unique<RenderSession>(options);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "thps_p8_pipeline_cook: %s\n", error.what());
        finish_error(6, "the render session could not be created");
    }
    const RenderSession::DeviceIdentity identity = session->device_identity();
    say(identity_line(identity));
    if (!pc::ParseIdentityText(identity_line(identity).substr(7), &receipt.inputs.device))
        finish_error(6, "the device identity cannot be read");
    receipt.cook_key = pc::ComputeCookKey(receipt.inputs);
    uint64_t last = ~0ull;
    for (;;) {
        if (g_cancel.load()) finish_cancelled();
        progress = session->pipeline_prewarm_progress();
        if (!progress.active) finish_error(3, "the session has no pipeline prewarm");
        const uint64_t done = progress.created + progress.failed;
        if (done != last) {
            last = done;
            say("progress " + std::to_string(std::min<uint64_t>(done, usable.size())) + " " + std::to_string(usable.size()));
        }
        if (progress.done) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (progress.loaded != usable.size() || progress.rejected != 0) {
        std::fprintf(stderr, "thps_p8_pipeline_cook: the session kept %llu of %zu pipelines (%llu rejected)\n",
                     (unsigned long long)progress.loaded, usable.size(), (unsigned long long)progress.rejected);
        finish_error(3, "the session did not take the prewarm file as written");
    }
    session.reset();   // saves the VkPipelineCache (PipelineCacheStore, tmp + rename)
    const auto cache_bytes = fs::file_size(vk_cache, ec);
    if (ec || cache_bytes == 0) finish_error(4, "the pipeline cache was not saved");
    const auto cook_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    receipt.pipelines = usable.size();
    receipt.created = progress.created;
    receipt.failed = progress.failed;
    receipt.unresolved = unresolved;
    receipt.cache_bytes = cache_bytes;
    receipt.cook_ms = uint64_t(cook_ms);
    {
        std::ofstream out(output / pc::kReceiptName, std::ios::binary | std::ios::trunc);
        out << pc::RenderCookReceipt(receipt);
        out.flush();
        if (!out) finish_error(4, "the receipt could not be written");
    }
    if (!publish.empty()) {
        const fs::path dir = publish / receipt.cook_key;
        fs::remove_all(dir, ec);
        fs::rename(output, dir, ec);
        if (ec) finish_error(4, "the cook could not be published");
        if (pc::CheckCookCheap(dir, receipt.cook_key) != pc::CookCheck::Ok) finish_error(3, "the published cook fails its own check");
        std::fprintf(stderr, "thps_p8_pipeline_cook: published %s\n", dir.string().c_str());
    }
    say("result ok key=" + receipt.cook_key + " pipelines=" + std::to_string(usable.size()) + " created=" + std::to_string(progress.created) +
        " failed=" + std::to_string(progress.failed) + " unresolved=" + std::to_string(unresolved) +
        " cache_bytes=" + std::to_string(cache_bytes) + " cook_ms=" + std::to_string(cook_ms));
    return 0;
}
