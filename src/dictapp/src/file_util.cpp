#include "file_util.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace dictapp {

std::string path_join(const std::string &a, const std::string &b) {
    if(a.empty()) return b;
    if(b.empty()) return a;
    if(b[0] == '/') return b;
    if(a.back() == '/') return a + b;
    return a + "/" + b;
}

std::string path_basename(const std::string &path) {
    const size_t slash = path.rfind('/');
    if(slash == std::string::npos) return path;
    return path.substr(slash + 1);
}

std::string path_dirname(const std::string &path) {
    const size_t slash = path.rfind('/');
    if(slash == std::string::npos) return ".";
    if(slash == 0) return "/";
    return path.substr(0, slash);
}

std::string path_ext(const std::string &path) {
    const std::string name = path_basename(path);
    const size_t dot = name.rfind('.');
    if(dot == std::string::npos || dot == 0) return "";
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return (char)tolower(c); });
    return ext;
}

bool is_absolute(const std::string &path) { return !path.empty() && path[0] == '/'; }

std::string path_normalize(const std::string &path) {
    std::vector<std::string> parts;
    const bool absolute = is_absolute(path);
    size_t pos = 0;
    while(pos <= path.size()) {
        const size_t slash = path.find('/', pos);
        const std::string part =
            path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if(part == "..") {
            if(!parts.empty() && parts.back() != "..") parts.pop_back();
            else if(!absolute) parts.push_back("..");
        } else if(!part.empty() && part != ".") {
            parts.push_back(part);
        }
        if(slash == std::string::npos) break;
        pos = slash + 1;
    }
    std::string out = absolute ? "/" : "";
    for(size_t i = 0; i < parts.size(); ++i) {
        if(i) out += '/';
        out += parts[i];
    }
    if(out.empty()) out = absolute ? "/" : ".";
    return out;
}

bool file_exists(const std::string &path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

bool dir_exists(const std::string &path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool ensure_dir_path(const std::string &path) {
    if(path.empty()) return false;
    std::string cur;
    size_t pos = 0;
    if(path[0] == '/') {
        cur = "/";
        pos = 1;
    }
    while(pos <= path.size()) {
        const size_t slash = path.find('/', pos);
        const std::string part =
            path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if(!part.empty()) {
            if(!cur.empty() && cur.back() != '/') cur += '/';
            cur += part;
            if(mkdir(cur.c_str(), 0777) != 0 && errno != EEXIST) return false;
        }
        if(slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

bool remove_file_if_exists(const std::string &path) {
    if(remove(path.c_str()) == 0) return true;
    return errno == ENOENT;
}

void repair_safe_write_file(const std::string &path) {
    const std::string tmp = path + ".tmp";
    const std::string bak = path + ".bak";
    if(!file_exists(path) && file_exists(bak)) rename(bak.c_str(), path.c_str());
    if(file_exists(tmp)) remove(tmp.c_str());
}

std::string read_whole_file(const std::string &path) {
    repair_safe_write_file(path);
    FILE *f = fopen(path.c_str(), "rb");
    if(!f) return "";
    std::string out;
    char buf[4096];
    size_t n = 0;
    while((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

static bool flush_close(FILE *f) {
    bool ok = fflush(f) == 0;
    if(fclose(f) != 0) ok = false;
    return ok;
}

std::string one_line(std::string s) {
    for(char &c : s)
        if(c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

std::vector<std::vector<std::string>> read_tsv(const std::string &path) {
    std::vector<std::vector<std::string>> rows;
    const std::string text = read_whole_file(path);
    size_t start = 0;
    while(start < text.size()) {
        size_t end = text.find('\n', start);
        if(end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        while(!line.empty() && line.back() == '\r') line.pop_back();
        if(!line.empty()) {
            std::vector<std::string> fields;
            size_t field = 0;
            for(;;) {
                const size_t tab = line.find('\t', field);
                if(tab == std::string::npos) {
                    fields.push_back(line.substr(field));
                    break;
                }
                fields.push_back(line.substr(field, tab - field));
                field = tab + 1;
            }
            if(fields.size() >= 2) rows.push_back(std::move(fields));
        }
        start = end + 1;
    }
    return rows;
}

void write_tsv(const std::string &path, const std::vector<std::string> &lines) {
    std::string text;
    for(const std::string &line : lines) {
        text += line;
        text += '\n';
    }
    safe_write_file(path, text);
}

int tsv_int(const std::string &s, int fallback) {
    if(s.empty()) return fallback;
    return (int)strtol(s.c_str(), nullptr, 10);
}

int64_t tsv_i64(const std::string &s, int64_t fallback) {
    if(s.empty()) return fallback;
    return (int64_t)strtoll(s.c_str(), nullptr, 10);
}

std::string hashed_file_name(const std::string &text) {
    uint64_t h = 1469598103934665603ULL;  // FNV-1a 64
    for(unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[32];
    snprintf(name, sizeof(name), "%016llx", (unsigned long long)h);
    return name;
}

bool safe_write_file(const std::string &path, const std::string &content) {
    const size_t slash = path.rfind('/');
    if(slash != std::string::npos && slash > 0 && !ensure_dir_path(path.substr(0, slash)))
        return false;

    const std::string tmp = path + ".tmp";
    const std::string bak = path + ".bak";
    repair_safe_write_file(path);
    remove(tmp.c_str());

    FILE *f = fopen(tmp.c_str(), "wb");
    if(!f) return false;
    // 不能写成 `if(!wrote || !flush_close(f))`:短路求值会让 fwrite 失败时跳过
    // flush_close,fclose 永远不执行 —— 每失败一次就漏一个 fd。
    const bool wrote = fwrite(content.data(), 1, content.size(), f) == content.size();
    const bool flushed = flush_close(f);
    if(!wrote || !flushed) {
        remove(tmp.c_str());
        return false;
    }

    const bool had_original = file_exists(path);
    remove(bak.c_str());
    if(had_original && rename(path.c_str(), bak.c_str()) != 0) {
        remove(tmp.c_str());
        return false;
    }
    if(rename(tmp.c_str(), path.c_str()) != 0) {
        if(had_original) rename(bak.c_str(), path.c_str());
        remove(tmp.c_str());
        return false;
    }
    if(had_original) remove(bak.c_str());
    return true;
}

std::vector<DirEntry> list_dir(const std::string &path, bool skip_dot) {
    std::vector<DirEntry> out;
    DIR *d = opendir(path.c_str());
    if(!d) return out;
    while(dirent *e = readdir(d)) {
        const std::string name = e->d_name;
        if(name.empty() || name == "." || name == "..") continue;
        if(skip_dot && name[0] == '.') continue;
        DirEntry ent;
        ent.name = name;
        ent.path = path_join(path, name);
        struct stat st {};
        if(stat(ent.path.c_str(), &st) == 0) {
            ent.is_dir = S_ISDIR(st.st_mode);
            ent.size = (int64_t)st.st_size;
            ent.mtime = (int64_t)st.st_mtime;
        }
        out.push_back(ent);
    }
    closedir(d);
    return out;
}

int64_t file_size(const std::string &path) {
    struct stat st {};
    if(stat(path.c_str(), &st) != 0) return 0;
    return (int64_t)st.st_size;
}

int64_t file_mtime(const std::string &path) {
    struct stat st {};
    if(stat(path.c_str(), &st) != 0) return 0;
    return (int64_t)st.st_mtime;
}

}  // namespace dictapp
