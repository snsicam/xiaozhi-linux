// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2008-2023 100askTeam : Dongshan WEI <weidongshan@100ask.net> 
 * Discourse:  https://forums.100ask.net
 */
 
/*  Copyright (C) 2008-2023 深圳百问网科技有限公司
 *  All rights reserved
 *
 * 免责声明: 百问网编写的文档, 仅供学员学习使用, 可以转发或引用(请保留作者信息),禁止用于商业用途！
 * 免责声明: 百问网编写的程序, 用于商业用途请遵循GPL许可, 百问网不承担任何后果！
 * 
 * 本程序遵循GPL V3协议, 请遵循协议
 * 百问网学习平台   : https://www.100ask.net
 * 百问网交流社区   : https://forums.100ask.net
 * 百问网官方B站    : https://space.bilibili.com/275908810
 * 本程序所用开发板 : Linux开发板
 * 百问网官方淘宝   : https://100ask.taobao.com
 * 联系我们(E-mail) : weidongshan@100ask.net
 *
 *          版权所有，盗版必究。
 *  
 * 修改历史     版本号           作者        修改内容
 *-----------------------------------------------------
 * 2025.03.20      v01         百问科技      创建文件
 *-----------------------------------------------------
 */
#include <iostream>
#include <fstream>
#include <vector>
#include <algorithm>
#include <dirent.h>
#include <random>
#include <sstream>
#include <iomanip>
#include <cstdint>
#include <cstdio>
#include <string>

// Include nlohmann/json library
#include "json.hpp"

using json = nlohmann::json;

/**
 * 获取无线网卡的 MAC 地址
 *
 * 该函数遍历 /sys/class/net/ 目录下的所有网络接口，
 * 查找名称以 "wlan" 或 "wlp" 开头的无线网卡接口，
 * 并读取其对应的 address 文件以获取 MAC 地址。
 * 如果未找到无线网卡接口，则读取第一个可用的网卡接口。
 *
 * @return 无线网卡的 MAC 地址，如果未找到则返回空字符串
 */
std::string get_wireless_mac_address() {
    DIR *dir;
    struct dirent *entry;
    std::string mac_address;
    std::string first_mac_address;

    // 打开 /sys/class/net/ 目录
    dir = opendir("/sys/class/net/");
    if (dir == nullptr) {
        std::cerr << "Failed to open /sys/class/net/ directory" << std::endl;
        return "";
    }

    // 遍历目录中的所有条目
    while ((entry = readdir(dir)) != nullptr) {
        std::string interface_name = entry->d_name;

        // 跳过 lo 和 . / ..
        if (interface_name == "lo" || interface_name == "." || interface_name == "..")
            continue;

        // 检查接口名称是否以 wlan 或 wlp 开头（优先无线网卡）
        if (interface_name.find("wlan") == 0 || interface_name.find("wlp") == 0) {
            std::string address_path = "/sys/class/net/" + interface_name + "/address";

            // 打开 address 文件
            std::ifstream address_file(address_path);
            if (address_file.is_open()) {
                std::getline(address_file, mac_address);
                address_file.close();
                // 跳过全 0（某些平台无线接口注册了但还没拿到真实 MAC）
                if (mac_address != "00:00:00:00:00:00") {
                    closedir(dir);
                    return mac_address;
                }
            }
        } else {
            // 非无线接口（如 eth0 / ens* / enp*）：记录第一个非全 0 的
            std::string address_path = "/sys/class/net/" + interface_name + "/address";
            std::ifstream address_file(address_path);
            if (address_file.is_open()) {
                std::getline(address_file, first_mac_address);
                address_file.close();
                if (!first_mac_address.empty() && first_mac_address != "00:00:00:00:00:00") {
                    // 找到一个有效的有线网卡 MAC，直接记下来（可能还有无线的在后面）
                    if (mac_address.empty()) mac_address = first_mac_address;
                }
            }
        }
    }

    closedir(dir);

    // 优先返回无线网卡 MAC（已在遍历 early return），否则返回有线网卡第一个有效 MAC
    if (!mac_address.empty()) return mac_address;
    if (!first_mac_address.empty()) return first_mac_address;

    return "";
}

/**
 * 生成 UUID
 *
 * 该函数使用 std::random_device 和 std::mt19937 生成一个随机的 UUID。
 * UUID 的格式为 8-4-4-4-12 的 32 位十六进制数字。
 *
 * @return 生成的 UUID 字符串
 */
