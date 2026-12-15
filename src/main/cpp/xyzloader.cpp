#include <jni.h>
#include <android/log.h>
#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <fstream>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

#define TAG "DrezzXYZLoader"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

namespace xyz {
struct Config {
    bool auto_scan = true;
    bool recursive_scan = true;
    std::string mod_directory = "/storage/emulated/0/XYZLoader";
};

static std::string trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static bool is_directory(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool supported_asset(const std::string& name) {
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const auto ext = lower(name.substr(dot));
    // Initial v1 asset discovery. Actual game-side replacement is a separate integration layer.
    return ext == ".dff" || ext == ".txd" || ext == ".col" ||
           ext == ".ifp" || ext == ".dat" || ext == ".ide" ||
           ext == ".ipl" || ext == ".cfg" || ext == ".ini";
}

static Config read_config(const std::string& root) {
    Config cfg;
    std::ifstream in(root + "/DrezzXYZLoader.ini");
    if (!in.good()) {
        LOGW("DrezzXYZLoader.ini not found; using defaults");
        return cfg;
    }
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto key = lower(trim(line.substr(0, eq)));
        const auto value = trim(line.substr(eq + 1));
        if (key == "autoscan") cfg.auto_scan = value == "1" || lower(value) == "true";
        else if (key == "recursivescan") cfg.recursive_scan = value == "1" || lower(value) == "true";
        else if (key == "moddirectory" && !value.empty()) cfg.mod_directory = value;
    }
    return cfg;
}

static void scan_dir(const std::string& path, bool recursive,
                     std::vector<std::string>& assets, unsigned depth = 0) {
    if (depth > 24) {
        LOGW("Maximum directory depth reached: %s", path.c_str());
        return;
    }
    DIR* dir = opendir(path.c_str());
    if (!dir) {
        LOGW("Cannot open directory: %s", path.c_str());
        return;
    }
    dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        const std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        const std::string full = path + "/" + name;
        if (ent->d_type == DT_DIR || (ent->d_type == DT_UNKNOWN && is_directory(full))) {
            if (recursive) scan_dir(full, true, assets, depth + 1);
            continue;
        }
        if (supported_asset(name)) assets.push_back(full);
    }
    closedir(dir);
}

static void run_scan() {
    const std::string default_root = "/storage/emulated/0/XYZLoader";
    Config cfg = read_config(default_root);
    if (!cfg.auto_scan) {
        LOGI("AutoScan disabled");
        return;
    }
    if (!is_directory(cfg.mod_directory)) {
        LOGE("Mod directory does not exist: %s", cfg.mod_directory.c_str());
        return;
    }
    std::vector<std::string> assets;
    scan_dir(cfg.mod_directory, cfg.recursive_scan, assets);
    std::sort(assets.begin(), assets.end());
    LOGI("Scan complete: %zu candidate asset(s)", assets.size());
    for (const auto& asset : assets) LOGI("DISCOVERED: %s", asset.c_str());
    LOGW("Discovery only: game asset injection/replacement is not implemented in this foundation build.");
}
} // namespace xyz

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*, void*) {
    LOGI("Drezz XYZLoader native library initialized");
    xyz::run_scan();
    return JNI_VERSION_1_6;
}
