#include "update_check.h"

#include "json_parser.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t stat_size(const std::string &path) {
    struct stat st {};
    if(stat(path.c_str(), &st) != 0) return -1;
    return (int64_t)st.st_size;
}

bool remove_if_exists(const std::string &path) {
    return unlink(path.c_str()) == 0 || errno == ENOENT;
}

// 重定向会先写 302 的头、再写最终响应的头;按顺序扫一遍,最后一个
// Content-Length 才是真正文件的大小。
int64_t parse_content_length(const std::string &headers_path) {
    FILE *f = fopen(headers_path.c_str(), "rb");
    if(!f) return 0;
    std::string all;
    char buf[4096];
    size_t n = 0;
    while((n = fread(buf, 1, sizeof(buf), f)) > 0) all.append(buf, n);
    fclose(f);

    int64_t last = 0;
    size_t pos = 0;
    while(pos < all.size()) {
        size_t end = all.find('\n', pos);
        if(end == std::string::npos) end = all.size();
        std::string line = all.substr(pos, end - pos);
        pos = end + 1;
        if(!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if(colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        for(char &c : key) c = (char)tolower((unsigned char)c);
        if(key != "content-length") continue;
        const int64_t v = strtoll(line.c_str() + colon + 1, nullptr, 10);
        if(v > 0) last = v;
    }
    return last;
}

std::string trim_space(const std::string &s) {
    size_t b = 0, e = s.size();
    while(b < e && std::isspace((unsigned char)s[b])) ++b;
    while(e > b && std::isspace((unsigned char)s[e - 1])) --e;
    return s.substr(b, e - b);
}

bool looks_like_elf(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if(!f) return false;
    unsigned char magic[4] = {};
    const size_t n = fread(magic, 1, sizeof(magic), f);
    fclose(f);
    return n == 4 && magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' &&
           magic[3] == 'F';
}

int parse_version_part(const std::string &s, size_t &pos) {
    while(pos < s.size() && (s[pos] == '.' || s[pos] == '-' || s[pos] == '_' ||
                             s[pos] == ' ' || s[pos] == '\t'))
        ++pos;
    int value = 0;
    bool any = false;
    while(pos < s.size() && std::isdigit((unsigned char)s[pos])) {
        any = true;
        if(value < 1000000) value = value * 10 + (s[pos] - '0');
        ++pos;
    }
    return any ? value : -1;
}

}  // namespace

int compare_versions(const std::string &a, const std::string &b) {
    size_t pa = 0, pb = 0;
    if(!a.empty() && (a[0] == 'v' || a[0] == 'V')) pa = 1;
    if(!b.empty() && (b[0] == 'v' || b[0] == 'V')) pb = 1;
    for(;;) {
        const int va = parse_version_part(a, pa);
        const int vb = parse_version_part(b, pb);
        if(va < 0 && vb < 0) return 0;
        const int na = va < 0 ? 0 : va;
        const int nb = vb < 0 ? 0 : vb;
        if(na != nb) return na < nb ? -1 : 1;
        if(va < 0) return -1;
        if(vb < 0) return 1;
    }
}

bool parse_release_asset(const std::string &json, const std::string &asset_prefix,
                         std::string &remote_version, std::string &download_url,
                         std::string &error) {
    JsonValue root = JsonValue::parse(json);
    if(!root.isObject()) {
        error = "发布信息解析失败";
        return false;
    }
    const JsonValue &assets = root["assets"];
    if(!assets.isArray() || assets.size() == 0) {
        error = "发布中没有资产";
        return false;
    }
    for(size_t i = 0; i < assets.size(); ++i) {
        const JsonValue &asset = assets[i];
        const std::string name = asset["name"].asString();
        if(name.size() <= asset_prefix.size() ||
           name.compare(0, asset_prefix.size(), asset_prefix) != 0)
            continue;
        std::string rest = name.substr(asset_prefix.size());
        const size_t dash = rest.find('-');
        if(dash != std::string::npos) rest = rest.substr(0, dash);
        const std::string url = asset["browser_download_url"].asString();
        if(rest.empty() || url.empty()) continue;
        remote_version = rest;
        download_url = url;
        return true;
    }
    error = "发布资产中没有找到对应文件";
    return false;
}

bool download_to_file(const std::string &url, const std::string &dest_path,
                      std::atomic<int64_t> &downloaded, std::atomic<int64_t> &total,
                      std::string &error) {
    const std::string headers_path = dest_path + ".headers";
    const std::string status_path = dest_path + ".status";
    const std::string errlog_path = dest_path + ".err";
    remove_if_exists(dest_path);
    remove_if_exists(headers_path);
    remove_if_exists(status_path);
    remove_if_exists(errlog_path);
    downloaded.store(0);
    total.store(0);

    int out_fd = open(status_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    int err_fd = open(errlog_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if(out_fd < 0 || err_fd < 0) {
        error = "无法创建下载临时文件";
        if(out_fd >= 0) close(out_fd);
        if(err_fd >= 0) close(err_fd);
        remove_if_exists(headers_path);
        remove_if_exists(status_path);
        remove_if_exists(errlog_path);
        return false;
    }

    std::vector<std::string> args = {
        "curl", "-f", "-L", "-sS", "--connect-timeout", "10", "--max-time", "900",
        "-D", headers_path, "-o", dest_path, "-w", "%{http_code}", url,
    };
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for(std::string &a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, out_fd, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&fa, err_fd, STDERR_FILENO);
    posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addclose(&fa, out_fd);
    posix_spawn_file_actions_addclose(&fa, err_fd);

    pid_t pid = -1;
    const int spawn_rc = posix_spawnp(&pid, "curl", &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(out_fd);
    close(err_fd);
    if(spawn_rc != 0) {
        error = spawn_rc == ENOENT ? "找不到 curl 命令"
                                   : std::string("启动 curl 失败: ") + strerror(spawn_rc);
        remove_if_exists(headers_path);
        remove_if_exists(status_path);
        remove_if_exists(errlog_path);
        return false;
    }

    int status = 0;
    bool exited = false;
    bool timed_out = false;
    const int64_t deadline = now_ms() + 15 * 60 * 1000;
    while(true) {
        const pid_t r = waitpid(pid, &status, WNOHANG);
        if(r == pid) {
            exited = true;
            break;
        }
        if(r < 0) break;
        const int64_t sz = stat_size(dest_path);
        if(sz >= 0) downloaded.store(sz);
        const int64_t cl = parse_content_length(headers_path);
        if(cl > 0) total.store(cl);
        if(now_ms() > deadline) {
            timed_out = true;
            break;
        }
        usleep(100000);
    }
    if(!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    const int64_t final_size = stat_size(dest_path);
    if(final_size >= 0) downloaded.store(final_size);
    const int64_t final_total = parse_content_length(headers_path);
    if(final_total > 0) total.store(final_total);

    std::string status_text, err_text;
    {
        FILE *f = fopen(status_path.c_str(), "rb");
        if(f) {
            char buf[512];
            size_t n = 0;
            while((n = fread(buf, 1, sizeof(buf), f)) > 0) status_text.append(buf, n);
            fclose(f);
        }
    }
    {
        FILE *f = fopen(errlog_path.c_str(), "rb");
        if(f) {
            char buf[1024];
            size_t n = 0;
            while((n = fread(buf, 1, sizeof(buf), f)) > 0) err_text.append(buf, n);
            fclose(f);
        }
    }
    remove_if_exists(headers_path);
    remove_if_exists(status_path);
    remove_if_exists(errlog_path);

    if(timed_out) {
        error = "下载超时";
        remove_if_exists(dest_path);
        return false;
    }
    if(!exited) {
        error = "下载进程异常退出";
        remove_if_exists(dest_path);
        return false;
    }
    if(!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        const std::string detail = trim_space(err_text);
        error = detail.empty() ? "下载失败" : detail;
        remove_if_exists(dest_path);
        return false;
    }
    const std::string code = trim_space(status_text);
    if(!code.empty() && code != "200" && code != "206") {
        error = "下载失败 HTTP " + code;
        remove_if_exists(dest_path);
        return false;
    }
    if(final_size <= 0) {
        error = "下载文件为空";
        remove_if_exists(dest_path);
        return false;
    }
    if(!looks_like_elf(dest_path)) {
        error = "下载的文件不是有效程序";
        remove_if_exists(dest_path);
        return false;
    }
    return true;
}

bool replace_executable(const std::string &target, const std::string &downloaded_path,
                        std::string &error) {
    if(chmod(downloaded_path.c_str(), 0755) != 0) {
        error = std::string("设置可执行权限失败: ") + strerror(errno);
        return false;
    }
    const std::string backup = target + ".old";
    const bool had_target = stat_size(target) >= 0;
    if(had_target) {
        remove_if_exists(backup);
        if(rename(target.c_str(), backup.c_str()) != 0) {
            error = std::string("备份旧程序失败: ") + strerror(errno);
            return false;
        }
    }
    if(rename(downloaded_path.c_str(), target.c_str()) != 0) {
        error = std::string("替换程序失败: ") + strerror(errno);
        if(had_target) rename(backup.c_str(), target.c_str());
        return false;
    }
    return true;
}
