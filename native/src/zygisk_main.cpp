// Modul Zygisk: aktif hanya untuk paket di games.conf. Config dibaca dari folder modul
// SEBELUM proses di-specialize (setelah itu SELinux melarang akses /data/adb).
#include <jni.h>
#include <fcntl.h>
#include <unistd.h>
#include <string>
#include <sstream>
#include <android/log.h>
#include "zygisk.hpp"
#include "common.h"

FgConfig g_cfg;

static std::string read_file(int dirfd, const char* name) {
    int fd = openat(dirfd, name, O_RDONLY);
    if (fd < 0) return "";
    std::string out;
    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) out.append(buf, (size_t)n);
    close(fd);
    return out;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static bool load_config(int dirfd, const std::string& pkg) {
    std::string profile;
    {
        std::istringstream in(read_file(dirfd, "games.conf"));
        std::string line;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            if (trim(line.substr(0, eq)) == pkg) { profile = trim(line.substr(eq + 1)); break; }
        }
    }
    if (profile.empty()) return false;

    FgConfig c;
    c.pkg = pkg;
    c.profile = profile;
    {
        std::istringstream in(read_file(dirfd, "config.txt"));
        std::string line;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
            int iv = atoi(v.c_str());
            if (k == "enabled") c.enabled = iv != 0;
            else if (k == "mult") c.mult = iv;
            else if (k == "quality") c.quality = iv;
            else if (k == "refresh") c.refresh = iv;
        }
    }
    if (!c.enabled) return false;
    if (profile == "ringan") { c.quality = 0; if (c.mult > 2) c.mult = 2; }
    else if (profile == "seimbang") { c.quality = 1; }
    else if (profile == "kualitas") { c.quality = 2; }
    if (c.mult < 2) c.mult = 2;
    if (c.mult > 8) c.mult = 8;
    if (c.quality < 0) c.quality = 0;
    if (c.quality > 2) c.quality = 2;
    if (c.refresh < 30 || c.refresh > 240) c.refresh = 60;
    g_cfg = c;
    return true;
}

class FrameGenModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api* api, JNIEnv* env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
        const char* name = env_->GetStringUTFChars(args->nice_name, nullptr);
        std::string pkg = name ? name : "";
        if (name) env_->ReleaseStringUTFChars(args->nice_name, name);
        int dirfd = api_->getModuleDir();
        target_ = load_config(dirfd, pkg);
        if (!target_) api_->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
        if (target_) fg_start_hooking();
    }

private:
    zygisk::Api* api_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool target_ = false;
};

REGISTER_ZYGISK_MODULE(FrameGenModule)
