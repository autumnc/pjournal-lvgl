#pragma once

#include <cstdint>
#include <string>
#include <vector>

// 路径小工具。全都按字节处理,不做编码转换 —— 路径整条原样传给 syscall。
namespace dictapp {

std::string path_join(const std::string &a, const std::string &b);
std::string path_basename(const std::string &path);   // "a/b/c.epub" → "c.epub"
std::string path_dirname(const std::string &path);    // "a/b/c.epub" → "a/b"
std::string path_ext(const std::string &path);        // 小写,带点:".epub";没有则 ""
bool is_absolute(const std::string &path);
// 去掉 "." / ".." / 重复斜杠,拿来做路径比较。
std::string path_normalize(const std::string &path);

bool file_exists(const std::string &path);
bool dir_exists(const std::string &path);
// mkdir -p。已存在也算成功。
bool ensure_dir_path(const std::string &path);
// 删文件,本来就不存在不算失败。非空目录删不掉。
bool remove_file_if_exists(const std::string &path);

// 整读。读不出来给空串(文件不存在是最常见的一种,不当错误)。
std::string read_whole_file(const std::string &path);

// 原子写:先写 .tmp 再 rename,中途掉电不会留下半个文件。rename 前会把原文件
// 挪到 .bak,失败再挪回来。
bool safe_write_file(const std::string &path, const std::string &content);
// 上次 safe_write_file 被中断时留下的残局:有 .bak 没正文就搬回来,.tmp 一律清掉。
void repair_safe_write_file(const std::string &path);

// —— 每行一条记录的制表符小表 ——
//
// 最近在读、书签、划线笔记都用这个格式:一行一条,字段用 TAB 分开。字段本身是
// 用户可见的文本(书名、标签、笔记),里头混进 TAB 或换行会把记录切歪,所以写之前
// 一律先过 one_line() 换成空格。
std::string one_line(std::string s);
// 读一张表。文件不存在给空表(不是错误);字段少于两个的行当残行丢掉。
std::vector<std::vector<std::string>> read_tsv(const std::string &path);
// 每行一条地写回去。空表就是空文件。
void write_tsv(const std::string &path, const std::vector<std::string> &lines);
int tsv_int(const std::string &s, int fallback = 0);
int64_t tsv_i64(const std::string &s, int64_t fallback = 0);
// 把一段文本(一般是书的路径)哈希成一个十六进制文件名。用它而不是文件名:路径
// 里的斜杠、中文、超长文件名都不该影响它,而且两本同名不同目录的书要分得开。
std::string hashed_file_name(const std::string &text);

struct DirEntry {
    std::string name;
    std::string path;
    bool is_dir = false;
    int64_t size = 0;
    int64_t mtime = 0;  // epoch 秒
};

// 列目录内容,不含 "." / ".."。不含隐藏文件时 skip_dot 置 true。读不出来给空表。
std::vector<DirEntry> list_dir(const std::string &path, bool skip_dot = true);

// 递归建目录 + 递归删空目录(rmdir),用于缓存目录整理。
int64_t file_size(const std::string &path);
int64_t file_mtime(const std::string &path);

}  // namespace dictapp
