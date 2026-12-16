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
#include <websocketpp/config/asio_client.hpp>
#include <websocketpp/client.hpp>

#include <iostream>
#include <fstream>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include <dirent.h>
#include <random>
#include <sstream>
#include <iomanip>
#include <sys/types.h>
#include <sys/stat.h>
#include <signal.h>

// Include nlohmann/json library
#include "json.hpp"
#include "websocket_client.h"
#include "http.h"
#include "ipc_udp.h"
#include "uuid.h"

#include "cfg.h"

using json = nlohmann::json;
static int g_audio_upload_enable = 1;
static std::string g_session_id;

typedef enum ListeningMode {
    kListeningModeAutoStop,
    kListeningModeManualStop,
    kListeningModeAlwaysOn // 需要 AEC 支持
} ListeningMode;

// 定义设备状态枚举类型
typedef enum DeviceState {
    kDeviceStateUnknown,
    kDeviceStateStarting,
    kDeviceStateWifiConfiguring,
    kDeviceStateIdle,
    kDeviceStateConnecting,
    kDeviceStateListening,
    kDeviceStateSpeaking,
    kDeviceStateUpgrading,
    kDeviceStateActivating,
    kDeviceStateFatalError
} DeviceState;

static p_ipc_endpoint_t g_ipc_ep_audio;
static p_ipc_endpoint_t g_ipc_ep_ui;
static DeviceState g_device_state = kDeviceStateUnknown;

static void set_device_state(DeviceState state)
{
    g_device_state = state;
}

static void send_device_state(void)
{
    std::string stateString = "{\"state\":" + std::to_string(g_device_state) + "}";
    g_ipc_ep_ui->send(g_ipc_ep_ui, stateString.data(), stateString.size());
}

static void send_stt(const std::string& text)
{
    if (!g_ipc_ep_ui) {
        std::cerr << "Error: g_ipc_ep_ui is nullptr" << std::endl;
        return;
    }

    try {
        json j;
        j["text"] = text;
        std::string textString = j.dump();
        g_ipc_ep_ui->send(g_ipc_ep_ui, textString.data(), textString.size());
    } catch (const std::exception& e) {
        std::cerr << "Error creating JSON string: " << e.what() << std::endl;
    }
}

static void process_opus_data_downloaded(const char *buffer, size_t size)
{
#if 0    
    std::cout << "Received opus data: " << size << " bytes" << std::endl;
    static int file_number = 1;
    // 构造文件名
    char filename[20];
    snprintf(filename, sizeof(filename), "test%03d.opus", file_number);

    // 打开文件
    FILE *file = fopen(filename, "wb");
    if (file) {
        // 写入Opus数据
        fwrite(buffer, 1, size, file);
        fclose(file);
        file_number++; // 增加文件编号
    } else {
        fprintf(stderr, "Failed to open file %s for writing\n", filename);
    }     
#endif    
    g_ipc_ep_audio->send(g_ipc_ep_audio, buffer, size);
}

static void send_start_listening_req(ListeningMode mode)
{
    std::string startString = "{\"session_id\":\"" + g_session_id + "\"";

    startString += ",\"type\":\"listen\",\"state\":\"start\"";

    if (mode == kListeningModeAutoStop) {
        startString += ",\"mode\":\"auto\"}";
    } else if (mode == kListeningModeManualStop) {
        startString += ",\"mode\":\"manual\"}";
    } else if (mode == kListeningModeAlwaysOn) {
        startString += ",\"mode\":\"realtime\"}";
    }

    try {
        //c->send(hdl, startString, websocketpp::frame::opcode::text);
        websocket_send_text(startString.data(), startString.size());
        std::cout << "Send: " << startString << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }     
}

