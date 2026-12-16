# xiaozhi-linux → RV1106 移植方案

> 目标平台：RV1106 (armv7l / Cortex-A7 / uclibc / gcc 8.3)，SDK = `RV1106_IPC_SDK`，
> rootfs = buildroot-2024.11.4，defconfig = `geeetech_m2v_defconfig`，overlay = `overlay-geeetech-buildroot-app`。
> 上游源码：`RV1106_IPC_SDK/xiaozhi-linux`（sound_app / control_center / gui 三进程）。

---

## 1. 上游项目解析（已读源码得出的结论）

### 1.1 三进程 + UDP IPC 架构

```
 ┌──────────┐  opus↑ 5676   ┌────────────────┐  wss  ┌──────────┐
 │ sound_app│──────────────▶│ control_center │◀─────▶│ 小智服务端│
 │          │◀──────────────│                │       └──────────┘
 └──────────┘  opus↓ 5677   └───────┬────────┘
                                    │ JSON 5679↓ / 5678↑
                             ┌──────▼─────┐
                             │ gui(LVGL)  │
                             └────────────┘
```

端口定义在 `sound_app/cfg.h` 与 `control_center/cfg.h`（两份，内容相同）：

| 端口 | 方向 | 内容 |
|---|---|---|
| 5676 | sound_app → control_center | 编码后的 Opus 上行包 |
| 5677 | control_center → sound_app | 待解码播放的 Opus 下行包 |
| 5678 | gui → control_center | UI 上报（当前未使用） |
| 5679 | control_center → gui | 状态 `{"state":n}` / 文本 `{"text":"..."}` |

IPC 实现是 `ipc_udp.c/cpp`，**全部绑定 127.0.0.1**，单机进程间通信，板端可直接用。
端点抽象 `ipc_endpoint_t{send, recv, cb}`：`cb` 非空时起接收线程；`cb` 为空时由调用方自己阻塞 `recv`（sound_app 的播放线程就是这么用的）。

### 1.2 sound_app（音频进程，纯 ALSA + Opus，无网络）

- `record.cpp`：线程 `snd_pcm_readi` → 回调 `record_callback`。
  回调里按 `g_originalPCMDataSize = 采样率 × 60ms / 1000 × 声道 × 2` 攒包，
  凑够就调 `pcm2opus()`，编码结果 `send` 到 5676。
- `aplay.cpp`：线程循环调 `play_get_data_callback(buffer, period_bytes)`，
  回调里阻塞 `recv` 5677 收 Opus → `opus2pcm()` → 填 buffer，主线程 `snd_pcm_writei`。
- `opus.cpp`：
  - 编码器 `init_opus_encoder(输入采样率, 输入声道, 60ms, 16000, 1)` —— **已内置重采样**，speex_resampler 把输入率降到 16k 单声道再 Opus。
  - 解码器 `init_opus_decoder(16000, 1, 60ms, 输出采样率, 输出声道)` —— 16k 单声道升到硬件率/声道。
  - 依赖：`libopus` + `libspeexdsp`（`speex_resampler.h`）；`record.cpp` 还引用了 `speex_preprocess.h`（降噪代码被 `#if 0` 关掉，但头文件仍需）。
- **硬编码点（移植要改）**：`record.cpp:126`、`aplay.cpp:123` 都写死 `device="default"`、`sample_rate=16000`、`channels=2`。

### 1.3 control_center（业务进程，网络 + 协议）

1. **设备标识**：`uuid.cpp` 遍历 `/sys/class/net/`，优先取 `wlan*`（否则取第一个网卡）的 MAC 作 `Device-Id`；
   `Client-Id` 是 UUID，**由设备硬件标识确定性派生**（`get_device_id()` 优先取 `/proc/cpuinfo` 的 `Serial` 即 SoC 唯一芯片 ID，回退到 MAC → `generate_uuid_from_device_id()`，FNV-1a 哈希，无需第三方库）。
   首次生成后存 `config/uuid.cfg`（`CFG_FILE`，相对当前工作目录 = 安装目录，即 `<安装目录>/config/uuid.cfg`）；配置已存在则沿用（向后兼容，已激活设备不受影响）。
   因 UUID 由硬件标识派生，**刷机清掉 /userdata 后 UUID 仍不变，无需重新激活**（前提是 SoC Serial / MAC 在刷机后保持稳定）。
2. **激活**：`http.cpp` 用 libcurl POST（URL 来自 `server_config.json` 的 `ota_url` 字段，默认 `https://api.tenclass.net/xiaozhi/ota/`），
   带 `Device-Id` / `Content-Type` / `Accept-Language`。响应里有 `activation.code` 表示未激活（返回 1），
   没有 `activation` 字段表示已激活（返回 0）。`main()` 里 `while (0 != active_device(...)) sleep(5);` 轮询，
   激活码通过 `send_stt()` 推给 GUI 显示。
