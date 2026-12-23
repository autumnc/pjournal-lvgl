#pragma once

#include <atomic>
#include <cstdint>
#include <string>

// 版本号按点分段做数值比较(1.5.10 > 1.5.3)。返回 -1 / 0 / 1。
int compare_versions(const std::string &a, const std::string &b);

// 从 GitHub release 的 JSON 里找名字以 asset_prefix 开头的资产
// (例如 pjournal-lvgl-1.5.3-armv7),取出其中的版本号和下载地址。
bool parse_release_asset(const std::string &json, const std::string &asset_prefix,
                         std::string &remote_version, std::string &download_url,
                         std::string &error);

// 用 curl 下载 url 到 dest_path。downloaded/total 供调用方轮询进度;
// total 依赖响应头里的 Content-Length,拿不到时保持 0。
// 下载完成后校验非空且是 ELF 可执行文件,失败会清掉临时文件。
bool download_to_file(const std::string &url, const std::string &dest_path,
                      std::atomic<int64_t> &downloaded, std::atomic<int64_t> &total,
                      std::string &error);

// 把下载好的文件原子替换到 target(先备份成 target.old),并设可执行权限。
bool replace_executable(const std::string &target, const std::string &downloaded_path,
                        std::string &error);
