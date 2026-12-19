/*
 * Copyright (c) 2025-Present
 * All rights reserved.
 *
 * This code is licensed under the BSD 3-Clause License.
 * See the LICENSE file for details.
 */

#ifndef MDICT_BASE64_H
#define MDICT_BASE64_H

#include <vector>
#include <string>
#include <stdexcept>
#include <cstdint>
#include <cctype>
#include <cmath>

// —— 本地改动(非上游)————————————————————————————————————————————
// 上游这里 #include "turbobase64/turbob64.h",靠 deps/turbobase64 实现 base64。
// 那份是 **GPL-3**,而 mdict-cpp 本体是 BSD-3 —— 本工程不引入 GPL,所以删掉该依赖,
// 换成下面这份自带的标准 base64(公共领域算法)。函数签名与语义保持不变。
//
// base64 在 mdict 里只有一处真用得上:`Mdict::locate()` 的 MDICT_ENCODING_BASE64
// 分支。本工程取资源一律走 MDICT_ENCODING_HEX,所以这条分支是冷路径;换掉它不影响
// 任何热路径,也不会改变 HEX 分支与 lookup() 的行为。

constexpr char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::vector<uint8_t> hex_to_bytes(const std::string& hex_str);

inline std::vector<uint8_t> hex_to_binary(const std::string& hex_str) {
    std::vector<uint8_t> binary;
    binary.reserve(hex_str.size());

    for(char c : hex_str) {
        uint8_t value;
        if(c >= 'a' && c <= 'f') {
            value = c - 'a' + 10;
        } else if(c >= 'A' && c <= 'F') {
            value = c - 'A' + 10;
        } else if(c >= '0' && c <= '9') {
            value = c - '0';
        } else {
            throw std::runtime_error("Invalid hex character");
        }
        binary.push_back(value);
    }

    return binary;
}

inline void fix_padding(std::string &base64, size_t orig_size) {
    // Remove existing padding
    while (!base64.empty() && base64.back() == '=') {
        base64.pop_back();
    }

    // Calculate required padding based on original data size
    size_t mod = orig_size % 3;
    if (mod == 1) {
        base64.append(2, '=');
    } else if (mod == 2) {
        base64.append(1, '=');
    }
}


// 标准 base64(带 '=' 补齐)。上游 tb64enc 输出不带补齐;补齐才是规范写法,
// 也只有补齐的串才能被通用的 base64 解码器直接吃下。
inline std::string base64_encode_bytes(const uint8_t* data, size_t len) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    for (; i + 3 <= len; i += 3) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back(kAlphabet[(v >> 6) & 0x3F]);
        out.push_back(kAlphabet[v & 0x3F]);
    }
    const size_t rest = len - i;
    if (rest == 1) {
        const uint32_t v = uint32_t(data[i]) << 16;
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rest == 2) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8);
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back(kAlphabet[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

inline std::string base64_from_hex(const std::string& hex_str) {
    std::vector<uint8_t> bytes = hex_to_bytes(hex_str);
    return base64_encode_bytes(bytes.data(), bytes.size());
}


// Base64 encode binary data to string
inline std::string encode_base64(const std::vector<uint8_t>& data) {
    return base64_encode_bytes(data.data(), data.size());
}

// Base64 decode for string input
inline std::string decode_base64(const std::string& encoded_input) {
    static const auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;  // '=' 与任何空白都到这里,当作流结束
    };
    std::string output;
    output.reserve(encoded_input.size() / 4 * 3);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : encoded_input) {
        const int v = val(c);
        if (v < 0) continue;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(char((acc >> bits) & 0xFF));
        }
    }
    return output;
}


// Overload for vector<uint8_t> input
inline std::string decode_base64(const std::vector<uint8_t>& encoded_input) {
    // Convert vector to string
    std::string encoded_str(encoded_input.begin(), encoded_input.end());
    return decode_base64(encoded_str);
}

// Hex string to binary conversion
static std::vector<uint8_t> hex_to_bytes(const std::string& hex_str) {
    if (hex_str.length() % 2 != 0) {
        throw std::runtime_error("Invalid hex string: odd length");
    }

    std::vector<uint8_t> bytes;
    bytes.reserve(hex_str.size() / 2);

    for (size_t i = 0; i < hex_str.size(); i += 2) {
        auto char_to_nibble = [](char c) -> uint8_t {
            c = static_cast<char>(std::toupper(c));
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            throw std::runtime_error("Invalid hex character");
        };

        uint8_t high = char_to_nibble(hex_str[i]);
        uint8_t low = char_to_nibble(hex_str[i+1]);
        bytes.push_back((high << 4) | low);
    }

    return bytes;
}

// Binary to hex string conversion (for verification)
inline std::string bytes_to_hex(const std::vector<uint8_t>& bytes) {
    static const char* hex_chars = "0123456789ABCDEF";
    std::string hex_str;
    hex_str.reserve(bytes.size() * 2);
    
    for (uint8_t byte : bytes) {
        hex_str.push_back(hex_chars[byte >> 4]);
        hex_str.push_back(hex_chars[byte & 0x0F]);
    }
    
    return hex_str;
}

#endif // MDICT_BASE64_H