3. **WebSocket**：`websocket_client.cpp`，websocketpp(`asio_tls_client`) + OpenSSL。
   **服务器地址 / OTA / 提示词改为从配置文件读取（不再硬编码）**：`main()` 启动时读 `config/server_config.json`（相对当前工作目录，即安装目录的 config/ 子目录）
   （可用环境变量 `XZ_SERVER_CONFIG` 指定路径），字段 `hostname / port / path` 拼成 `wss://hostname:port/path`，
   `ota_url` 为激活/OTA 地址，`prompt` 为发给服务端的设备系统提示词（`hello` 消息携带）；
   **若文件不存在则自动生成默认配置**（`api.tenclass.net:443/xiaozhi/v1/` + 默认 OTA/提示词）。修改该文件后重启 `control_center` 即可切换服务器/提示词。
   握手头 `Authorization / Protocol-Version:1 / Device-Id / Client-Id`。
   `on_open` 发 `hello`（`format=opus, sample_rate=16000, channels=1, frame_duration=60`）。
   `on_tls_init` 里 `set_verify_mode(verify_peer)` 和 `load_verify_file` **都被注释掉了 → 实际不校验证书**（正好适合无 CA 的板子）。
4. **状态机**（`control_center.cpp`）：
   - `hello` → 发 IoT descriptors（Speaker / Backlight / Battery）+ `listen start mode=auto` + states。
   - `tts/start` → `g_audio_upload_enable=0`（停上行，等效无 AEC 时的"播放即闭麦"）。
   - `tts/stop` → sleep 2s → 再发 `listen start auto` → `g_audio_upload_enable=1`。
   - `stt` / `tts/sentence_start` → 把文本发给 GUI。
   - 上行门控：`process_opus_data_uploaded` 仅在 `g_audio_upload_enable` 时 `websocket_send_binary`。
5. 依赖：`libcurl`、`openssl`、`websocketpp`(header-only)、`boost`(asio/system)、`json.hpp`(nlohmann，随源码附带，952KB)。

### 1.4 gui（LVGL，可选）

`gui/` 是 LVGL v9 + `lv_100ask_xz_ai` 面板，通过 5679 收状态/文本并在屏幕上显示表情与字幕。
`ui_system.c` 用 cJSON 解析 `{"state":n}` / `{"text":"..."}`。

---

## 2. RV1106 侧现状（已实测/已核对）

### 2.1 工具链与构建

- 交叉编译器：`tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf/bin/*-g++` = **gcc 8.3.0**（默认 `-std=gnu++14`，够用）。
- buildroot 输出 sysroot：`sysdrv/source/buildroot/buildroot-2024.11.4/output/host/arm-buildroot-linux-uclibcgnueabihf/sysroot`
  （注意 host 目录名是 `arm-buildroot-*`，不是 arm-rockchip）。
- **本 SDK 没有 `BR2_EXTERNAL`**，自定义包需直接放进 `buildroot-2024.11.4/package/<name>/` 并挂 `package/Config.in`。
- 改完 defconfig 必须 `rm -f buildroot-2024.11.4/.config` 再 `./build.sh rootfs`。

### 2.2 依赖差距表

| 依赖 | buildroot 有包? | 当前 sysroot 已有? | 处理 |
|---|---|---|---|
| alsa-lib | 是 | ✅ libasound + asoundlib.h | 已有 |
| opus 1.4 | 是 | ✅ libopus + opus/opus.h | 已有 |
| openssl | 是 | ✅ libssl/libcrypto | 已有（`.config: BR2_PACKAGE_OPENSSL=y`） |
| **speexdsp 1.2.1** | 是 | ❌ | **新增 `BR2_PACKAGE_SPEEXDSP=y`** |
| **libcurl** | 是 | ❌ | **新增 `BR2_PACKAGE_LIBCURL=y`**（openssl 后端） |
| **boost 1.83** | 是 | ❌ | **新增 `BR2_PACKAGE_BOOST=y`**（websocketpp 的 asio transport 需要；只用到 header-only asio + boost_system，子库默认可全关） |
| **websocketpp 0.8.2** | 是 | ❌ | **新增 `BR2_PACKAGE_WEBSOCKETPP=y`**（header-only，只装 staging，`INSTALL_TARGET=NO`） |
| nlohmann/json | ❌ 无包 | — | 上游已自带 `control_center/json.hpp`，随源码走，无需包 |
| **lvgl** | ❌ 无包 | — | GUI 阶段另说，见 §6 |

> 结论：control_center + sound_app 只需新开 **4 个包**（speexdsp / libcurl / boost / websocketpp），
> 其中只有 boost 可能有编译体量，其余都很轻。

### 2.3 音频（最关键，与上游默认配置冲突）

- RV1106 板载 `rv1106-acodec`：`hw:0,0`，**4 路输入 / 2 路输出，硬件只跑 48000Hz**。
- 当前 defconfig 开了 **pulseaudio + jack2**，导致 ALSA `default` 设备被 plug 成 **128 声道 / 44100Hz**，
  实测 44100 与 16000 均**无声**。
  → **绝对不能用上游写死的 `"default"` + 16000**，必须改成 `hw:0,0` + 48000。
