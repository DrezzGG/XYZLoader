#include <jni.h>
#include <mod/amlmod.h>
#include "isautils.h"
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <fstream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cerrno>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>

#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 4096
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define TAG "DrezzXYZLoader"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

MYMOD(drezz.xyzloader, DrezzXYZLoader, 1.0, Drezz)
NEEDGAME(com.rockstargames.gtasa)

namespace xyz {
struct Config {
    std::string mod_directory = "/storage/emulated/0/XYZLoader";
};

struct ModConfig {
    std::map<std::string, bool> folders;
    std::map<std::string, bool> files;
    bool root_files_enabled = true;
};

struct Candidate {
    std::string absolute;
    std::string relative;
};

// Decoded pixels stay alive for the runtime texture-lookup integration.
// Keep the cache bounded for low-memory Android devices.
struct PngTextureData {
    std::string source_path;
    int width = 0;
    int height = 0;
    void* rw_texture = nullptr;
};

static std::map<std::string, PngTextureData> g_png_texture_registry;
static std::map<std::string, std::string> g_png_lookup_by_name;
static std::set<std::string> g_png_ambiguous_names;
static constexpr size_t kMaxDecodedPngBytes = 32ULL * 1024ULL * 1024ULL;
static ISAUtils* g_sa_utils = nullptr;
static bool g_texture_listener_registered = false;
static bool g_supported_game_build = false;
static bool g_scan_complete = false;
static size_t g_texture_lookup_calls = 0;
static size_t g_texture_lookup_hits = 0;
static std::ofstream g_modloader_log;
static std::mutex g_modloader_log_mutex;

static void modloader_log(const std::string& message);

static void* g_gtasa_handle = nullptr;
using NvFOpenFn = void* (*)(const char*, const char*, bool, bool);
static NvFOpenFn g_original_nv_fopen = nullptr;
static uintptr_t g_nv_fopen_address = 0;
static bool g_stream_hook_installed = false;
static std::string g_mods_directory;
static std::string g_game_directory;
static std::map<std::string, std::vector<std::string>> g_stream_replacements;
static size_t g_stream_open_hits = 0;
using RwRasterCreateFn = void* (*)(int, int, int, int);
using RwRasterLockFn = unsigned char* (*)(void*, unsigned char, int);
using RwRasterUnlockFn = void* (*)(void*);
using RwRasterDestroyFn = void* (*)(void*);
using RwTextureCreateFn = void* (*)(void*);
static RwRasterCreateFn g_rw_raster_create = nullptr;
static RwRasterLockFn g_rw_raster_lock = nullptr;
static RwRasterUnlockFn g_rw_raster_unlock = nullptr;
static RwRasterDestroyFn g_rw_raster_destroy = nullptr;
static RwTextureCreateFn g_rw_texture_create = nullptr;
static bool g_rw_symbols_checked = false;

// Stage 1: inspect the Android game's native file-stream API before installing
// any hook. The symbol names are known from the Android port, but availability
// and ABI must be confirmed on this exact v2.00 ARMv7 build first.
static bool probe_android_stream_symbols() {
    if (aml == nullptr) {
        modloader_log("STREAM PROBE | AML interface unavailable");
        return false;
    }
    if (g_gtasa_handle == nullptr) {
        g_gtasa_handle = dlopen("libGTASA.so", RTLD_NOW);
    }
    if (g_gtasa_handle == nullptr) {
        modloader_log("STREAM PROBE | libGTASA.so handle unavailable");
        return false;
    }

    // Signatures verified against the Android NvF* symbol list:
    // NvFOpen(char const*, char const*, bool, bool)
    // NvFRead(void*, unsigned int, unsigned int, void*)
    const char* names[] = {
        "_Z7NvFOpenPKcS0_bb",
        "_Z7NvFSizePv",
        "_Z7NvFReadPvjjS_",
        "_Z8NvFClosePv"
    };
    bool open_found = false;
    for (const char* name : names) {
        const uintptr_t address = aml->GetSym(g_gtasa_handle, name);
        const bool found = address != 0;
        if (std::strcmp(name, "_Z7NvFOpenPKcS0_bb") == 0) {
            g_nv_fopen_address = address;
            open_found = found;
        }
        modloader_log(std::string("STREAM SYMBOL | ") + name +
                      (found ? " | FOUND" : " | MISSING"));
    }
    modloader_log(std::string("STREAM PROBE | NvFOpen hook target ") +
                  (open_found ? "FOUND; waiting for replacement index"
                              : "MISSING; runtime file replacement unavailable"));
    return open_found;
}

static bool resolve_rw_texture_symbols() {
    if (g_rw_symbols_checked) {
        return g_rw_raster_create && g_rw_raster_lock &&
               g_rw_raster_unlock && g_rw_texture_create;
    }
    g_rw_symbols_checked = true;
    g_gtasa_handle = dlopen("libGTASA.so", RTLD_NOW);
    if (g_gtasa_handle == nullptr || aml == nullptr) {
        LOGE("RW fallback unavailable: libGTASA handle or AML interface missing");
        modloader_log("RW API | unavailable: libGTASA handle or AML interface missing");
        return false;
    }
    g_rw_raster_create = reinterpret_cast<RwRasterCreateFn>(
        aml->GetSym(g_gtasa_handle, "_Z14RwRasterCreateiiii"));
    g_rw_raster_lock = reinterpret_cast<RwRasterLockFn>(
        aml->GetSym(g_gtasa_handle, "_Z12RwRasterLockP8RwRasterhi"));
    g_rw_raster_unlock = reinterpret_cast<RwRasterUnlockFn>(
        aml->GetSym(g_gtasa_handle, "_Z14RwRasterUnlockP8RwRaster"));
    g_rw_raster_destroy = reinterpret_cast<RwRasterDestroyFn>(
        aml->GetSym(g_gtasa_handle, "_Z15RwRasterDestroyP8RwRaster"));
    g_rw_texture_create = reinterpret_cast<RwTextureCreateFn>(
        aml->GetSym(g_gtasa_handle, "_Z15RwTextureCreateP8RwRaster"));
    const bool ready = g_rw_raster_create && g_rw_raster_lock &&
                       g_rw_raster_unlock && g_rw_texture_create;
    modloader_log(std::string("RW API | symbols ") + (ready ? "READY" : "INCOMPLETE") +
        " | rasterCreate=" + (g_rw_raster_create ? "1" : "0") +
        " rasterLock=" + (g_rw_raster_lock ? "1" : "0") +
        " rasterUnlock=" + (g_rw_raster_unlock ? "1" : "0") +
        " textureCreate=" + (g_rw_texture_create ? "1" : "0"));
    return ready;
}

// Build a RenderWare texture from stb_image's decoded RGBA pixels. This avoids
// depending on SAUtils' RtPNGImageRead path, which can reject otherwise valid PNGs.
static void* create_rw_texture_from_stb(const std::string& filename,
                                        int expected_width, int expected_height) {
    if (!resolve_rw_texture_symbols()) return nullptr;
    int width = 0, height = 0, channels = 0;
    stbi_uc* pixels = stbi_load(filename.c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        const char* reason = stbi_failure_reason();
        modloader_log("STB FALLBACK FAILED | decode: " + filename + " | " +
                      (reason ? reason : "unknown"));
        return nullptr;
    }
    if (width != expected_width || height != expected_height ||
        width <= 0 || height <= 0 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 4194304ULL) {
        modloader_log("STB FALLBACK FAILED | dimensions changed: " + filename);
        stbi_image_free(pixels);
        return nullptr;
    }

    // stb_image returns RGBA8. Keep that byte order for the RenderWare
    // 8888 raster upload: the previous forced R/B swap was an unverified
    // assumption and can visibly distort colors on this GLES game build.
    const size_t byte_count = static_cast<size_t>(width) * height * 4U;

    // rwRASTERTYPETEXTURE (4) | rwRASTERFORMAT8888 (0x0500).
    void* raster = g_rw_raster_create(width, height, 0, 0x0504);
    if (raster == nullptr) {
        modloader_log("STB FALLBACK FAILED | RwRasterCreate: " + filename);
        stbi_image_free(pixels);
        return nullptr;
    }
    unsigned char* destination = g_rw_raster_lock(raster, 0, 1); // rwRASTERLOCKWRITE
    if (destination == nullptr) {
        modloader_log("STB FALLBACK FAILED | RwRasterLock: " + filename);
        if (g_rw_raster_destroy) g_rw_raster_destroy(raster);
        stbi_image_free(pixels);
        return nullptr;
    }
    std::memcpy(destination, pixels, byte_count);
    g_rw_raster_unlock(raster);
    stbi_image_free(pixels);

    void* texture = g_rw_texture_create(raster);
    if (texture == nullptr) {
        modloader_log("STB FALLBACK FAILED | RwTextureCreate: " + filename);
        if (g_rw_raster_destroy) g_rw_raster_destroy(raster);
        return nullptr;
    }
    return texture;
}

static void modloader_log(const std::string& message) {
    std::lock_guard<std::mutex> lock(g_modloader_log_mutex);
    if (!g_modloader_log.is_open()) return;
    g_modloader_log << message << '\n';
    g_modloader_log.flush();
}

static void open_modloader_log(const std::string& root) {
    std::lock_guard<std::mutex> lock(g_modloader_log_mutex);
    const std::string path = root + "/modloader.log";
    g_modloader_log.close();
    g_modloader_log.open(path, std::ios::out | std::ios::trunc);
    if (g_modloader_log.good()) {
        g_modloader_log << "DrezzXYZLoader runtime replacement log\n"
                        << "Loader directory: " << root << "\n"
                        << "Format: STATUS | source file -> game texture target\n"
                        << "------------------------------------------------------------\n";
        g_modloader_log.flush();
        LOGI("ModLoader mapping log: %s", path.c_str());
    } else {
        LOGE("Cannot create ModLoader mapping log: %s", path.c_str());
    }
}

static std::string trim(const std::string& input) {
    const auto first = input.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = input.find_last_not_of(" \t\r\n");
    return input.substr(first, last - first + 1);
}

static std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

static std::string normalize_relative(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    while (!value.empty() && value.front() == '/') value.erase(value.begin());
    while (!value.empty() && value.back() == '/') value.pop_back();
    return lower(trim(value));
}

static bool parse_enabled(const std::string& value) {
    const std::string v = lower(trim(value));
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

static bool is_directory(const std::string& path) {
    struct stat st {};
    return lstat(path.c_str(), &st) == 0 &&
           !S_ISLNK(st.st_mode) && S_ISDIR(st.st_mode);
}

// Create every missing directory in the requested path (mkdir -p behavior).
static bool ensure_directory_tree(const std::string& path) {
    if (path.empty()) return false;
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i != path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (part.empty()) continue;
        if (mkdir(part.c_str(), 0775) != 0 && errno != EEXIST) {
            LOGE("Cannot create directory %s (errno=%d)", part.c_str(), errno);
            return false;
        }
        if (!is_directory(part)) {
            LOGE("Path component is not a directory: %s", part.c_str());
            return false;
        }
    }
    return true;
}

static std::string fixed_loader_directory(std::string path,
                                          const std::string& fallback) {
    path = trim(path);
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    if (path.empty()) return fallback;
    const size_t slash = path.find_last_of('/');
    const std::string leaf = slash == std::string::npos ? path : path.substr(slash + 1);
    if (leaf != "XYZLoader") path += "/XYZLoader";
    return path;
}

enum class AssetKind {
    Model, TextureDictionary, TextureImage, Collision, Animation,
    Data, Ide, Ipl, Config, ImageArchive, VehicleRecording, Text, Effects,
    AndroidAudio, NativePlugin, Other
};

static AssetKind classify_asset(const std::string& name) {
    const std::string normalized_path = normalize_relative(name);
    if (normalized_path == "audio" ||
        normalized_path.rfind("audio/", 0) == 0 ||
        normalized_path.find("/audio/") != std::string::npos) {
        return AssetKind::AndroidAudio;
    }
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return AssetKind::Other;
    const std::string ext = lower(name.substr(dot));
    if (ext == ".dff") return AssetKind::Model;
    if (ext == ".txd") return AssetKind::TextureDictionary;
    if (ext == ".png") return AssetKind::TextureImage;
    if (ext == ".col") return AssetKind::Collision;
    if (ext == ".ifp") return AssetKind::Animation;
    if (ext == ".dat") return AssetKind::Data;
    if (ext == ".ide") return AssetKind::Ide;
    if (ext == ".ipl") return AssetKind::Ipl;
    if (ext == ".cfg") return AssetKind::Config;
    if (ext == ".img") return AssetKind::ImageArchive;
    if (ext == ".rrr") return AssetKind::VehicleRecording;
    if (ext == ".gxt" || ext == ".fxt") return AssetKind::Text;
    if (ext == ".fxp") return AssetKind::Effects;
    if (ext == ".so") return AssetKind::NativePlugin;
    return AssetKind::Other;
}

static bool supported_asset(const std::string& name) {
    return classify_asset(name) != AssetKind::Other;
}

static const char* asset_kind_name(AssetKind kind) {
    switch (kind) {
        case AssetKind::Model: return "DFF";
        case AssetKind::TextureDictionary: return "TXD";
        case AssetKind::TextureImage: return "PNG";
        case AssetKind::Collision: return "COL";
        case AssetKind::Animation: return "IFP";
        case AssetKind::Data: return "DAT";
        case AssetKind::Ide: return "IDE";
        case AssetKind::Ipl: return "IPL";
        case AssetKind::Config: return "CFG";
        case AssetKind::ImageArchive: return "IMG";
        case AssetKind::VehicleRecording: return "RRR";
        case AssetKind::Text: return "GXT/FXT";
        case AssetKind::Effects: return "FXP";
        case AssetKind::AndroidAudio: return "ANDROID_AUDIO";
        case AssetKind::NativePlugin: return "ANDROID_SO";
        default: return "OTHER";
    }
}

static Config read_loader_config(const std::string& config_path) {
    Config cfg;
    std::ifstream in(config_path);
    if (!in.good()) {
        LOGI("DrezzXYZLoader.ini not found; using default loader directory");
        return cfg;
    }

    std::string section;
    std::string line;
    bool first_line = true;
    while (std::getline(in, line)) {
        if (first_line && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        first_line = false;
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;

        if (line.front() == '[') {
            const auto close = line.find(']');
            if (close == std::string::npos) {
                section.clear();
                continue;
            }
            section = lower(trim(line.substr(1, close - 1)));
            continue;
        }

        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = lower(trim(line.substr(0, eq)));
        const std::string value = trim(line.substr(eq + 1));
        if ((section == "xyzloader" && key == "loaderdirectory") ||
            ((section.empty() || section == "xyzloader") && key == "moddirectory")) {
            if (!value.empty()) cfg.mod_directory = value;
        }
    }
    return cfg;
}

// Read only one switch per top-level mod folder. Legacy nested sections are
// collapsed to their top-level mod name during the one-time migration.
// Parse folder switches and per-file switches. Example:
// [Car/carpack] = 1
// -mobil sport.dff = 0
static ModConfig read_mod_config(const std::string& config_path) {
    ModConfig cfg;
    std::ifstream in(config_path);
    if (!in.good()) return cfg;

    std::string section;
    std::string line;
    bool first_line = true;
    while (std::getline(in, line)) {
        if (first_line && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) line.erase(0, 3);
        first_line = false;
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[') {
            const auto close = line.find(']');
            if (close == std::string::npos) { section.clear(); continue; }
            const std::string raw_section = lower(trim(line.substr(1, close - 1)));
            section = raw_section == "without folder"
                ? "__without_folder__" : normalize_relative(raw_section);
            const std::string tail = trim(line.substr(close + 1));
            if (!section.empty() && !tail.empty() && tail.front() == '=') {
                if (section == "__without_folder__") {
                    cfg.root_files_enabled = parse_enabled(tail.substr(1));
                } else {
                    cfg.folders[section] = parse_enabled(tail.substr(1));
                }
            }
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos || section.empty()) continue;
        std::string key = trim(line.substr(0, eq));
        if (key.empty() || key.front() != '-') continue;
        key.erase(0, 1);
        const std::string file = section == "__without_folder__"
            ? normalize_relative(key)
            : normalize_relative(section + "/" + key);
        if (!file.empty()) cfg.files[file] = parse_enabled(line.substr(eq + 1));
    }
    return cfg;
}

static bool asset_enabled(const ModConfig& cfg, const std::string& relative_file) {
    const std::string relative = normalize_relative(relative_file);
    const auto file = cfg.files.find(relative);
    if (file != cfg.files.end()) return file->second;
    if (relative.find('/') == std::string::npos) return cfg.root_files_enabled;

    // The most specific matching folder switch takes precedence.
    size_t best_length = 0;
    bool enabled = true;
    for (const auto& entry : cfg.folders) {
        const std::string& folder = entry.first;
        if (relative == folder ||
            (relative.size() > folder.size() &&
             relative.compare(0, folder.size(), folder) == 0 &&
             relative[folder.size()] == '/')) {
            if (folder.size() >= best_length) {
                best_length = folder.size();
                enabled = entry.second;
            }
        }
    }
    return enabled;
}

// Keep loader-wide settings in configs/DrezzXYZLoader.ini. Per-mod switches
// are written to <XYZLoader>/modloader.ini; mod folders live directly in <XYZLoader>.
static bool write_loader_config(const std::string& config_path,
                                const Config& config) {
    const std::string temporary = config_path + ".tmp";
    std::ofstream out(temporary, std::ios::trunc);
    if (!out.good()) {
        LOGE("Cannot write loader config: %s", temporary.c_str());
        return false;
    }
    out << "; Author: Drezz\n"
        << "; Credit: ChatGPT Codex, GitHub\n\n"
        << "[XYZLoader]\n"
        << "LoaderDirectory = " << config.mod_directory << "\n";
    out.close();
    if (!out.good()) {
        std::remove(temporary.c_str());
        LOGE("Failed while writing loader config");
        return false;
    }
    if (std::rename(temporary.c_str(), config_path.c_str()) != 0) {
        std::remove(temporary.c_str());
        LOGE("Could not replace loader config; preserving existing file");
        return false;
    }
    return true;
}

// Index every suffix of each enabled mod path. A mod folder such as
// "carpack/models/generic/car.dff" can therefore replace the game's
// "models/generic/car.dff" without requiring the mod's folder name to match.
static void build_stream_replacement_index(const std::vector<Candidate>& enabled) {
    g_stream_replacements.clear();
    for (const auto& item : enabled) {
        // Native plugins are loaded by the platform linker, not NvFOpen.
        // Keep them in the catalog but never redirect a game-library open.
        if (classify_asset(item.relative) == AssetKind::NativePlugin) continue;
        const std::string relative = normalize_relative(item.relative);
        if (relative.empty()) continue;
        size_t start = 0;
        while (start < relative.size()) {
            const std::string suffix = relative.substr(start);
            g_stream_replacements[suffix].push_back(item.absolute);
            const size_t slash = relative.find('/', start);
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
    }
    for (auto& entry : g_stream_replacements) {
        std::sort(entry.second.begin(), entry.second.end());
        if (entry.second.size() > 1) {
            modloader_log("STREAM CONFLICT | " + entry.first + " | " +
                          std::to_string(entry.second.size()) +
                          " candidates; first sorted candidate selected");
        }
    }
    modloader_log("STREAM INDEX | " + std::to_string(g_stream_replacements.size()) +
                  " virtual path suffix(es) from enabled mod files");
}

static std::string normalize_game_request(const char* requested) {
    if (requested == nullptr) return {};
    std::string path(requested);
    std::replace(path.begin(), path.end(), '\\', '/');
    path = lower(trim(path));
    while (path.compare(0, 2, "./") == 0) path.erase(0, 2);
    while (!path.empty() && path.front() == '/') path.erase(path.begin());

    const std::string game_root = lower(g_game_directory);
    if (!game_root.empty() && path.compare(0, game_root.size(), game_root) == 0) {
        path.erase(0, game_root.size());
        while (!path.empty() && path.front() == '/') path.erase(path.begin());
    }
    if (path.compare(0, 6, "files/") == 0) path.erase(0, 6);
    return path;
}

static const std::string* find_stream_replacement(const char* requested) {
    const std::string path = normalize_game_request(requested);
    if (path.empty()) return nullptr;

    // Try the longest suffix first. This is O(path depth * log(index size))
    // rather than scanning every installed mod for each game file open.
    size_t start = 0;
    while (start < path.size()) {
        const auto found = g_stream_replacements.find(path.substr(start));
        if (found != g_stream_replacements.end() && !found->second.empty()) {
            return &found->second.front();
        }
        const size_t slash = path.find('/', start);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return nullptr;
}

static void* hook_nv_fopen(const char* filename, const char* mode,
                           bool from_apk, bool unknown_flag) {
    if (g_original_nv_fopen == nullptr) return nullptr;
    // Never redirect writes, append operations, or read/write handles.
    const bool read_only_mode = mode != nullptr && mode[0] == 'r' &&
                                std::strchr(mode, '+') == nullptr;
    if (filename != nullptr && g_stream_hook_installed && read_only_mode) {
        const std::string requested(filename);
        const std::string normalized_request = normalize_game_request(filename);
        const size_t request_dot = normalized_request.find_last_of('.');
        const std::string request_ext = request_dot == std::string::npos
            ? std::string() : normalized_request.substr(request_dot);
        // This first runtime activation is deliberately limited to model and
        // texture-dictionary streams; other asset classes remain catalogued
        // but are not redirected until their own compatibility is verified.
        if (request_ext != ".dff" && request_ext != ".txd") {
            return g_original_nv_fopen(filename, mode, from_apk, unknown_flag);
        }
        const std::string mods_root = lower(g_mods_directory);
        if (lower(requested).compare(0, mods_root.size(), mods_root) != 0) {
            const std::string* replacement = find_stream_replacement(filename);
            if (replacement != nullptr) {
                void* handle = g_original_nv_fopen(
                    replacement->c_str(), mode, from_apk, unknown_flag);
                if (handle != nullptr) {
                    ++g_stream_open_hits;
                    if (g_stream_open_hits <= 200) {
                        modloader_log("STREAM REPLACED | " + requested +
                                      " -> " + *replacement);
                    }
                    return handle;
                }
                modloader_log("STREAM FALLBACK | replacement open failed: " +
                              *replacement + " | original: " + requested);
            }
        }
    }
    return g_original_nv_fopen(filename, mode, from_apk, unknown_flag);
}

static bool install_android_stream_hook() {
    if (g_stream_hook_installed) return true;

    // Do not patch the game's file-open function when there are no enabled
    // mod files to replace. This keeps a clean/empty loader install from
    // changing the game's file-stream path unnecessarily.
    if (g_stream_replacements.empty()) {
        modloader_log("STREAM HOOK | skipped: no enabled mod files in stream index");
        return false;
    }

    if (!g_supported_game_build || aml == nullptr ||
        g_gtasa_handle == nullptr || g_nv_fopen_address == 0) {
        modloader_log("STREAM HOOK | not installed: unsupported build or NvFOpen symbol missing");
        return false;
    }
    const bool installed = aml->Hook(
        reinterpret_cast<void*>(g_nv_fopen_address),
        reinterpret_cast<void*>(&hook_nv_fopen),
        reinterpret_cast<void**>(&g_original_nv_fopen));
    if (!installed || g_original_nv_fopen == nullptr) {
        modloader_log("STREAM HOOK | AML Hook failed for NvFOpen");
        return false;
    }
    g_stream_hook_installed = true;
    modloader_log("STREAM HOOK | NvFOpen installed; generic file replacement active");
    return true;
}

static void scan_dir(const std::string& root, const std::string& path,
                     const std::string& relative, std::vector<Candidate>& assets,
                     std::set<std::string>& addons, std::set<std::string>& folders,
                     unsigned depth = 0) {
    if (depth > 32) {
        LOGW("Maximum directory depth reached: %s", path.c_str());
        return;
    }
    DIR* dir = opendir(path.c_str());
    if (!dir) {
        LOGW("Cannot open directory: %s", path.c_str());
        return;
    }

    bool has_mod_ini = false;
    dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        const std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        const std::string full = path + "/" + name;
        const std::string rel = relative.empty() ? name : relative + "/" + name;

        // Use lstat-based checks instead of trusting dirent::d_type:
        // some Android filesystems report DT_UNKNOWN, and symlinks must not
        // escape the selected mod directory or create recursive loops.
        struct stat entry_stat {};
        if (lstat(full.c_str(), &entry_stat) != 0 || S_ISLNK(entry_stat.st_mode)) {
            LOGW("Skipping inaccessible entry or symlink: %s", full.c_str());
            continue;
        }
        if (S_ISDIR(entry_stat.st_mode)) {
            // Ignore the obsolete nested directory from earlier builds.
            // Current mod folders must be direct children of XYZLoader.
            if (relative.empty() && lower(name) == "modloader") {
                LOGW("LEGACY DIRECTORY IGNORED: %s", full.c_str());
                continue;
            }
            folders.insert(rel);
            scan_dir(root, full, rel, assets, addons, folders, depth + 1);
            continue;
        }
        if (!S_ISREG(entry_stat.st_mode)) continue;
        if (relative.empty() &&
            (lower(name) == "modloader.ini" || lower(name) == "modloader.log" ||
             lower(name) == "modloader.ini.tmp")) {
            continue;
        }
        if (lower(name) == "mod.ini") {
            has_mod_ini = true;
            continue;
        }
        if (lower(name).size() > 4 &&
            lower(name).substr(lower(name).size() - 4) == ".dll") {
            LOGW("WINDOWS DLL SKIPPED (not loadable on Android): %s", full.c_str());
            continue;
        }
        // ModLoader-style streaming is path based: keep extensionless Android
        // audio assets and other game files too. Windows DLLs remain excluded.
        assets.push_back({full, rel});
    }
    closedir(dir);

    if (has_mod_ini) {
        addons.insert(relative.empty() ? std::string(".") : relative);
    }
}


// GTA IMG v2 stores a VER2 header followed by 32-byte directory records.
// IMG v1 stores the same records in a companion .dir file.
static bool index_img_file(const std::string& img_path,
                           std::map<std::string, std::vector<std::string>>& index,
                           size_t& indexed_entries) {
    std::ifstream in(img_path, std::ios::binary);
    if (!in.good()) return false;
    char magic[4] = {};
    in.read(magic, 4);
    if (in.gcount() != 4) return false;

    uint32_t count = 0;
    std::streamoff records_offset = 0;
    if (std::string(magic, 4) == "VER2") {
        in.read(reinterpret_cast<char*>(&count), sizeof(count));
        if (!in.good() || count > 2000000U) return false;
        records_offset = 8;
    } else {
        // IMG v1: use the companion directory file instead of parsing IMG data.
        std::string dir_path = img_path;
        const size_t dot = dir_path.find_last_of('.');
        if (dot == std::string::npos) return false;
        dir_path.replace(dot, std::string::npos, ".dir");
        in.close();
        in.open(dir_path, std::ios::binary);
        if (!in.good()) return false;
        in.seekg(0, std::ios::end);
        const std::streamoff length = in.tellg();
        if (length <= 0 || (length % 32) != 0) return false;
        count = static_cast<uint32_t>(length / 32);
        if (count > 2000000U) return false;
        records_offset = 0;
    }

    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    if (length < records_offset ||
        static_cast<uint64_t>(count) * 32ULL >
            static_cast<uint64_t>(length - records_offset)) return false;
    in.seekg(records_offset, std::ios::beg);

    for (uint32_t i = 0; i < count; ++i) {
        unsigned char record[32] = {};
        in.read(reinterpret_cast<char*>(record), sizeof(record));
        if (!in.good()) return false;
        char raw_name[25] = {};
        std::memcpy(raw_name, record + 8, 24);
        std::string name(raw_name);
        const size_t nul = name.find('\0');
        if (nul != std::string::npos) name.resize(nul);
        name = lower(trim(name));
        if (name.empty()) continue;
        const size_t slash = name.find_last_of("/\\");
        if (slash != std::string::npos) name = name.substr(slash + 1);
        index[name].push_back(img_path);
        ++indexed_entries;
    }
    LOGI("IMG indexed: %s (%u entries)", img_path.c_str(), count);
    return true;
}

static void scan_img_archives(const std::string& path,
                              std::map<std::string, std::vector<std::string>>& index,
                              std::set<std::string>& archives,
                              size_t& indexed_entries, unsigned depth = 0) {
    if (depth > 32) return;
    DIR* dir = opendir(path.c_str());
    if (!dir) return;
    dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        const std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        const std::string full = path + "/" + name;
        struct stat st {};
        if (lstat(full.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_img_archives(full, index, archives, indexed_entries, depth + 1);
        } else if (S_ISREG(st.st_mode) && lower(name).size() > 4 &&
                   lower(name).substr(lower(name).size() - 4) == ".img") {
            if (index_img_file(full, index, indexed_entries)) archives.insert(full);
            else LOGW("IMG archive could not be indexed (unsupported/corrupt or no .dir): %s",
                      full.c_str());
        }
    }
    closedir(dir);
}

// Validate the PNG container and required image chunks without decoding pixels.
static bool validate_png(const Candidate& asset, std::string& reason) {
    std::ifstream in(asset.absolute, std::ios::binary);
    if (!in.good()) { reason = "cannot-open"; return false; }

    unsigned char signature[8] = {};
    in.read(reinterpret_cast<char*>(signature), sizeof(signature));
    const unsigned char expected[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (in.gcount() != sizeof(signature) ||
        std::memcmp(signature, expected, sizeof(expected)) != 0) {
        reason = "invalid-png-signature";
        return false;
    }

    bool seen_ihdr = false;
    bool seen_idat = false;
    bool seen_iend = false;
    uint32_t width = 0, height = 0;
    while (in && !seen_iend) {
        unsigned char chunk_header[8] = {};
        in.read(reinterpret_cast<char*>(chunk_header), sizeof(chunk_header));
        if (in.gcount() != sizeof(chunk_header)) {
            reason = "truncated-chunk-header";
            return false;
        }
        const uint32_t length =
            (static_cast<uint32_t>(chunk_header[0]) << 24) |
            (static_cast<uint32_t>(chunk_header[1]) << 16) |
            (static_cast<uint32_t>(chunk_header[2]) << 8) |
            static_cast<uint32_t>(chunk_header[3]);
        const std::string type(reinterpret_cast<char*>(chunk_header + 4), 4);

        if (!seen_ihdr) {
            if (type != "IHDR" || length != 13) {
                reason = "missing-or-invalid-ihdr";
                return false;
            }
            unsigned char ihdr[13] = {};
            in.read(reinterpret_cast<char*>(ihdr), sizeof(ihdr));
            if (in.gcount() != sizeof(ihdr)) {
                reason = "truncated-ihdr";
                return false;
            }
            width = (static_cast<uint32_t>(ihdr[0]) << 24) |
                    (static_cast<uint32_t>(ihdr[1]) << 16) |
                    (static_cast<uint32_t>(ihdr[2]) << 8) | ihdr[3];
            height = (static_cast<uint32_t>(ihdr[4]) << 24) |
                     (static_cast<uint32_t>(ihdr[5]) << 16) |
                     (static_cast<uint32_t>(ihdr[6]) << 8) | ihdr[7];
            const unsigned char depth = ihdr[8];
            const unsigned char color = ihdr[9];
            const bool valid_depth =
                (color == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
                (color == 2 && (depth == 8 || depth == 16)) ||
                (color == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                (color == 4 && (depth == 8 || depth == 16)) ||
                (color == 6 && (depth == 8 || depth == 16));
            if (width == 0 || height == 0 || !valid_depth ||
                ihdr[10] != 0 || ihdr[11] != 0 || ihdr[12] > 1) {
                reason = "invalid-ihdr-fields";
                return false;
            }
            seen_ihdr = true;
            in.seekg(4, std::ios::cur); // Skip IHDR CRC.
            if (!in.good()) { reason = "truncated-ihdr-crc"; return false; }
            continue;
        }

        if (type == "IHDR") {
            reason = "duplicate-ihdr";
            return false;
        }
        if (type == "IDAT") seen_idat = true;
        if (type == "IEND") {
            if (length != 0 || !seen_idat) {
                reason = "invalid-iend-or-missing-idat";
                return false;
            }
            in.seekg(4, std::ios::cur); // Skip IEND CRC.
            if (!in.good()) { reason = "truncated-iend-crc"; return false; }
            seen_iend = true;
            break;
        }

        in.seekg(static_cast<std::streamoff>(length) + 4, std::ios::cur); // Data + CRC.
        if (!in.good()) {
            reason = "truncated-chunk-data";
            return false;
        }
    }
    if (!seen_ihdr || !seen_idat || !seen_iend) {
        reason = "incomplete-png";
        return false;
    }
    return true;
}

// Decode a validated PNG to 8-bit RGBA to verify pixel data before registering it.
// SAUtils performs the final RenderWare image/raster conversion on first texture lookup.
static bool decode_png_rgba(const Candidate& asset, int& width, int& height,
                            int& source_channels, std::vector<unsigned char>& rgba,
                            std::string& reason) {
    rgba.clear();
    width = height = source_channels = 0;
    if (!stbi_info(asset.absolute.c_str(), &width, &height, &source_channels)) {
        const char* why = stbi_failure_reason();
        reason = why != nullptr ? why : "png-info-failed";
        return false;
    }
    if (width <= 0 || height <= 0 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 4194304ULL) {
        reason = "png-dimensions-over-limit";
        return false;
    }
    int decoded_width = 0, decoded_height = 0, decoded_channels = 0;
    stbi_uc* pixels = stbi_load(asset.absolute.c_str(), &decoded_width,
                                &decoded_height, &decoded_channels, 4);
    if (pixels == nullptr) {
        const char* why = stbi_failure_reason();
        reason = why != nullptr ? why : "png-decode-failed";
        return false;
    }
    const bool dimensions_match =
        decoded_width == width && decoded_height == height;
    const size_t pixel_bytes = static_cast<size_t>(decoded_width) *
                               static_cast<size_t>(decoded_height) * 4U;
    if (!dimensions_match || pixel_bytes > kMaxDecodedPngBytes) {
        stbi_image_free(pixels);
        reason = dimensions_match ? "png-cache-entry-over-limit" : "png-dimension-mismatch";
        return false;
    }
    try {
        rgba.assign(pixels, pixels + pixel_bytes);
    } catch (const std::bad_alloc&) {
        stbi_image_free(pixels);
        reason = "png-rgba-allocation-failed";
        return false;
    }
    stbi_image_free(pixels);
    width = decoded_width;
    height = decoded_height;
    source_channels = decoded_channels;
    return true;
}

// XYZLoader texture layout: <mod>/<dictionary>.txd/<optional-subfolders>/<texture>.png.
// The TXD directory supplies the dictionary name; the PNG basename supplies the texture name.
static bool resolve_png_target(const Candidate& asset,
                               std::string& dictionary,
                               std::string& texture) {
    const std::string rel = normalize_relative(asset.relative);
    const size_t file_slash = rel.find_last_of('/');
    if (file_slash == std::string::npos) return false;
    const std::string filename = rel.substr(file_slash + 1);
    const size_t file_dot = filename.find_last_of('.');
    if (file_dot == std::string::npos || lower(filename.substr(file_dot)) != ".png") return false;
    texture = filename.substr(0, file_dot);

    // TXD-named folders are accepted as an optional namespace, but PNG
    // replacement is ultimately keyed by texture basename because SAUtils'
    // lookup callback exposes only the texture name (not its TXD).
    std::string parent = rel.substr(0, file_slash);
    while (!parent.empty()) {
        const size_t slash = parent.find_last_of('/');
        const std::string leaf = parent.substr(slash == std::string::npos ? 0 : slash + 1);
        if (leaf.size() > 4 && lower(leaf.substr(leaf.size() - 4)) == ".txd") {
            dictionary = leaf.substr(0, leaf.size() - 4);
            break;
        }
        if (slash == std::string::npos) break;
        parent.resize(slash);
    }
    // Also accept ordinary ModLoader-style paths such as <mod>/textures/foo.png.
    return !texture.empty();
}
static bool has_matching_texture(const Candidate& dff,
                                 const std::vector<Candidate>& mods,
                                 const std::map<std::string, std::vector<std::string>>& img_index) {
    const size_t slash = dff.relative.find_last_of('/');
    const std::string base = lower(dff.relative.substr(
        slash == std::string::npos ? 0 : slash + 1));
    const size_t dot = base.find_last_of('.');
    const std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
    for (const auto& item : mods) {
        const std::string rel = lower(item.relative);
        const size_t item_slash = rel.find_last_of('/');
        const std::string item_name = rel.substr(
            item_slash == std::string::npos ? 0 : item_slash + 1);
        const size_t item_dot = item_name.find_last_of('.');
        if (item_dot != std::string::npos &&
            item_name.substr(0, item_dot) == stem &&
            item_name.substr(item_dot) == ".txd") return true;
    }
    return img_index.find(stem + ".txd") != img_index.end();
}

static bool write_dynamic_mod_config(const std::string& config_path,
                                      const std::set<std::string>& folders,
                                      const std::vector<Candidate>& assets,
                                      const ModConfig& previous) {
    std::set<std::string> all_folders;
    for (const auto& folder : folders) {
        const std::string rel = normalize_relative(folder);
        if (!rel.empty()) all_folders.insert(rel);
    }
    for (const auto& asset : assets) {
        const std::string rel = normalize_relative(asset.relative);
        const size_t slash = rel.find_last_of('/');
        if (slash != std::string::npos) {
            std::string parent = rel.substr(0, slash);
            while (!parent.empty()) {
                all_folders.insert(parent);
                const size_t up = parent.find_last_of('/');
                if (up == std::string::npos) break;
                parent.resize(up);
            }
        }
    }

    const std::string temporary = config_path + ".tmp";
    std::ofstream out(temporary, std::ios::trunc);
    if (!out.good()) {
        LOGE("Cannot write mod switch list: %s", temporary.c_str());
        return false;
    }
    out << "; Author: Drezz\n"
        << "; Credit: ChatGPT Codex, GitHub\n\n"
        << "[WITHOUT FOLDER] = " << (previous.root_files_enabled ? "1" : "0") << "\n";
    for (const auto& asset : assets) {
        const std::string rel = normalize_relative(asset.relative);
        if (rel.find('/') != std::string::npos) continue;
        const auto old_file = previous.files.find(rel);
        const bool file_enabled = old_file == previous.files.end()
            ? true : old_file->second;
        out << "-" << asset.relative << " = " << (file_enabled ? "1" : "0") << "\n";
    }
    out << "\n";

    for (const auto& folder : all_folders) {
        const auto old_folder = previous.folders.find(folder);
        bool folder_enabled = true;
        if (old_folder != previous.folders.end()) {
            folder_enabled = old_folder->second;
        } else {
            // A newly discovered subfolder inherits the nearest configured parent.
            size_t parent_length = 0;
            for (const auto& parent : previous.folders) {
                if (folder.size() > parent.first.size() &&
                    folder.compare(0, parent.first.size(), parent.first) == 0 &&
                    folder[parent.first.size()] == '/' &&
                    parent.first.size() >= parent_length) {
                    parent_length = parent.first.size();
                    folder_enabled = parent.second;
                }
            }
        }
        out << "[" << folder << "] = " << (folder_enabled ? "1" : "0") << "\n";
        for (const auto& asset : assets) {
            const std::string rel = normalize_relative(asset.relative);
            const size_t slash = rel.find_last_of('/');
            if (slash == std::string::npos || rel.substr(0, slash) != folder) continue;
            const std::string basename = asset.relative.substr(asset.relative.find_last_of('/') + 1);
            const auto old_file = previous.files.find(rel);
            const bool file_enabled = old_file == previous.files.end()
                ? true : old_file->second;
            out << "-" << basename << " = " << (file_enabled ? "1" : "0") << "\n";
        }
        out << "\n";
    }

    out.close();
    if (!out.good()) {
        std::remove(temporary.c_str());
        LOGE("Failed while writing mod switch list");
        return false;
    }
    if (std::rename(temporary.c_str(), config_path.c_str()) != 0) {
        LOGE("Could not replace mod switch list; keeping previous config");
        std::remove(temporary.c_str());
        return false;
    }
    LOGI("Mod switch list refreshed: %s", config_path.c_str());
    return true;
}
// Build a global texture-name lookup only for names that resolve to one TXD target.
// The SAUtils callback provides the texture name, not the source dictionary, so
// duplicate basenames across dictionaries must be excluded to prevent false swaps.
static void build_texture_name_lookup() {
    g_png_lookup_by_name.clear();
    g_png_ambiguous_names.clear();
    for (const auto& entry : g_png_texture_registry) {
        const std::string::size_type slash = entry.first.find_last_of('/');
        const std::string texture_name = slash == std::string::npos
            ? entry.first : entry.first.substr(slash + 1);
        if (texture_name.empty()) continue;
        // Registry keys are texture basenames. Duplicate basenames have already
        // been resolved deterministically during the sorted directory scan.
        g_png_lookup_by_name.emplace(texture_name, entry.first);
    }
}

// Detect the exact GTA SA Android executable before any version-specific RW hook is installed.
// SAUtils identifies v2.00 by the 32-bit marker at libGTASA.so + 0x202020.
// SAUtils exposes the supported RenderWare texture loader and texture lookup
// listener. This avoids hard-coded game offsets and private symbol-name guesses.
static void* texture_lookup_listener(const char* texture_name) {
    if (g_sa_utils == nullptr || texture_name == nullptr || *texture_name == '\0') {
        return nullptr;
    }
    ++g_texture_lookup_calls;
    const std::string name = lower(trim(texture_name));
    if (g_texture_lookup_calls <= 24) {
        LOGI("SAUtils texture lookup #%zu: '%s' -> '%s'",
             g_texture_lookup_calls, texture_name, name.c_str());
    }
    if (g_texture_lookup_calls <= 120) {
        modloader_log("LOOKUP | game requested texture:" + name);
    }
    if (g_png_ambiguous_names.find(name) != g_png_ambiguous_names.end()) {
        LOGW("PNG lookup skipped ambiguous texture name: %s", name.c_str());
        modloader_log("AMBIGUOUS | game requested texture:" + name + " | replacement skipped");
        return nullptr;
    }
    const auto lookup = g_png_lookup_by_name.find(name);
    if (lookup == g_png_lookup_by_name.end()) {
        if (g_texture_lookup_calls <= 120) modloader_log("NO MATCH | game texture:" + name);
        return nullptr;
    }
    const auto found = g_png_texture_registry.find(lookup->second);
    if (found == g_png_texture_registry.end()) {
        modloader_log("REGISTRY MISS | game texture:" + name);
        return nullptr;
    }

    PngTextureData& data = found->second;
    if (data.rw_texture == nullptr) {
        // Use the same stb decoder that validated the PNG during scanning, then
        // upload its RGBA pixels through the game's RenderWare raster functions.
        data.rw_texture = create_rw_texture_from_stb(
            data.source_path, data.width, data.height);
        if (data.rw_texture == nullptr && g_sa_utils != nullptr) {
            modloader_log("STB FALLBACK FAILED | trying SAUtils PNG loader: " + data.source_path);
            data.rw_texture = g_sa_utils->LoadRwTextureFromPNG(data.source_path.c_str());
        }
        if (data.rw_texture == nullptr) {
            LOGW("Could not create RenderWare texture: %s", data.source_path.c_str());
            modloader_log("FAILED | " + data.source_path + " -> texture:" + name +
                          " | both stb/RW fallback and SAUtils loader failed");
            return nullptr;
        }
        LOGI("PNG REPLACEMENT CREATED: %s (%dx%d)",
             texture_name, data.width, data.height);
        ++g_texture_lookup_hits;
        modloader_log("REPLACED | " + data.source_path + " -> game texture:" + name);
    }
    if (data.rw_texture != nullptr && g_texture_lookup_hits == 0) {
        ++g_texture_lookup_hits;
        modloader_log("REPLACED | " + data.source_path + " -> game texture:" + name);
    }
    return data.rw_texture;
}

static bool register_texture_lookup_listener() {
    if (g_texture_listener_registered) return true;
    if (g_sa_utils == nullptr) {
        LOGW("SAUtils interface not available; PNG runtime replacement is waiting for SAUtils");
        return false;
    }
    g_sa_utils->AddTextureLookupListener(texture_lookup_listener);
    g_texture_listener_registered = true;
    LOGI("PNG texture lookup listener registered through SAUtils");
    modloader_log("HOOK | SAUtils texture lookup listener registered");
    return true;
}

static void on_interface_added(const char* name, const void* ptr) {
    if (name == nullptr || ptr == nullptr) return;
    if (std::strcmp(name, "SAUtils") != 0) return;
    g_sa_utils = const_cast<ISAUtils*>(static_cast<const ISAUtils*>(ptr));
    LOGI("SAUtils interface received");
    // If SAUtils arrives after ON_MOD_LOAD, register now; otherwise ON_MOD_LOAD
    // registers it after the PNG registry and mapping log have been initialized.
    if (g_supported_game_build && g_scan_complete) register_texture_lookup_listener();
}

static bool is_gtasa_android_200() {
    if (aml == nullptr) {
        LOGE("AML interface unavailable; cannot verify game build");
        return false;
    }
    const uintptr_t game_base = aml->GetLib("libGTASA.so");
    if (game_base == 0) {
        LOGE("libGTASA.so is not loaded; cannot verify game build");
        return false;
    }
    uint32_t marker = 0;
    std::memcpy(&marker, reinterpret_cast<const void*>(game_base + 0x202020), sizeof(marker));
    if (marker == 0xE8BDB001U) {
        LOGI("Game build verified: GTA SA Android v2.00 (32-bit marker)");
        return true;
    }
    if (marker == 0x61766E49U) {
        LOGW("Detected GTA SA Android v2.10; XYZLoader runtime hooks are restricted to v2.00");
        return false;
    }
    LOGW("Unsupported or unrecognized libGTASA.so build marker: 0x%08X; version-specific hooks disabled", marker);
    return false;
}

static void run_scan() {
    // AML's root path is /Android/data/<package>/ (without /files).
    // Loader configuration, log, and mod folders all live directly at the XYZLoader root.
    const char* game_path = (aml != nullptr) ? aml->GetAndroidDataRootPath() : nullptr;
    if (game_path == nullptr || *game_path == '\0') {
        LOGE("AML did not provide the active game directory");
        return;
    }

    const std::string game_directory = game_path;
    g_game_directory = game_directory;
    const std::string default_root = "/storage/emulated/0/XYZLoader";
    const std::string loader_config_path =
        game_directory + "/configs/DrezzXYZLoader.ini";
    Config loader_cfg = read_loader_config(loader_config_path);

    const std::string selected_root =
        fixed_loader_directory(loader_cfg.mod_directory, default_root);
    if (!ensure_directory_tree(selected_root)) {
        LOGE("Cannot initialize selected XYZLoader directory: %s",
             selected_root.c_str());
        return;
    }

    const std::string config_path = selected_root + "/modloader.ini";
    ModConfig mod_cfg;
    std::ifstream current_mod_config(config_path);
    if (current_mod_config.good()) {
        current_mod_config.close();
        mod_cfg = read_mod_config(config_path);
    } else {
        // Import old mod switches once, but keep DrezzXYZLoader.ini in place.
        mod_cfg = read_mod_config(loader_config_path);
        LOGI("No modloader.ini found; importing legacy mod switches from DrezzXYZLoader.ini");
    }

    // Do not create a nested modloader/ directory. Scan mod folders directly
    // beside modloader.ini and modloader.log in the configured root.
    const std::string mods_directory = selected_root;
    g_mods_directory = mods_directory;

    open_modloader_log(selected_root);
    modloader_log("SCAN | beginning mod folder scan");
    modloader_log("LOADER CONFIG | " + loader_config_path);
    modloader_log("MOD SWITCH CONFIG | " + config_path);
    modloader_log("MOD DIRECTORY | " + mods_directory);

    std::vector<Candidate> discovered;
    std::set<std::string> addons;
    std::set<std::string> folders;
    scan_dir(selected_root, selected_root, "", discovered, addons, folders);
    std::sort(discovered.begin(), discovered.end(),
        [](const Candidate& a, const Candidate& b) {
            return lower(a.relative) < lower(b.relative);
        });
    modloader_log("SCAN RESULT | discovered files: " + std::to_string(discovered.size()));
    for (const auto& item : discovered) {
        struct stat scanned_stat {};
        const bool stat_ok = stat(item.absolute.c_str(), &scanned_stat) == 0;
        modloader_log("DISCOVERED | " + item.relative +
                      (stat_ok ? " | bytes=" + std::to_string(
                          static_cast<unsigned long long>(scanned_stat.st_size))
                               : " | STAT_FAILED"));
    }

    // Index every IMG archive under the active game files directory. This is
    // intentionally not limited to gta3.img; other IMG archives may contain TXDs.
    std::map<std::string, std::vector<std::string>> img_index;
    std::set<std::string> img_archives;
    size_t img_entries = 0;
    scan_img_archives(game_directory, img_index, img_archives, img_entries);

    const bool mod_config_saved =
        write_dynamic_mod_config(config_path, folders, discovered, mod_cfg);
    if (mod_config_saved) {
        mod_cfg = read_mod_config(config_path);
        const std::string loader_config_directory = game_directory + "/configs";
        if (ensure_directory_tree(loader_config_directory)) {
            if (!write_loader_config(loader_config_path, loader_cfg)) {
                LOGW("Loader config cleanup failed; keeping the previous file");
            } else {
                modloader_log("CONFIG | DrezzXYZLoader.ini retained with loader-only settings");
            }
        } else {
            LOGW("Cannot access configs directory; preserving existing DrezzXYZLoader.ini");
        }
    } else {
        LOGW("Mod switch list was not saved; keeping legacy loader config unchanged");
        modloader_log("CONFIG | migration not finalized because modloader.ini could not be saved");
    }

    std::vector<Candidate> enabled;
    std::vector<Candidate> disabled;
    size_t valid_png = 0;
    size_t decoded_png = 0;
    size_t decode_failed_png = 0;
    size_t invalid_png = 0;
    size_t mapped_png = 0;
    std::map<std::string, std::vector<std::string>> png_overrides;
    g_png_texture_registry.clear();
    g_png_lookup_by_name.clear();
    g_png_ambiguous_names.clear();
    for (const auto& item : discovered) {
        const std::string relative = normalize_relative(item.relative);
        const bool is_enabled = asset_enabled(mod_cfg, relative);
        const std::string ext = lower(item.relative.substr(
            item.relative.find_last_of('.') == std::string::npos
                ? item.relative.size() : item.relative.find_last_of('.')));
        if (ext == ".png") {
            std::string validation_reason;
            if (!validate_png(item, validation_reason)) {
                ++invalid_png;
                LOGW("PNG INVALID: %s (%s)", item.relative.c_str(),
                     validation_reason.c_str());
            } else {
                ++valid_png;
                int width = 0, height = 0, channels = 0;
                std::vector<unsigned char> rgba;
                std::string decode_reason;
                if (!decode_png_rgba(item, width, height, channels, rgba, decode_reason)) {
                    ++decode_failed_png;
                    LOGW("PNG DECODE FAILED: %s (%s)", item.relative.c_str(),
                         decode_reason.c_str());
                } else {
                    ++decoded_png;
                    LOGI("PNG DECODED: %s (%dx%d, source-channels=%d, output=RGBA8)",
                         item.relative.c_str(), width, height, channels);
                    std::string dictionary, texture;
                    if (resolve_png_target(item, dictionary, texture)) {
                        if (is_enabled) {
                            // The SAUtils callback only supplies a texture name.
                            // Use that same key for registration; requiring a TXD
                            // directory here silently ignored normal PNG mod layouts.
                            const std::string key = lower(texture);
                            png_overrides[key].push_back(item.relative);
                            ++mapped_png;
                            if (g_png_texture_registry.find(key) != g_png_texture_registry.end()) {
                                LOGW("PNG TEXTURE CONFLICT: %s; keeping first sorted candidate (%s)",
                                     key.c_str(), g_png_texture_registry[key].source_path.c_str());
                                modloader_log("CONFLICT | " + item.absolute + " -> texture:" + texture +
                                    " | selected: " + g_png_texture_registry[key].source_path);
                            } else {
                                PngTextureData texture_data;
                                texture_data.source_path = item.absolute;
                                texture_data.width = width;
                                texture_data.height = height;
                                g_png_texture_registry.emplace(key, std::move(texture_data));
                                LOGI("PNG replacement registered: texture=%s txd-hint=%s (%dx%d)",
                                     texture.c_str(), dictionary.c_str(), width, height);
                                modloader_log("REGISTERED | " + item.absolute +
                                    " -> texture:" + texture +
                                    (dictionary.empty() ? std::string() : " (TXD hint: " + dictionary + ")") +
                                    " [" + std::to_string(width) + "x" + std::to_string(height) + "]");
                            }
                            LOGI("PNG REPLACE MAP: texture=%s txd-hint=%s file=%s",
                                 texture.c_str(), dictionary.c_str(), item.relative.c_str());
                        } else {
                            LOGI("PNG DECODED BUT DISABLED: %s", item.relative.c_str());
                            modloader_log("DISABLED | " + item.absolute + " -> texture:" + texture);
                        }
                    } else {
                        LOGI("PNG DECODED (no TXD target folder): %s", item.relative.c_str());
                        modloader_log("UNMAPPED | " + item.absolute + " -> no texture target");
                    }
                }
            }
        }
        if (is_enabled) enabled.push_back(item);
        else disabled.push_back(item);
    }
    for (const auto& entry : png_overrides) {
        if (entry.second.size() > 1) {
            LOGW("PNG REPLACE CONFLICT: %s has %zu candidates; runtime selection is not enabled yet",
                 entry.first.c_str(), entry.second.size());
        }
    }
    std::sort(enabled.begin(), enabled.end(),
        [](const Candidate& a, const Candidate& b) {
            return lower(a.relative) < lower(b.relative);
        });
    build_stream_replacement_index(enabled);

    // Index mod-provided IMG archives as well as the game's own archives.
    // This is a discovery/indexing stage; runtime streaming replacement still
    // requires the version-specific Android file-open/stream hooks.
    size_t mod_img_archives = 0;
    size_t mod_img_entries = 0;
    for (const auto& item : enabled) {
        if (classify_asset(item.relative) != AssetKind::ImageArchive) continue;
        if (index_img_file(item.absolute, img_index, mod_img_entries)) {
            ++mod_img_archives;
        } else {
            LOGW("MOD IMG NOT INDEXED: %s (unsupported/corrupt archive)", item.relative.c_str());
        }
    }

    std::map<AssetKind, size_t> asset_type_counts;
    std::map<std::string, std::vector<std::string>> virtual_path_candidates;
    for (const auto& item : enabled) {
        const AssetKind kind = classify_asset(item.relative);
        ++asset_type_counts[kind];
        virtual_path_candidates[normalize_relative(item.relative)].push_back(item.absolute);
    }

    std::map<std::string, std::vector<std::string>> conflicts;
    size_t addon_texture_candidates = 0;
    for (const auto& item : enabled) {
        const std::string ext = lower(item.relative.substr(
            item.relative.find_last_of('.') == std::string::npos
                ? item.relative.size()
                : item.relative.find_last_of('.')));
        if (ext == ".dff" && !has_matching_texture(item, enabled, img_index)) {
            ++addon_texture_candidates;
            LOGW("ADDON CANDIDATE: %s (matching TXD not found in mod files or indexed IMG archives)",
                 item.relative.c_str());
        }
    }
    for (const auto& item : enabled) {
        const auto slash = item.relative.find_last_of('/');
        const std::string basename = lower(slash == std::string::npos
            ? item.relative : item.relative.substr(slash + 1));
        conflicts[basename].push_back(item.relative);
    }

    LOGI("Game directory: %s", game_directory.c_str());
    LOGI("Config: %s", config_path.c_str());
    LOGI("Loader directory: %s", selected_root.c_str());
    LOGI("Scan complete: %zu discovered, %zu enabled, %zu disabled, %zu addon folder(s)",
         discovered.size(), enabled.size(), disabled.size(), addons.size());
    LOGI("IMG scan: %zu game archive(s), %zu mod archive(s), %zu indexed entry/entries, %zu DFF addon candidate(s)",
         img_archives.size(), mod_img_archives, img_entries + mod_img_entries,
         addon_texture_candidates);
    for (const auto& type : asset_type_counts) {
        LOGI("ASSET CATALOG: %s=%zu", asset_kind_name(type.first), type.second);
    }
    for (const auto& entry : virtual_path_candidates) {
        if (entry.second.size() > 1) {
            LOGW("ASSET PATH CONFLICT: %s has %zu mod candidates; deterministic sorted order applies",
                 entry.first.c_str(), entry.second.size());
        }
    }
    LOGI("PNG scan: %zu structurally valid, %zu decoded RGBA8, %zu decode failure(s), %zu invalid container(s), %zu TXD/texture mapping candidate(s)",
         valid_png, decoded_png, decode_failed_png, invalid_png, mapped_png);
    build_texture_name_lookup();
    LOGI("PNG runtime replacements: %zu texture(s), %zu unique lookup name(s), %zu ambiguous name(s)",
         g_png_texture_registry.size(), g_png_lookup_by_name.size(),
         g_png_ambiguous_names.size());
    for (const auto& addon : addons) LOGI("ADDON: %s (mod.ini found)", addon.c_str());
    for (const auto& item : enabled) LOGI("ENABLED: %s", item.absolute.c_str());
    for (const auto& item : disabled) LOGI("DISABLED: %s", item.absolute.c_str());
    for (const auto& entry : conflicts) {
        if (entry.second.size() > 1) {
            LOGW("CONFLICT: %s appears in %zu folders; sorted path order is recorded",
                 entry.first.c_str(), entry.second.size());
            for (const auto& path : entry.second) LOGW("  CANDIDATE: %s", path.c_str());
        }
    }
    LOGI("PNG replacement registry prepared for SAUtils; only unique texture names are eligible.");
    modloader_log("SUMMARY | registered PNG texture targets: " +
        std::to_string(g_png_texture_registry.size()));
    modloader_log("SUMMARY | scan complete; runtime replacement outcomes will be appended below.");
    modloader_log("STATE | SAUtils interface: " + std::string(g_sa_utils ? "AVAILABLE" : "WAITING"));
    modloader_log("STATE | game build: " + std::string(g_supported_game_build ? "SUPPORTED" : "UNSUPPORTED"));
    g_scan_complete = true;
}
} // namespace xyz

ON_MOD_LOAD() {
    LOGI("Drezz XYZLoader AML plugin loaded");
    xyz::g_supported_game_build = xyz::is_gtasa_android_200();
    if (xyz::g_supported_game_build) xyz::probe_android_stream_symbols();
    xyz::run_scan();
    // Activate model/texture streaming only when enabled DFF/TXD candidates
    // were indexed. Other file types continue through the original NvFOpen.
    if (xyz::g_supported_game_build) {
        xyz::install_android_stream_hook();
    } else {
        xyz::modloader_log("STREAM HOOK | skipped: unsupported game build");
    }

    // SAUtils is a hard dependency, so its interface should already be
    // registered before this mod's OnModLoad callback. Resolve it directly;
    // ON_NEW_INTERFACE remains as a fallback for unusual load orders.
    if (xyz::g_supported_game_build) {
        xyz::g_sa_utils = static_cast<ISAUtils*>(GetInterface("SAUtils"));
        if (xyz::g_sa_utils != nullptr) {
            LOGI("SAUtils interface resolved directly in ON_MOD_LOAD");
            xyz::modloader_log("STATE | SAUtils interface: AVAILABLE (GetInterface)");
            xyz::register_texture_lookup_listener();
        } else {
            LOGE("SAUtils hard dependency is loaded but GetInterface(\"SAUtils\") returned null");
            xyz::modloader_log("ERROR | GetInterface(SAUtils) returned NULL");
        }
    } else {
        LOGW("PNG runtime replacement disabled for unsupported game build");
    }
}

ON_NEW_INTERFACE() {
    xyz::on_interface_added(name, ptr);
}

BEGIN_DEPLIST()
    ADD_DEPENDENCY_VER(net.rusjj.gtasa.utils, 1.4.0.0)
END_DEPLIST()