static void process_hello_json(const char *buffer, size_t size)
{
    json j = json::parse(buffer);
    int sample_rate = j["audio_params"]["sample_rate"];
    int channels = j["audio_params"]["channels"];
    std::cout << "Received valid 'hello' message with sample_rate: " << sample_rate << " and channels: " << channels << std::endl;     

    g_session_id = j["session_id"];

    std::string desc = R"(
    {"session_id":")" + g_session_id + R"(","type":"iot","update":true,"descriptors":[{"name":"Speaker","description":"扬声器","properties":{"volume":{"description":"当前音量值","type":"number"}},"methods":{"SetVolume":{"description":"设置音量","parameters":{"volume":{"description":"0到100之间的整数","type":"number"}}}}}]}
    )";

    // Send the new message              
    try {
        //c->send(hdl, desc, websocketpp::frame::opcode::text);
        websocket_send_text(desc.data(), desc.size());
        std::cout << "Send: " << desc << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }

    std::string desc2 = R"(
    {"session_id":")" + g_session_id + R"(","type":"iot","update":true,"descriptors":[{"name":"Backlight","description":"屏幕背光","properties":{"brightness":{"description":"当前亮度百分比","type":"number"}},"methods":{"SetBrightness":{"description":"设置亮度","parameters":{"brightness":{"description":"0到100之间的整数","type":"number"}}}}}]}
)";

    // Send the new message
      
    try {
        //c->send(hdl, desc2, websocketpp::frame::opcode::text);
        websocket_send_text(desc2.data(), desc2.size());
        std::cout << "Send: " << desc2 << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }	

    std::string desc3 = R"(
    {"session_id":")" + g_session_id + R"(","type":"iot","update":true,"descriptors":[{"name":"Battery","description":"电池管理","properties":{"level":{"description":"当前电量百分比","type":"number"},"charging":{"description":"是否充电中","type":"boolean"}},"methods":{}}]}
)";

    // Send the new message
      
    try {
        //c->send(hdl, desc3, websocketpp::frame::opcode::text);
        websocket_send_text(desc3.data(), desc3.size());
        std::cout << "Send: " << desc3 << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }			

    std::string startString = R"(
        {"session_id":")" + g_session_id + R"(","type":"listen","state":"start","mode":"auto"}
    )";
    
    try {
        //c->send(hdl, startString, websocketpp::frame::opcode::text);
        websocket_send_text(startString.data(), startString.size());
        std::cout << "Send: " << startString << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }            

    std::string state = R"(
        {"session_id":")" + g_session_id + R"(","type":"iot","update":true,"states":[{"name":"Speaker","state":{"volume":80}},{"name":"Backlight","state":{"brightness":75}},{"name":"Battery","state":{"level":0,"charging":false}}]}
    )";
    
    g_audio_upload_enable = 1;

    try {
        //c->send(hdl, state, websocketpp::frame::opcode::text);
        websocket_send_text(state.data(), state.size());
        std::cout << "Send: " << state << std::endl;    
    } catch (const websocketpp::lib::error_code& e) {
        std::cout << "Error sending message: " << e << " (" << e.message() << ")" << std::endl;
    }
}

static void process_other_json(const char *buffer, size_t size)
{
    try {
        // Parse JSON data
        json j = json::parse(buffer);
        
        if (!j.contains("type"))
            return;
        
        if (j["type"] == "tts") {
            auto state = j["state"];
            if (state == "start") {
                // 下发语音, 可以关闭录音
                g_audio_upload_enable = 0;
                set_device_state(kDeviceStateListening);
                send_device_state();
            } else if (state == "stop") {
                // 本次交互结束, 可以继续上传声音
                // 等待一会以免她听到自己的话误以为再次对话
                sleep(2);
                send_start_listening_req(kListeningModeAutoStop);
                set_device_state(kDeviceStateListening);
                send_device_state();
                g_audio_upload_enable = 1;
            } else if (state == "sentence_start") {
                // 取出"text", 通知GUI
                // {"type":"tts","state":"sentence_start","text":"1加1等于2啦~","session_id":"eae53ada"}
                auto text = j["text"];
                send_stt(text.get<std::string>());
                send_start_listening_req(kListeningModeAutoStop);
                set_device_state(kDeviceStateSpeaking);
                send_device_state();
            }
        } else if (j["type"] == "stt") {
            // 表示服务器端识别到了用户语音, 取出"text", 通知GUI
            auto text = j["text"];
            send_stt(text.get<std::string>());
        } else if (j["type"] == "llm") {
            // 有"happy"等取值
        /*
            "neutral",
            "happy",
            "laughing",
            "funny",
            "sad",
            "angry",
            "crying",
            "loving",
            "embarrassed",
            "surprised",
            "shocked",
            "thinking",
            "winking",
            "cool",
            "relaxed",
            "delicious",
            "kissy",
            "confident",
            "sleepy",
            "silly",
            "confused"
        */          
            auto emotion = j["emotion"];
        } else if (j["type"] == "iot") {
            
        }
    } catch (json::parse_error& e) {
        std::cout << "Failed to parse JSON message: " << e.what() << std::endl;
    } catch (std::exception& e) {
        std::cout << "Error processing message: " << e.what() << std::endl;
    }
}