- 麦克风是单端驻极体，采集必须 **1 声道**（实测 1ch 峰值 0.937 有信号；2ch 时 ch1 恒为 1.000 满量程饱和，会把饱和通道混进来）。
- 播放 **2 声道**。
- 采集通路 amixer（重启即丢，必须固化）：
  ```
  amixer -c 0 cset numid=19 1   # ADC Mode = SingadcL（默认是 DiffadcL，单端麦无信号）
  amixer -c 0 cset numid=21 1   # MICBIAS On
  amixer -c 0 cset numid=22 0   # 左 MIC 取消静音
  amixer -c 0 cset numid=23 0   # 右 MIC 取消静音
  amixer -c 0 cset numid=17 1   # AGC 采样率 48K
  amixer -c 0 cset numid=18 1
  ```
  （上游 `sound_app/说明.md` 里的 `numid=50/46/3` 是 imx6ull 的编号，**在 RV1106 上一律不适用**。）

### 2.4 网络与时间

- WiFi = AIC8800DC (SDIO)，接口 `wlan0` → `uuid.cpp` 的 `wlan*` 匹配可用。
- TLS 需正确时间，defconfig 已有 `BR2_PACKAGE_NTP=y`（需确认板端已同步，否则证书时间校验会失败）。
- 板端**没有 ca-certificates**：curl 默认 `VERIFYPEER=1` → **OTA 请求必然失败**，必须关验证（见 §3.2）。

### 2.5 与板端现有 Python 版小智的关系

`/opt/xiaozhi`（Python 版，已跑通）与本 C++ 版是**两套独立实现**：
- 端口不冲突（Python 版不用 UDP IPC），但 **ALSA `hw:0,0` 独占**，两套绝不能同时运行。
- 建议 C++ 版独立落 `/opt/xiaozhi-linux/`，配置落 `/userdata/xiaozhi-linux/`（与 Python 版 `/userdata/xiaozhi/` 隔离）。

---

## 3. 移植改造点（逐文件）

### 3.1 sound_app：音频参数可配置化（必须改）

统一把硬编码提到 `cfg.h`，默认值按 RV1106 填：

```c
/* sound_app/cfg.h 新增 */
#define CAPTURE_DEVICE  "hw:0,0"
#define CAPTURE_RATE     48000
#define CAPTURE_CHANNELS 1

#define PLAYBACK_DEVICE  "hw:0,0"
#define PLAYBACK_RATE     48000
#define PLAYBACK_CHANNELS 2
```

- `record.cpp:126-129` → 改用上面 3 个宏。
- `aplay.cpp:123-126` → 改用上面 3 个宏。

> 采样率**不需要**改 `opus.cpp`：编码器 `init_opus_encoder(48000, N, 60, 16000, 1)` 会自动把 48k 降到 16k，
> 解码器 `init_opus_decoder(16000, 1, 60, 48000, 2)` 会自动升到 48k 双声道。上游链路天然支持。

### 3.2 control_center：HTTPS 关闭证书校验（必须改）

`http.cpp` 的 `curl_easy_init()` 之后加两行，否则板端无 CA 根证书，激活永远失败：

```c
curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
```
（与 Python 版 `ota.py` / `activation/client.py` 跳验证的做法一致。）

> `websocket_client.cpp` 侧已经不验证，无需改。

### 3.3 control_center：无 GUI 时激活码要能看见（必须改）

`main()` 里激活码只走 `send_stt()` 推给 GUI。RV1106 无 GUI 时等于"看不见验证码，卡在激活循环"。
改为同时打印到 stdout（并写日志文件）：

```c
if (active_code[0]) {
    printf(">>> 激活码: %s  (xiaozhi.me)\n", active_code);
    fflush(stdout);
    ...
}
```

### 3.4 control_center：UUID 持久化 + 从设备ID派生（建议改）

`CFG_FILE` 由 `/etc/xiaozhi.cfg` 改为相对路径 `config/uuid.cfg`（相对当前工作目录 = 安装目录），不在 rootfs 上写绝对路径；目录由 `main()` 启动时 `mkdir("config")` 创建。
**真正避免"刷机变号 / 重复激活"的做法**：UUID 不再随机生成，而是由设备硬件标识确定性派生（`get_device_id()` 优先 SoC `Serial`，回退 MAC → `generate_uuid_from_device_id()`，FNV-1a 哈希）。
这样即使刷机清掉 `/userdata`，同一台设备的 UUID 仍恒定，无需重新激活。配置已存在时仍沿用旧值（兼容此前已在用的随机 UUID）。

### 3.5 Makefile：支持外部传参（**必须改，非可选**）

两个 Makefile 目前把编译器写死为 `${CROSS_COMPILE}g++`，且编译规则不带 `CXXFLAGS/LDFLAGS`。

**实测依据（2026-09-10 用交叉工具链验证）**：
```
$ arm-rockchip830-linux-uclibcgnueabihf-g++ -print-sysroot
.../tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf/sysroot   ← 工具链自带 sysroot

$ arm-rockchip830-linux-uclibcgnueabihf-g++ -I ./ -c aplay.cpp
aplay.cpp:30:10: fatal error: alsa/asoundlib.h: No such file or directory   ← 找不到
```
交叉工具链**自带的 sysroot 里没有 alsa / opus**（那些库在 buildroot 的 sysroot 里）。
→ **不显式传 `--sysroot` 就编不过**，所以 Makefile 必须支持从外部接收编译/链接参数。