std::string generate_uuid() {
    // 使用静态变量确保 random_device 和 mt19937 只被初始化一次
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(0, 15);
    std::uniform_int_distribution<> dis2(8, 11);

    std::stringstream ss;
    int i;

    ss << std::hex;

    // 生成 UUID 的各个部分
    for (i = 0; i < 8; i++) {
        ss << dis(gen);
    }
    ss << "-";
    for (i = 0; i < 4; i++) {
        ss << dis(gen);
    }
    ss << "-";
    ss << dis2(gen);
    for (i = 0; i < 3; i++) {
        ss << dis(gen);
    }
    ss << "-";
    ss << dis2(gen);
    for (i = 0; i < 3; i++) {
        ss << dis(gen);
    }
    ss << "-";
    for (i = 0; i < 12; i++) {
        ss << dis(gen);
    };

    return ss.str();
}

/**
 * 去除字符串前后空白字符
 */
static std::string trim_str(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

/**
 * FNV-1a 64 位哈希
 */
static uint64_t fnv1a_64(const std::string& s, uint64_t h) {
    for (unsigned char c : s) {
        h ^= (uint64_t)c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

/**
 * 读取稳定的设备唯一标识（用于跨刷机保持 UUID 不变）
 *
 * 优先级：
 *   1. /proc/cpuinfo 的 Serial（Rockchip SoC 唯一芯片 ID，烧录于 OTP）
 *   2. 网卡 MAC 地址（无线优先，回退首个网卡）
 *
 * 开发板若未烧录 Serial，会读到全 0，此时自动回退到 MAC。
 * 失败返回空串。
 *
 * @return 设备唯一标识字符串，失败返回空串
 */
std::string get_device_id() {
    // 1. SoC 序列号
    std::ifstream f("/proc/cpuinfo");
    std::string line;
    while (std::getline(f, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = trim_str(line.substr(0, colon));
        if (key == "Serial" || key == "serial") {
            std::string val = trim_str(line.substr(colon + 1));
            bool allzero = true;
            for (char c : val) {
                if (c != '0' && c != ' ') { allzero = false; break; }
            }
            if (!val.empty() && !allzero) {
                f.close();
                return "soc:" + val;
            }
        }
    }
    f.close();

    // 2. MAC 地址
    std::string mac = get_wireless_mac_address();
    if (!mac.empty()) {
        return "mac:" + mac;
    }

    return "";
}

/**
 * 由设备唯一标识确定性地派生 UUID（v4 风格）。
 *
 * 相同设备标识 -> 相同 UUID，因此刷机后（/userdata 被清）UUID 仍保持不变，
 * 无需重新激活。使用 FNV-1a 哈希，不依赖任何第三方库。
 *
 * @param id 设备唯一标识（通常来自 get_device_id()）
 * @return 确定性派生的 UUID 字符串
 */
std::string generate_uuid_from_device_id(const std::string& id) {
    uint64_t h1 = fnv1a_64(id, 0xcbf29ce484222325ULL);
    uint64_t h2 = fnv1a_64(id + "|xiaozhi-rv1106", 0x84222325cbf29ce4ULL);

    uint32_t time_low = (uint32_t)(h1 & 0xffffffffULL);
    uint16_t time_mid = (uint16_t)((h1 >> 32) & 0xffffULL);
    uint16_t time_hi  = (uint16_t)(((h1 >> 48) & 0x0fffULL) | 0x4000ULL); // version 4
    uint8_t  clk_hi   = (uint8_t)(((h2 >> 0)  & 0x3fULL) | 0x80ULL);       // variant 10x
    uint8_t  clk_lo   = (uint8_t)((h2 >> 8)   & 0xffULL);
    uint64_t node     = (h2 >> 16) & 0xffffffffffffULL;

    char buf[37];
    snprintf(buf, sizeof(buf),
             "%08x-%04x-%04x-%02x%02x-%012llx",
             time_low, time_mid, time_hi, clk_hi, clk_lo,
             (unsigned long long)node);
    return std::string(buf);
}

#if 0
int main() {
    // 获取无线网卡的 MAC 地址
    std::string wireless_mac = get_wireless_mac_address();
    if (!wireless_mac.empty()) {
        std::cout << "Wireless MAC Address: " << wireless_mac << std::endl;
    } else {
        std::cerr << "Failed to get wireless MAC address" << std::endl;
    }

    // 生成多个 UUID 并打印
    for (int i = 0; i < 5; ++i) {
        std::string uuid = generate_uuid();
        std::cout << "Generated UUID " << i + 1 << ": " << uuid << std::endl;
    }

    return 0;
}
#endif