static void process_txt_data_downloaded(const char *buffer, size_t size)
{
    try {
        // Parse the JSON message
        json j = json::parse(buffer);

        // Check if the message matches the expected structure
        if (j.contains("type") && j["type"] == "hello") {
            process_hello_json(buffer, size);
        } else {
            process_other_json(buffer, size);
        }
         
    } catch (json::parse_error& e) {
        std::cout << "Failed to parse JSON message: " << e.what() << std::endl;
    } catch (std::exception& e) {
        std::cout << "Error processing message: " << e.what() << std::endl;
    }
}

int process_opus_data_uploaded(char *buffer, size_t size, void *user_data)
{
#if 0    
    static int file_number = 1;
    // 构造文件名
    char filename[20];
    snprintf(filename, sizeof(filename), "test%03d.opus", file_number);

    // 打开文件
    FILE *file = fopen(filename, "wb");
    if (file) {
        // 写入Opus数据
        fwrite(buffer, 1, size, file);
        fclose(file);
        file_number++; // 增加文件编号
    } else {
        fprintf(stderr, "Failed to open file %s for writing\n", filename);
    }   
#endif
    if (g_audio_upload_enable) {
        static int cnt = 0;
        if ((cnt++ % 100) == 0)
            std::cout << "Send opus data to server: " << size <<" count: "<< cnt << std::endl;
        websocket_send_binary(buffer, size);
    }
    return 0;
}

int process_ui_data(char *buffer, size_t size, void *user_data)
{
    /* GUI/调试用的"文字输入"通道（UDP 127.0.0.1:5678）。
     * 复用 xiaozhi 文本协议：{"type":"listen","state":"detect","text":"..."}
     * 等价于 Python 版 CLI 里直接输入文字回车——可用于绕过麦克风验证整条链路。 */
    try {
        json j = json::parse(std::string(buffer, size));
        if (j.contains("text")) {
            std::string text = j["text"].get<std::string>();
            std::cout << "[UI] text input: " << text << std::endl;

            json msg;
            msg["session_id"] = g_session_id;
            msg["type"]  = "listen";
            msg["state"] = "detect";
            msg["text"]  = text;
            std::string s = msg.dump();
            websocket_send_text(s.data(), s.size());
        }
    } catch (const std::exception& e) {
        std::cout << "process_ui_data: " << e.what() << std::endl;
    }
    return 0;
}

/**
 * 从配置文件中读取 UUID
 *
 * 该函数尝试从 /etc/xiaozhi.cfg 文件中读取 UUID。
 * 如果文件存在且包含有效的 UUID，则返回该 UUID。
 * 否则，返回空字符串。
 *
 * @return 从配置文件中读取的 UUID，如果未找到则返回空字符串
 */
std::string read_uuid_from_config() {
    std::ifstream config_file(CFG_FILE);
    if (!config_file.is_open()) {
        std::cerr << "Failed to open " CFG_FILE " for reading" << std::endl;
        return "";
    }

    try {
        json config_json;
        config_file >> config_json;
        config_file.close();

        if (config_json.contains("uuid")) {
            return config_json["uuid"].get<std::string>();
        }
    } catch (const nlohmann::json::parse_error& e) {
        std::cerr << "Failed to parse " CFG_FILE ": " << e.what() << std::endl;
    }

    return "";
}