改为：

```make
CXX      ?= $(CROSS_COMPILE)g++
CXXFLAGS ?=
LDFLAGS  ?=

%.o : %.cpp
	$(CXX) $(CXXFLAGS) -I ./ -Wp,-MD,.$@.d -g -c -o $@ $<

${app}: $(objs)
	$(CXX) -o $@ $^ $(LDFLAGS)
```

### 3.6 可选：board/application 字段

`control_center.cpp:455-462` 的 `application.name = xiaozhi_linux_100ask`、
`board.type/name = 100ask_*` 可保留（服务端一般不校验），若要区分设备再改成 rv1106。

---

## 4. 构建集成

### 4.0 上游构建方式与实测结果（2026-09-10）

**上游没有顶层构建脚本**，三个子工程各自独立构建（无 CMake、无 autotools、无 CI）：

| 子工程 | 构建方式 | 产物 | 本次 |
|---|---|---|---|
| `sound_app/` | `make CROSS_COMPILE=<前缀>-` | `./sound_app` | ✅ 做 |
| `control_center/` | `make CROSS_COMPILE=<前缀>-` | `./control_center` | ✅ 做 |
| `gui/` | `./build.sh`（cmake + make）或 `Makefile`（**写死 imx6ull 工具链路径**） | `bin/lvgl_xiaozhi` | ❌ 不做 |

特点：
- 两个 Makefile 都**没有 `install` 目标**，也没有部署脚本 → 部署需手工拷贝或使用 buildroot 包。
- `control_center` 的 `json.hpp`（nlohmann/json **3.x**，952KB）随源码放在目录内，参与编译。
- 上游 README 无部署说明，BSP/依赖在各单板的 `xiaozhi-linux-SupportList` 仓库。

**交叉编译逐文件实测**（工具链 gcc 8.3，`--sysroot=<buildroot sysroot>`，`-std=gnu++14`）：

| 文件 | 结果 | 缺什么 |
|---|---|---|
| 工具链 + C++14 + `std::thread` | ✅ 链接通过 | — |
| `sound_app/ipc_udp.cpp` | ✅ | — |
| `sound_app/aplay.cpp` | ✅ | — |
| `sound_app/sound_app.cpp` | ✅ | — |
| `sound_app/record.cpp` | ❌ | `speex/speex_preprocess.h` → **speexdsp** |
| `sound_app/opus.cpp` | ❌ | `speex/speex_resampler.h` → **speexdsp** |
| `control_center/uuid.cpp` | ✅ | — |
| `control_center/ipc_udp.cpp` | ✅ | — |
| `control_center/http.cpp` | ❌ | `curl/curl.h` → **libcurl** |
| `control_center/websocket_client.cpp` | ❌ | `websocketpp/...` → **websocketpp + boost** |
| `control_center/control_center.cpp` | ❌ | `websocketpp/...` → **websocketpp + boost** |
| `json.hpp` 语法检查 | ✅（0.87s，gcc8 下正常） | — |

> **结论**：代码本身无编译障碍；**唯一卡点是 4 个缺失依赖**（speexdsp / libcurl / boost / websocketpp）。
> 这 4 个包装好后即可完整编译链接。

### 4.1 方式 A（推荐，正式集成）：新增 buildroot 包

新增两个文件：

**`buildroot-2024.11.4/package/xiaozhi-linux/Config.in`**
```
config BR2_PACKAGE_XIAOZHI_LINUX
	bool "xiaozhi-linux"
	depends on BR2_INSTALL_LIBSTDCPP
	depends on BR2_TOOLCHAIN_GCC_AT_LEAST_4_8
	select BR2_PACKAGE_ALSA_LIB
	select BR2_PACKAGE_OPUS
	select BR2_PACKAGE_SPEEXDSP
	select BR2_PACKAGE_LIBCURL
	select BR2_PACKAGE_OPENSSL
	select BR2_PACKAGE_WEBSOCKETPP
	select BR2_PACKAGE_BOOST
	help
	  Linux 小智 AI 聊天机器人 (sound_app + control_center) for RV1106.
```

**`buildroot-2024.11.4/package/xiaozhi-linux/xiaozhi-linux.mk`**
```make
XIAOZHI_LINUX_VERSION       = 1.0
XIAOZHI_LINUX_SITE          = $(TOPDIR)/../../../../xiaozhi-linux
XIAOZHI_LINUX_SITE_METHOD   = local
XIAOZHI_LINUX_DEPENDENCIES  = alsa-lib opus speexdsp libcurl openssl websocketpp boost

define XIAOZHI_LINUX_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/sound_app \
		CXX="$(TARGET_CXX)" CXXFLAGS="$(TARGET_CXXFLAGS)" LDFLAGS="$(TARGET_LDFLAGS) -lasound -pthread -lopus -lspeexdsp"
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/control_center \
		CXX="$(TARGET_CXX)" CXXFLAGS="$(TARGET_CXXFLAGS)" LDFLAGS="$(TARGET_LDFLAGS) -lboost_system -lssl -lcrypto -lpthread -lcurl"
endef

define XIAOZHI_LINUX_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/sound_app/sound_app         $(TARGET_DIR)/opt/xiaozhi-linux/sound_app
	$(INSTALL) -D -m 0755 $(@D)/control_center/control_center $(TARGET_DIR)/opt/xiaozhi-linux/control_center
endef

$(eval $(generic-package))
```

