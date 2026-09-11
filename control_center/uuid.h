#ifndef __UUID_H__
#define __UUID_H__

#include <iostream>

/**
 * 获取无线网卡的 MAC 地址
 *
 * 该函数遍历 /sys/class/net/ 目录下的所有网络接口，
 * 查找名称以 "wlan" 或 "wlp" 开头的无线网卡接口，
 * 并读取其对应的 address 文件以获取 MAC 地址。
 *
 * @return 无线网卡的 MAC 地址，如果未找到则返回空字符串
 */
std::string get_wireless_mac_address();

/**
 * 生成 UUID
 *
 * 该函数使用 std::random_device 和 std::mt19937 生成一个随机的 UUID。
 * UUID 的格式为 8-4-4-4-12 的 32 位十六进制数字。
 *
 * @return 生成的 UUID 字符串
 */
std::string generate_uuid();

/**
 * 读取稳定的设备唯一标识
 *
 * 优先使用 /proc/cpuinfo 的 Serial（SoC 唯一芯片 ID），回退到网卡 MAC。
 * 用于跨刷机保持 UUID 不变。详见 uuid.cpp。
 *
 * @return 设备唯一标识字符串，失败返回空串
 */
std::string get_device_id();

/**
 * 由设备唯一标识确定性派生 UUID（v4 风格）
 *
 * 相同设备标识始终得到相同 UUID，因此刷机后 UUID 不变，无需重新激活。
 *
 * @param id 设备唯一标识（通常来自 get_device_id()）
 * @return 确定性派生的 UUID 字符串
 */
std::string generate_uuid_from_device_id(const std::string& id);


#endif