/**
 * 将 UUID 写入配置文件
 *
 * 该函数将给定的 UUID 写入 /etc/xiaozhi.cfg 文件。
 * 如果文件不存在，则创建新文件。
 *
 * @param uuid 要写入配置文件的 UUID
 * @return 成功写入文件返回 true，否则返回 false
 */
bool write_uuid_to_config(const std::string& uuid) {
    std::ofstream config_file(CFG_FILE);
    if (!config_file.is_open()) {
        std::cerr << "Failed to open " CFG_FILE " for writing" << std::endl;
        return false;
    }

    try {
        json config_json;
        config_json["uuid"] = uuid;
        config_file << config_json.dump(4); // 使用 4 个空格进行缩进
        config_file.close();
        return true;
    } catch (const nlohmann::json::parse_error& e) {
        std::cerr << "Failed to write to " CFG_FILE ": " << e.what() << std::endl;
    }

    return false;
}

int main(int argc, char **argv)
{
    char active_code[20] = "";

    /* 后台常驻：忽略 SIGINT/SIGHUP，否则终端 Ctrl-C / 断连会把进程杀掉。
     * 停止请用 SIGTERM（run_rv1106.sh stop）。 */
    signal(SIGINT, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);

    /* CFG_FILE 为相对路径 config/uuid.cfg（相对当前工作目录，即安装目录），
     * 先确保 config 目录存在，否则 ofstream 打开失败 -> 每次启动都重新生成 UUID */
    mkdir("config", 0755);

    // 获取无线网卡的 MAC 地址
    std::string mac = get_wireless_mac_address();
    if (mac.empty()) {
        std::cerr << "Failed to get wireless MAC address" << std::endl;
        mac = "00:00:00:00:00:00"; // 默认值，可以根据需要修改
    }

    // 读取配置文件中的 UUID
    std::string uuid = read_uuid_from_config();
    if (uuid.empty()) {
        std::cerr << "UUID not found in " CFG_FILE << std::endl;
        // 优先从设备硬件标识确定性派生（刷机后 /userdata 被清，UUID 仍保持一致，无需重新激活）
        std::string dev_id = get_device_id();
        if (!dev_id.empty()) {
            uuid = generate_uuid_from_device_id(dev_id);
            std::cout << "UUID derived from device id [" << dev_id << "]: " << uuid << std::endl;
        } else {
            // 取不到设备标识时退回随机生成
            uuid = generate_uuid();
            std::cout << "Generated new random UUID (no device id): " << uuid << std::endl;
        }

        // 将 UUID 写入配置文件，便于后续启动保持一致
        if (!write_uuid_to_config(uuid)) {
            std::cerr << "Failed to write UUID to " CFG_FILE << std::endl;
        } else {
            std::cout << "UUID written to " CFG_FILE << std::endl;
        }
    } else {
        std::cout << "UUID from " CFG_FILE ": " << uuid << std::endl;
    }    

    g_ipc_ep_audio = ipc_endpoint_create_udp(AUDIO_PORT_UP, AUDIO_PORT_DOWN, process_opus_data_uploaded, NULL);
    g_ipc_ep_ui = ipc_endpoint_create_udp(UI_PORT_UP, UI_PORT_DOWN, process_ui_data, NULL);

    // ===== 服务器 / OTA / 提示词 配置读取（从配置文件，缺失则生成默认）=====
    // 可用环境变量 XZ_SERVER_CONFIG 指定配置文件路径，默认 config/server_config.json（相对当前工作目录）
    const char *server_cfg_path = getenv("XZ_SERVER_CONFIG");
    if (!server_cfg_path || !server_cfg_path[0])
        server_cfg_path = "config/server_config.json";

    // 代码内兜底默认值（配置文件缺失或字段为空时使用）
    // === WebSocket 连接 ===
    std::string cfg_hostname = "api.tenclass.net";
    std::string cfg_port     = "443";
    std::string cfg_path     = "/xiaozhi/v1/";
    // === OTA / 激活 ===
    std::string cfg_ota_url      = "https://api.tenclass.net/xiaozhi/ota/";
    std::string cfg_activation_url = "https://xiaozhi.me";
    // === 应用 / 开发板信息 ===
    std::string cfg_app_name     = "xiaozhi_linux_100ask";
    std::string cfg_app_version  = "1.0.0";
    std::string cfg_board_type   = "100ask_linux_board";
    std::string cfg_board_name   = "100ask_imx6ull_board";
    // === WebSocket 鉴权 / 协议 ===
    std::string cfg_auth_token   = "test-token";
    std::string cfg_proto_version = "1";
    // === 音频参数（WebSocket hello 消息） ===
    int         cfg_ws_sample_rate  = 24000;
    int         cfg_ws_channels     = 1;
    int         cfg_ws_frame_dur    = 60;
    // === 提示词 ===
    std::string cfg_prompt   = "你是一个运行在嵌入式设备上的智能语音助手，请用简洁、友好的中文回答用户的问题。";

    std::ifstream server_cfg_fs(server_cfg_path);
    if (server_cfg_fs.is_open()) {
        try {
            json server_cfg;
            server_cfg_fs >> server_cfg;
            if (server_cfg.contains("hostname") && !server_cfg["hostname"].get<std::string>().empty())
                cfg_hostname = server_cfg["hostname"].get<std::string>();
            if (server_cfg.contains("port") && !server_cfg["port"].get<std::string>().empty())
                cfg_port = server_cfg["port"].get<std::string>();
            if (server_cfg.contains("path") && !server_cfg["path"].get<std::string>().empty())
                cfg_path = server_cfg["path"].get<std::string>();
            if (server_cfg.contains("ota_url") && !server_cfg["ota_url"].get<std::string>().empty())
                cfg_ota_url = server_cfg["ota_url"].get<std::string>();
            if (server_cfg.contains("activation_url") && !server_cfg["activation_url"].get<std::string>().empty())
                cfg_activation_url = server_cfg["activation_url"].get<std::string>();
            if (server_cfg.contains("app_name") && !server_cfg["app_name"].get<std::string>().empty())
                cfg_app_name = server_cfg["app_name"].get<std::string>();
            if (server_cfg.contains("app_version") && !server_cfg["app_version"].get<std::string>().empty())
                cfg_app_version = server_cfg["app_version"].get<std::string>();
            if (server_cfg.contains("board_type") && !server_cfg["board_type"].get<std::string>().empty())
                cfg_board_type = server_cfg["board_type"].get<std::string>();
            if (server_cfg.contains("board_name") && !server_cfg["board_name"].get<std::string>().empty())
                cfg_board_name = server_cfg["board_name"].get<std::string>();
            if (server_cfg.contains("auth_token") && !server_cfg["auth_token"].get<std::string>().empty())
                cfg_auth_token = server_cfg["auth_token"].get<std::string>();
            if (server_cfg.contains("protocol_version") && !server_cfg["protocol_version"].get<std::string>().empty())
                cfg_proto_version = server_cfg["protocol_version"].get<std::string>();
            if (server_cfg.contains("ws_sample_rate"))
                cfg_ws_sample_rate = server_cfg["ws_sample_rate"].get<int>();
            if (server_cfg.contains("ws_channels"))
                cfg_ws_channels = server_cfg["ws_channels"].get<int>();
            if (server_cfg.contains("ws_frame_duration"))
                cfg_ws_frame_dur = server_cfg["ws_frame_duration"].get<int>();
            if (server_cfg.contains("prompt"))
                cfg_prompt = server_cfg["prompt"].get<std::string>();
            std::cout << ">>> 已从 " << server_cfg_path << " 读取服务器配置: wss://"
                      << cfg_hostname << ":" << cfg_port << cfg_path << std::endl;
        } catch (std::exception &e) {
            std::cerr << "!!! 解析服务器配置失败(" << e.what() << ")，使用内置默认值" << std::endl;
        }
        server_cfg_fs.close();
    } else {
        // 首次运行：生成默认配置文件，方便后续修改后重启生效
        json def_cfg = {
            // === WebSocket 连接 ===
            {"hostname", cfg_hostname},
            {"port",     cfg_port},
            {"path",     cfg_path},
            // === OTA / 激活 ===
            {"ota_url",       cfg_ota_url},
            {"activation_url", cfg_activation_url},
            // === 应用 / 开发板信息 ===
            {"app_name",      cfg_app_name},
            {"app_version",   cfg_app_version},
            {"board_type",    cfg_board_type},
            {"board_name",    cfg_board_name},
            // === WebSocket 鉴权 / 协议 ===
            {"auth_token",     cfg_auth_token},
            {"protocol_version", cfg_proto_version},
            // === 音频参数（WebSocket hello 消息） ===
            {"ws_sample_rate",   cfg_ws_sample_rate},
            {"ws_channels",      cfg_ws_channels},
            {"ws_frame_duration", cfg_ws_frame_dur},
            // === 提示词 ===
            {"prompt",     cfg_prompt}
        };
        std::ofstream server_cfg_out(server_cfg_path);
        if (server_cfg_out.is_open()) {
            server_cfg_out << def_cfg.dump(4) << std::endl;
            server_cfg_out.close();
            std::cout << ">>> 已生成默认配置: " << server_cfg_path << std::endl;
            std::cout << ">>> 默认连接: wss://" << cfg_hostname << ":" << cfg_port << cfg_path << std::endl;
            std::cout << ">>> 修改该文件并重启 control_center 即可切换服务器/提示词" << std::endl;
        } else {
            std::cerr << "!!! 无法写入默认配置 " << server_cfg_path << "，使用内置默认值" << std::endl;
        }
    }

    http_data_t http_data;
    http_data.url = cfg_ota_url;

    // 替换 http_data.post 中的 uuid
    std::ostringstream post_stream;
    post_stream << R"(
        {
            "uuid":")" << uuid << R"(",
            "application": {
                "name": ")" << cfg_app_name << R"(", 
                "version": ")" << cfg_app_version << R"("
            },
            "ota": {
            },
            "board": {
                "type": ")" << cfg_board_type << R"(", 
                "name": ")" << cfg_board_name << R"("
            }
        }
    )";
    http_data.post = post_stream.str();

    // 替换 http_data.headers 中的 Device-Id
    std::ostringstream headers_stream;
    headers_stream << R"(
        {
            "Content-Type": "application/json",
            "Device-Id": ")" << mac << R"(",
            "User-Agent": "weidongshan1",
            "Accept-Language": "zh-CN"
        }
    )";
    http_data.headers = headers_stream.str();

    // 激活检查：调用 OTA 接口。返回值语义：
    //   0  = 已激活（服务端响应里没有 activation 字段）
    //   1  = 需要激活/已解绑（服务端返回了新的 activation.code）
    //  -1  = 请求失败（网络/证书/解析问题）
    // 同时把服务端返回的 websocket.token 存入 ws_token_out（可用于 WS 鉴权）
    std::string ota_ws_token;   // OTA 返回的 websocket.token
    auto check_activation = [&](char *buf) -> int {
        ota_ws_token.clear();
        int r = active_device(&http_data, buf, &ota_ws_token);
        return r;
    };

    // === 首次启动：等待用户激活 ===
    while (0 != check_activation(active_code)) {
        if (active_code[0]) {
            std::string auth_code = "Active-Code: " + std::string(active_code);
            std::cout << ">>> 请到 " << cfg_activation_url << " 输入激活码: " << active_code << std::endl;
            std::cout << ">>> " << auth_code << std::endl;
            std::cout.flush();
            set_device_state(kDeviceStateActivating);
            send_device_state();
            send_stt(auth_code);
        }
        sleep(5);
    }

    std::cout << ">>> 设备已激活" << std::endl;
    std::cout.flush();
    set_device_state(kDeviceStateIdle);
    send_device_state();
    send_stt("设备已经激活");

    websocket_data_t ws_data;
    ws_data.hostname = cfg_hostname;
    ws_data.port     = cfg_port;
    ws_data.path     = cfg_path;

    // 鉴权 token：优先用 OTA 返回的 websocket.token，否则 fallback 到配置里的 auth_token
    std::string ws_auth_token = ota_ws_token.empty() ? cfg_auth_token : ota_ws_token;
    std::cout << ">>> WebSocket 鉴权 token 来源: "
              << (ota_ws_token.empty() ? "server_config.json" : "OTA 服务端下发") << std::endl;

    // 构建 WS 请求头（服务端 token 每次重查都可能变，所以这里后续重连也要重建）
    std::ostringstream ws_headers_stream;
    ws_headers_stream << R"(
        {
            "Authorization": "Bearer )" << ws_auth_token << R"(",
            "Protocol-Version": ")" << cfg_proto_version << R"(",
            "Device-Id": ")" << mac << R"(",
            "Client-Id": ")" << uuid << R"("
        }
    )";
    ws_data.headers = ws_headers_stream.str();

    json hello_json = {
        {"type", "hello"},
        {"version", 1},
        {"transport", "websocket"},
        {"audio_params", {
            {"format", "opus"},
            {"sample_rate", cfg_ws_sample_rate},
            {"channels", cfg_ws_channels},
            {"frame_duration", cfg_ws_frame_dur}
        }}
    };
    if (!cfg_prompt.empty())
        hello_json["prompt"] = cfg_prompt;
    ws_data.hello = hello_json.dump();


    websocket_set_callbacks(process_opus_data_downloaded, process_txt_data_downloaded, &ws_data);
    websocket_start();

    /* 主循环：负责断线重连 + 解绑检测。
     * 不能在连接线程里递归重连（会 delete 掉正在使用的 client -> 崩溃）。 */
    while (1)
    {
        sleep(1);
        if (!websocket_need_reconnect())
            continue;

        // 断开了：先查一次激活状态 —— 可能是服务端解绑导致握手被拒
        // 每次 check_activation 都会更新 ota_ws_token，所以必须重建 headers 再 reconnect
        int act_ret = check_activation(active_code);

        // 重建 WS headers（token 可能已变）
        auto rebuild_ws_headers = [&]() {
            std::string ws_auth_token = ota_ws_token.empty() ? cfg_auth_token : ota_ws_token;
            if (!ws_auth_token.empty()) {
                std::ostringstream oss;
                oss << R"(
                    {
                        "Authorization": "Bearer )" << ws_auth_token << R"(",
                        "Protocol-Version": ")" << cfg_proto_version << R"(",
                        "Device-Id": ")" << mac << R"(",
                        "Client-Id": ")" << uuid << R"("
                    }
                )";
                ws_data.headers = oss.str();
            }
        };

        if (act_ret == 0) {
            // 服务端确认已激活：说明是网络抖动/临时错误，正常重连
            rebuild_ws_headers();   // 用最新的 OTA token
            sleep(5);
            std::cout << ">>> 激活状态有效，尝试重连 WebSocket..." << std::endl;
            websocket_reconnect();

        } else if (act_ret == 1) {
            // 服务端返回了 activation.code → 设备已解绑或首次未绑定
            std::cout << ">>> 服务端返回激活码：设备已解绑或未绑定，需要重新激活" << std::endl;
            std::cout.flush();
            set_device_state(kDeviceStateActivating);
            send_device_state();
            // 进入激活等待子循环，直到用户重新绑定成功
            while (1) {
                char new_code[20] = "";
                int r = check_activation(new_code);
                if (r == 0) {
                    std::cout << ">>> 设备重新激活成功" << std::endl;
                    std::cout.flush();
                    set_device_state(kDeviceStateIdle);
                    send_device_state();
                    break;
                }
                if (r == 1 && new_code[0]) {
                    std::string auth_code = "Active-Code: " + std::string(new_code);
                    std::cout << ">>> 请到 " << cfg_activation_url << " 重新输入激活码: " << new_code << std::endl;
                    std::cout << ">>> " << auth_code << std::endl;
                    std::cout.flush();
                    send_stt(auth_code);
                }
                sleep(5);
            }
            // 激活通过后，用新 token 重建 headers 再连
            rebuild_ws_headers();
            sleep(3);
            websocket_reconnect();

        } else {
            // 请求失败（网络抖动/证书问题/服务端短暂不可用）：跳过本次激活检查，稍后直接重连
            std::cout << ">>> 激活检查请求失败（可能网络抖动），直接重连 WebSocket" << std::endl;
            sleep(5);
            websocket_reconnect();
        }
    }
}