并在 `buildroot-2024.11.4/package/Config.in` 中 `source "package/xiaozhi-linux/Config.in"`。

defconfig 追加：
```
BR2_PACKAGE_XIAOZHI_LINUX=y
```
然后：
```
rm -f sysdrv/source/buildroot/buildroot-2024.11.4/.config
./build.sh rootfs
```

### 4.2 方式 B（先跑通再集成）：手工交叉编译

```bash
SDK=/home/song/samba/work/rv1106/rk-sdk/RV1106_IPC_SDK
BR=$SDK/sysdrv/source/buildroot/buildroot-2024.11.4
export PATH=$SDK/tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf/bin:$PATH
export CROSS_COMPILE=arm-rockchip830-linux-uclibcgnueabihf-
export SYSROOT=$BR/output/host/arm-buildroot-linux-uclibcgnueabihf/sysroot

cd $SDK/xiaozhi-linux/sound_app
make CXX="${CROSS_COMPILE}g++" \
     CXXFLAGS="--sysroot=$SYSROOT" \
     LDFLAGS="--sysroot=$SYSROOT -lasound -pthread -lopus -lspeexdsp"

cd ../control_center
make CXX="${CROSS_COMPILE}g++" \
     CXXFLAGS="--sysroot=$SYSROOT" \
     LDFLAGS="--sysroot=$SYSROOT -lboost_system -lssl -lcrypto -lpthread -lcurl"
```
产物 scp 到板子 `/opt/xiaozhi-linux/` 即可验证，不用重编整个 rootfs。

---

## 5. 部署与启动

### 5.1 目录

```
/opt/xiaozhi-linux/sound_app
/opt/xiaozhi-linux/control_center
config/uuid.cfg                          # 首次自动生成（位于安装目录/config 下）
```

### 5.2 启动

**不新增 init 脚本**（`S99xiaozhi-linux` 已验证无需，2026-09-10 从方案中移除）。板上直接拉起即可：

```sh
mkdir -p /opt/xiaozhi-linux/config
cd /opt/xiaozhi-linux
/opt/xiaozhi-linux/control_center >> config/cc.log 2>&1 &
/opt/xiaozhi-linux/sound_app      >> config/sa.log 2>&1 &
```

> 注意：两个进程**不能与 Python 版 `/opt/xiaozhi` 同时跑**，会抢 `hw:0,0`。

### 5.3 板上自测（先于联调）

```sh
# 1) 声卡与通路
aplay -l && arecord -l
# 2) 采集有信号？（看峰值）
arecord -D hw:0,0 -r 48000 -c 1 -f S16_LE -d 3 /tmp/t.wav && aplay -D hw:0,0 /tmp/t.wav
# 3) 时间是否同步（影响 TLS）
date
# 4) 网络
ifconfig wlan0 && ping -c2 api.tenclass.net
```

---

## 6. GUI —— 本次不做

- **本次移植范围不含 GUI**（`xiaozhi-linux/gui/` 整个目录不参与构建、不进 rootfs）。
- 理由：RV1106 IPC 板无显示屏；buildroot 2024.11.4 无 lvgl 包；且本次目标是"视频流并发时不再卡"，GUI 与之无关。
- 无 GUI 时 5678/5679 端口无人接收，`send_device_state()` 往空端口发 UDP，**无害**。
- 激活码因此**必须**打 stdout（见 §3.3），否则无 GUI 时看不到验证码。
- 后续若确有屏幕需求再单独立项：需新增 lvgl v9 包 + freetype + libpng + `lv_conf.h` 适配。

---

## 7. 风险与待确认项

| # | 风险 | 说明 | 应对 |
|---|---|---|---|
| 1 | **boost 编译** | 唯一体量较大的新依赖；uclibc + gcc8 下曾有历史坑 | 只需 header-only asio + boost_system；若失败，改用 §7.1 备选 |
| 2 | **OTA API 版本** | 上游用 `Protocol-Version: 1` 且只识别 `activation.code`；Python 版记忆里是 `ACTIVATION_VERSION=v2`、需要轮询 `/activate` | 先跑一次看 OTA 返回体；若服务端已升级，需照 Python 版补 challenge/code 轮询逻辑 |
| 3 | **采样率/声道** | 上游 16000/2ch/default 在 RV1106 无声 | 已按 §2.3 定死 `hw:0,0`/48000/采集1ch/播放2ch，需板端复核 |
| 4 | **CPU 占用** | 48k→16k 重采样 + Opus 编码在单核 A7 上的实时性 | frame_duration=60ms 比 Python 版 20ms 更省；实测卡顿再考虑降到 48k 直采16k（若驱动支持） |
| 5 | **rootfs 只读** | `/etc/xiaozhi.cfg` 可能不可写 | 已按 §3.4 迁到 `/userdata` |
| 6 | **与 Python 版共存** | 抢 ALSA | 二选一，勿同时启动 |

### 7.1 websocketpp/boost 的备选（若 boost 编译不过）

- **方案 C：`libwebsockets`**（buildroot 有包，C 库，很小）——重写 `websocket_client.cpp`，
  `control_center.cpp` 的 `websocket_send_binary/text/start/set_callbacks` 接口保持不变，改动只落在那一个文件。
- **方案 D：openssl + 自写最小 wss 客户端**（约 300 行，RFC6455 + TLS）零新依赖，但维护成本高。
- 推荐顺序：**A(websocketpp+boost) → C(libwebsockets) → D**。

---

## 8. 执行顺序建议

1. 按 §3 改 4 处源码（cfg.h 参数、curl 关校验、激活码打印、CFG_FILE 路径）+ §3.5 改 Makefile。
2. defconfig 追加 4 个依赖 + `BR2_PACKAGE_XIAOZHI_LINUX=y`，`rm .config`，`./build.sh rootfs`。
3. 烧录后按 §5.3 做声卡/网络/时间自测。
4. 跑 `control_center`，从日志拿到激活码 → xiaozhi.me 激活 → 观察 `hello` / `listen start`。
5. 跑 `sound_app`，说话 → 看服务端是否回 TTS → 喇叭出声。
6. （可选）GUI。

---

## 9. 待确认后才会动的文件清单

**新增**
- `buildroot-2024.11.4/package/xiaozhi-linux/Config.in`
- `buildroot-2024.11.4/package/xiaozhi-linux/xiaozhi-linux.mk`

**修改**
- `xiaozhi-linux/sound_app/cfg.h`（新增设备/采样率/声道宏）
- `xiaozhi-linux/sound_app/record.cpp`（3 行常量）
- `xiaozhi-linux/sound_app/aplay.cpp`（3 行常量）
- `xiaozhi-linux/sound_app/Makefile`（CXX/CXXFLAGS/LDFLAGS 参数化）
- `xiaozhi-linux/control_center/cfg.h`（CFG_FILE 路径）
- `xiaozhi-linux/control_center/http.cpp`（2 行关 TLS 校验）
- `xiaozhi-linux/control_center/control_center.cpp`（激活码打印）
- `xiaozhi-linux/control_center/Makefile`（同上参数化）
- `buildroot-2024.11.4/package/Config.in`（source 新包）
- `buildroot-2024.11.4/configs/geeetech_m2v_defconfig`（追加依赖）

---

## 10. 性能审查：Python 版为什么卡，C++ 版能解决多少

### 10.1 平台硬数据（来自 `log.txt` 内核启动日志，已核实）

```
Memory: 169248K/262144K available ... 8928K reserved, 83968K cma-reserved
rk_dma_heap_cma=66M
cpu cpu0: leakage=15        ← 只有 cpu0
Calibrating delay loop ... 48.00 BogoMIPS
```

- **DDR 256MB，内核可用仅 ~165MB**，其中 **CMA 预留 82MB**（`rk_dma_heap_cma=66M` + 16M CMA）。
- **单核** Cortex-A7（SMP 节点只有 1 个）。
- 板端 `S99swap` 会自动建 **128MB swap 文件** —— 说明这台机器历史上确实吃过内存紧的亏，
  一旦开始换页（eMMC），延迟是毫秒级，**直接表现为"卡死"**。

### 10.2 卡顿场景修正：**视频流打开时**

> 用户澄清（2026-09-10）：卡顿发生在**视频流开启时**，不是小智单独运行时。
> 这改变了归因权重 —— 不是"小智自己太重"，而是**小智与视频流在单核上抢 CPU 和内存**。

RV1106 视频链路（VI → VPSS → VENC → 推流）在**单核 A7** 上的固定开销：
- CMA 预留 **82MB**（`rk_dma_heap_cma=66M` + 16M CMA）被 ISP/编码器独占；
- 编码 + 推流线程持续占用 CPU 与**内存带宽**；
- 可用内存 165MB 再被视频缓冲吃掉一块 → 留给应用的更紧。

在这个前提下叠加 Python 版小智：

| 争抢项 | 后果 |
|---|---|
| **CPU（最关键）** | 单核上 Python 每帧 20ms 周期处理（50 次/秒）与视频编码线程直接抢时间片 → 视频掉帧/卡顿 |
| **GC 停顿** | Python 大数组 GC 造成数十 ms 停顿，**视频流会肉眼可见地卡一下**（这是"周期性卡顿"的典型来源） |
| **内存 / swap** | Python RSS 50-90MB + 视频缓冲逼近上限 → 触发 eMMC swap（128MB）→ 毫秒级延迟，整体变慢 |
| **内存带宽** | numpy 数组搬运与视频 ISP 写 CMA 抢带宽，单核 SoC 上带宽本就紧张 |

**→  Priority：CPU 争抢 > GC 停顿 > 内存/swap。**

### 10.2b 单跑小智时的次要归因（供参考）

Python 版本身：`opt/xiaozhi` 共 **159 个 .py / 27770 行**，依赖
`numpy / aiohttp / textual / websockets / psutil / requests / httpx / openai / opuslib / soxr /
sounddevice / paho / Crypto / machineid / platformdirs`。

- `frame_duration=20ms` → 每秒 50 次重采样+编码+数组搬运+asyncio 调度；
- 两条独立 PortAudio 流（非 duplex），单核上易 xrun；
- numpy 导入 arm32 约 15-25MB，全进程 RSS 估 50-90MB。

### 10.3 C++ 版能解决多少

| 维度 | Python 版 | C++ 版 | 效果 |
|---|---|---|---|
| 进程 RSS | ~50-90MB | `sound_app` ~4-6MB + `control_center` ~10-15MB ≈ **20MB** | **3~4 倍下降，不再触碰 swap** |
| 每帧 CPU | Python 层调度 + 类型转换 | 纯 C：speex 重采样 + libopus | **数量级下降** |
| 帧率 | 20ms → **50 次/秒** | 60ms → **约 17 次/秒** | 处理次数少 3 倍 |
| 音频路径 | PortAudio → ALSA 插件(dmix) | `hw:0,0` 直达驱动，**零插件** | 省一层用户态拷贝 |
| GC 停顿 | 有 | 无 | 消除 |
| 启动 | import numpy 等数十秒 | < 0.1s | 明显 |

**→ 能解决。** 内存从 ~80MB 降到 ~20MB，swap 换页问题消失；CPU 侧降一个数量级，卡顿主因消除。

### 10.4 C++ 版不自动解决、需额外处理的点

1. **sound_app 没有采集门控**：只要 `g_audio_upload_enable=1` 就一直编码上传，**IDLE 时也在跑**；
   而 Python 版只在 `LISTENING` 编码。→ 空闲时 C++ 版 CPU 反而更高。
   **建议**：在 `control_center` 侧加"仅在 `listen start` 后才置 `g_audio_upload_enable=1`"的门控（改 `control_center.cpp` 状态机），
   或让 sound_app 支持"静音则不发包"。
2. **rootfs 其他常驻服务**（nginx / samba4 / openssh / dbus / python 守护）仍占内存。
   若实测内存是瓶颈，应同时在 defconfig 裁掉，而不是只换小智实现。
3. **CMA 82MB** 是内核 cmdline 预留（`rk_dma_heap_cma=66M`）。本板不用摄像头/视频取流时可下调，直接释放几十 MB 给应用。
4. boost / openssl 会让 `control_center` 二进制变大（约 3-5MB），但动态链接下 RSS 增加有限。

### 10.5 动手前先量化（别盲改）

板上执行：

```sh
free -m
grep -E "MemAvailable|SwapTotal|SwapFree" /proc/meminfo
vmstat 1 5                      # 看 si/so 列：非 0 = 正在换页 = 内存确实是瓶颈
ps -eo pid,rss,comm --sort=-rss | head -15
top -b -n1 | head -20           # 看 %id 是否接近 0 = CPU 瓶颈
cat /proc/loadavg
```

判读：
- **`si/so` 非 0** → 真在换页 → 内存是主瓶颈 → C++ 版 + 裁 rootfs 服务双管齐下。
- **CPU `%id` 接近 0 而内存有余** → CPU 单核瓶颈 → C++ 版直接对症（去掉 CPython 每帧开销）。
- 两者都有 → 按顺序处理：先换 C++ 版，再裁服务，最后调 CMA。

---

## 11. 任务清单（本次执行范围）

**本次目标**：用 C++ 版替换 Python 版小智，**解决视频流开启时的卡顿**。
**本次不做**：GUI（LVGL）、显示屏、lvgl 包 —— 见 §6。

### 阶段 0：基线量化（板上，只读，不改任何代码）

| # | 任务 | 操作 | 验收 |
|---|---|---|---|
| 0.1 | 复现基线 | 开启视频流 + 启动 Python 版小智，采集：<br>`vmstat 1 10`（看 si/so）、`top -b -n1`（看 %id、RKMPI 进程 %CPU）、`free -m`、`cat /proc/loadavg` | 拿到一组数字，明确主导瓶颈是 CPU 还是内存 |
| 0.2 | 对照测量 | ① 只开视频流（关小智）② 只开小智（关视频）各测一次 | 得到"视频流单独开销"与"小智单独开销"，量化叠加损失 |
| 0.3 | 记录视频帧率 | 记录当前视频实际帧率/丢帧情况 | 作为阶段 4 的验收基线 |

> 这一步不做完不要动手改代码 —— 否则无法证明改动有效。

### 阶段 1：源码改造（6 项）

| # | 文件 | 改动内容 | 验收 |
|---|---|---|---|
| 1.1 | `sound_app/cfg.h` | 新增 `CAPTURE_DEVICE "hw:0,0"` / `CAPTURE_RATE 48000` / `CAPTURE_CHANNELS 1`、`PLAYBACK_DEVICE "hw:0,0"` / `PLAYBACK_RATE 48000` / `PLAYBACK_CHANNELS 2` | — |
| 1.2 | `sound_app/record.cpp`（:126-129） | 三个硬编码改引用 1.1 的宏 | 板端 `arecord -D hw:0,0 -r 48000 -c 1` 有信号 |
| 1.3 | `sound_app/aplay.cpp`（:123-126） | 三个硬编码改引用 1.1 的宏 | 喇叭出声 |
| 1.4 | `control_center/http.cpp` | `curl_easy_init()` 后加 `CURLOPT_SSL_VERIFYPEER=0L`、`CURLOPT_SSL_VERIFYHOST=0L` | OTA 请求不再报证书错误 |
| 1.5 | `control_center/control_center.cpp` | 激活码 `printf` 到 stdout（+ `fflush`），并写日志 | 无 GUI 时日志能看到激活码 |
| 1.6 | `control_center/cfg.h` + `uuid.cpp`/`control_center.cpp` | `CFG_FILE` 改为 `/userdata/xiaozhi-linux/uuid.cfg`；UUID 改为从设备ID（`/proc/cpuinfo` Serial 或 MAC）确定性派生，刷机后不变、不重复激活 | 同设备 UUID 恒定 |
| 1.7 | 两个 `Makefile` | 参数化 `CXX ?=` / `CXXFLAGS ?=` / `LDFLAGS ?=`，编译与链接规则引用它们 | 能用外部传入的 `--sysroot` 编过 |

### 阶段 2：依赖与构建集成

| # | 任务 | 操作 | 风险/备选 |
|---|---|---|---|
| 2.1 | 加依赖 | `geeetech_m2v_defconfig` 追加 `BR2_PACKAGE_SPEEXDSP=y`、`BR2_PACKAGE_LIBCURL=y`、`BR2_PACKAGE_BOOST=y`、`BR2_PACKAGE_WEBSOCKETPP=y` | boost 是唯一体量大的；编译失败则改 `libwebsockets`（重写 `websocket_client.cpp`，其余不动） |
| 2.2 | 建包 | 新增 `buildroot-2024.11.4/package/xiaozhi-linux/Config.in`（按 §4.1） | — |
| 2.3 | 建包 | 新增 `buildroot-2024.11.4/package/xiaozhi-linux/xiaozhi-linux.mk`（按 §4.1，只编 sound_app + control_center，**不含 gui**） | `SITE = $(TOPDIR)/../../../../xiaozhi-linux`，`SITE_METHOD = local` |
| 2.4 | 挂载 | `package/Config.in` 加 `source "package/xiaozhi-linux/Config.in"` | — |
| 2.5 | 编译 | `rm -f buildroot-2024.11.4/.config` → `./build.sh rootfs` | 必须先删 `.config`；agent 内跑 make 结尾可能被 IDE safe-delete 拦（非项目问题，终端执行即可） |
| 2.1' | **备选（先跑通）** | 按 §4.2 手工交叉编译，scp 到板子验证，跳过整个 rootfs 重编 | 推荐先用这条快速验证，再决定是否做 2.2-2.5 |

### 阶段 3：部署与联调（无头）

| # | 任务 | 操作 | 验收 |
|---|---|---|---|
| 3.1 | 部署 | 二进制放 `/opt/xiaozhi-linux/`，`mkdir -p /opt/xiaozhi-linux/config` | — |
| 3.2 | 音频自检 | `arecord -D hw:0,0 -r 48000 -c 1 -f S16_LE -d 3 /tmp/t.wav` 后 `aplay -D hw:0,0 /tmp/t.wav` | 录放音正常 |
| 3.3 | 启动 | 后台拉起 `control_center`、`sound_app`（**不新增 init 脚本**，见 §5.2） | 两进程存活 |
| 3.4 | 激活 | 从日志取激活码 → xiaozhi.me 激活 | 日志出现 `hello`、`listen start` |
| 3.5 | 对话 | 说话 → 服务端回 TTS → 喇叭出声 | 端到端跑通 |
| 3.6 | 确认停跑 Python 版 | 确保 `/opt/xiaozhi` 未运行（抢 `hw:0,0`） | 无 ALSA 占用冲突 |

### 阶段 4：视频流并发验收（**本次真正的目标**）

| # | 任务 | 操作 | 验收标准 |
|---|---|---|---|
| 4.1 | 复测 | 视频流 + C++ 小智同时开，重复 0.1 的全部指标 | 与 0.1 基线逐项对比 |
| 4.2 | CPU | 看 `%id` 与 RKMPI 进程 %CPU | 小智侧 CPU 占用显著下降，视频线程拿回时间片 |
| 4.3 | 内存 | 看 `free -m` 与 `vmstat` 的 si/so | 小智 RSS ≈ 20MB；**si/so 归零**（不再换页） |
| 4.4 | 视频质量 | 对比 0.3 记录的帧率/丢帧 | 帧率恢复、卡顿消失（GC 停顿消除） |
| 4.5 | 若仍不达标 | 按顺序追加：① 裁 rootfs 常驻服务（nginx / samba4 / openssh / dbus）② 调小 `rk_dma_heap_cma`（不用摄像头取流时）③ 给 sound_app 加采集门控（新增 UDP 控制端口，仅在 listen 期间编码） | — |

### 本次明确不做

- GUI / LVGL / 显示屏（`xiaozhi-linux/gui/` 整体不参与）
- 板端新增任何 init 启动脚本（已验证无需）
- Python 版 `/opt/xiaozhi` 的改造（本次是替换，不是优化；两套并存但不得同时运行）
