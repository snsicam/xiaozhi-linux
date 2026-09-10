# RV1106 移植执行计划

> 项目：`xiaozhi-linux`（C++ 版小智） → RV1106 IPC 板
> 目标平台：RV1106（单核 Cortex-A7 / armv7l / uclibc / gcc 8.3），DDR 256MB（可用 ~165MB，CMA 占 82MB）
> 驱动目标：**解决视频流开启时的卡顿**（Python 版 `/opt/xiaozhi` 与视频编码在单核上抢 CPU + GC 停顿 + 触发 swap）
> 技术方案与实测数据见同目录 `RV1106_PORTING.md`；本文件是**执行计划**。

---

## 1. 范围

**做**

- `sound_app`（ALSA + Opus + speexdsp，音频进程）
- `control_center`（libcurl + websocketpp + OpenSSL，业务进程）
- 交叉编译脚本 `build_rv1106.sh`
- 板端运行脚本 `run_rv1106.sh`
- buildroot 包集成（可选，见 M2 备线）

**不做**

- `gui/`（LVGL）：板无显示屏，buildroot 无 lvgl 包，且与本次目标无关 → **整个目录不参与构建**
- 开机/init 启动脚本：已验证不需要，用 `run_rv1106.sh` 手动拉起
- Python 版 `/opt/xiaozhi` 的改造：本次是**替换**不是优化（两套并存但**严禁同时运行**，抢 `hw:0,0`）

---

## 2. 已完成（前置调研，2026-09-10）

| 项 | 结论 |
|---|---|
| 上游架构 | 三进程 + 本机 UDP IPC（5676/5677 音频上下行，5678/5679 UI） |
| 上游构建 | **无顶层脚本**，三个子工程独立；两个 Makefile 无 install 目标 |
| 编译可行性 | 逐文件实测：5 个文件可编（`ipc_udp`×2 / `aplay` / `sound_app` / `uuid`），**代码本身无障碍** |
| 缺失依赖 | **4 个**：speexdsp、libcurl、boost、websocketpp（`build_rv1106.sh check` 可复现） |
| 关键约束 | 交叉编译**必须**传 `--sysroot=<buildroot sysroot>`（工具链自带 sysroot 无 alsa/opus） |
| 音频适配 | 上游写死 `default`+16000+2ch → 必须改 `hw:0,0` + 48000 + 采集1ch/播放2ch |
| 网络适配 | `http.cpp` 的 curl 未关证书校验 → 板端无 CA，OTA 必失败 |
| 平台数据 | 单核；可用内存 ~165MB；已启用 128MB swap；CMA 82MB（`rk_dma_heap_cma=66M`） |

---

## 3. 交付物

| 文件 | 作用 |
|---|---|
| `xiaozhi-linux/build_rv1106.sh` | 开发机交叉编译脚本（check / all / 单编 / clean） |
| `xiaozhi-linux/run_rv1106.sh` | 板端运行脚本（start / stop / restart / status / log / mic / install） |
| `xiaozhi-linux/RV1106_PORTING.md` | 技术方案与实测数据（本计划的依据） |
| `xiaozhi-linux/RV1106_PLAN.md` | 本执行计划 |
| `buildroot-2024.11.4/package/xiaozhi-linux/` | buildroot 包（M2 备线，可选） |

---

## 4. 里程碑

### M0 · 基线量化（板上，不改代码）

| 任务 | 操作 | 产出/验收 |
|---|---|---|
| M0.1 复现基线 | 开视频流 + Python 小智，采集 `vmstat 1 10`（si/so）、`top -b -n1`（%id、RKMPI %CPU）、`free -m`、`cat /proc/loadavg` | 一组数字，判定主导瓶颈 |
| M0.2 对照测量 | ① 只开视频 ② 只开小智 各测一次 | 量化"叠加损失" |
| M0.3 记录帧率 | 记录当前视频帧率/丢帧 | M4 的验收基线 |

> **M0 不做完不进入 M1** —— 否则无法证明改动有效。
> **阻塞关系**：M0 可与 M1/M2 并行（M0 在板上，M1/M2 在开发机）。

### M1 · 依赖就绪

| 任务 | 操作 | 验收 |
|---|---|---|
| M1.1 加依赖 | `geeetech_m2v_defconfig` 追加：<br>`BR2_PACKAGE_SPEEXDSP=y`<br>`BR2_PACKAGE_LIBCURL=y`<br>`BR2_PACKAGE_BOOST=y`<br>`BR2_PACKAGE_WEBSOCKETPP=y` | defconfig 更新 |
| M1.2 重建 | `rm -f buildroot-2024.11.4/.config` → `./build.sh rootfs` | 编译通过 |
| M1.3 验证 | `./build_rv1106.sh check` | 输出"全部就绪，可以编译" |

> **注意**：改 defconfig 后**必须**删 `.config`（build.sh 仅在缺 `.config` 时重新生成）。
> **风险**：boost 是唯一体量大的包，若编译失败 → 备用方案见 §6 R1。

### M2 · 源码改造 + 编译通过

| 任务 | 文件 | 改动 |
|---|---|---|
| M2.1 | `sound_app/cfg.h` | 新增 `CAPTURE_DEVICE "hw:0,0"` / `CAPTURE_RATE 48000` / `CAPTURE_CHANNELS 1`、`PLAYBACK_DEVICE "hw:0,0"` / `PLAYBACK_RATE 48000` / `PLAYBACK_CHANNELS 2` |
| M2.2 | `sound_app/record.cpp`（:126-129） | 引用 M2.1 宏 |
| M2.3 | `sound_app/aplay.cpp`（:123-126） | 引用 M2.1 宏 |
| M2.4 | `control_center/http.cpp` | `curl_easy_init()` 后加 `CURLOPT_SSL_VERIFYPEER=0L` + `CURLOPT_SSL_VERIFYHOST=0L` |
| M2.5 | `control_center/control_center.cpp` | 激活码 `printf` 到 stdout（无 GUI 时唯一可见途径） |
| M2.6 | `control_center/cfg.h` | `CFG_FILE` → `/userdata/xiaozhi-linux/uuid.cfg` |
| M2.7 | 编译 | `./build_rv1106.sh` |

**验收**：`build/sound_app` 与 `build/control_center` 生成；`file` 显示为 ARM 32-bit 可执行。

**M2 备线（可选）**：若要做正式 rootfs 集成，再新建 `package/xiaozhi-linux/`（Config.in + .mk，只含两个进程，不含 gui）并挂 `package/Config.in`。
手工 scp 部署已能闭环验证，备线可延后。

### M3 · 部署与联调（无头）

| 任务 | 操作 | 验收 |
|---|---|---|
| M3.1 部署 | scp 两个二进制到板子 → `./run_rv1106.sh install` | `/opt/xiaozhi-linux/` 就位 |
| M3.2 音频自检 | `arecord -D hw:0,0 -r 48000 -c 1 -f S16_LE -d 3 /tmp/t.wav` → `aplay -D hw:0,0 /tmp/t.wav`；无声则 `./run_rv1106.sh mic` | 录放音正常 |
| M3.3 启动 | `./run_rv1106.sh start`（**确认 Python 版已停**） | `status` 显示两进程运行 |
| M3.4 激活 | `./run_rv1106.sh log` 取激活码 → xiaozhi.me 激活 | 日志出现 `hello` / `listen start` |
| M3.5 对话 | 说话 → 服务端回 TTS → 喇叭出声 | 端到端跑通 |
| M3.6 资源基线 | 记录此时小智两进程 RSS 与 CPU | 与 Python 版对照 |

### M4 · 视频流并发验收（**本次真正的目标**）

| 任务 | 操作 | 验收标准 |
|---|---|---|
| M4.1 | 视频流 + C++ 小智同时开，重复 M0.1 全部指标 | 与 M0 基线逐项对比 |
| M4.2 | 观察 `%id` 与视频进程 %CPU | 视频线程拿回时间片 |
| M4.3 | 观察 `free -m`、`vmstat` si/so | 小智 RSS ≈ 20MB；**si/so 归零**（不再换页） |
| M4.4 | 对比 M0.3 帧率/丢帧 | 卡顿消失、帧率恢复 |
| M4.5（若未达标） | 按顺序追加优化，见 §6 | — |

### M5 · 收尾（可选）

- 裁 rootfs 常驻服务（nginx / samba4 / openssh / dbus）
- 调小 `rk_dma_heap_cma`（不取流时）
- 给 sound_app 加采集门控（新增 UDP 控制端口，仅在 listen 期间编码）
- 决定是否做 M2 备线（buildroot 包）

---

## 5. 脚本用法

### 开发机：编译

```bash
cd RV1106_IPC_SDK/xiaozhi-linux

./build_rv1106.sh check      # 查工具链与依赖（当前会报缺 4 个包，并给出 defconfig 修复提示）
./build_rv1106.sh            # 编两个程序 → build/sound_app、build/control_center
./build_rv1106.sh sound_app  # 只编音频进程
./build_rv1106.sh clean

BUILD_OPT=-Os ./build_rv1106.sh   # 可选：改用 -Os 省空间
```

### 板端：运行

```sh
/opt/xiaozhi-linux/run_rv1106.sh start     # 后台拉起（自动拒绝与 Python 版并存）
/opt/xiaozhi-linux/run_rv1106.sh log       # 看日志，首次运行从中取激活码
/opt/xiaozhi-linux/run_rv1106.sh status    # 进程状态 + RSS
/opt/xiaozhi-linux/run_rv1106.sh mic       # 可选：麦克风通路配置（默认无需执行）
/opt/xiaozhi-linux/run_rv1106.sh stop
```

---

## 6. 风险与应对

| # | 风险 | 概率 | 应对 |
|---|---|---|---|
| R1 | **boost 编译失败 / 耗时过长** | 中 | 只用到 header-only asio + boost_system；失败则改 `libwebsockets`（buildroot 有包，只需重写 `websocket_client.cpp`，其余不动），或自写最小 wss 客户端 |
| R2 | **OTA API 版本** | 中 | 上游用 `Protocol-Version: 1` 且只识别 `activation.code`；Python 版记忆中是 v2 轮询 `/activate`。先跑一次看 OTA 返回体，不一致则照 Python 版补逻辑 |
| R3 | **音频参数不对** | 中 | 板端 `arecord/aplay` 先验证；`run_rv1106.sh mic` 兜底 |
| R4 | **M4 不达标** | 中 | 顺序追加：裁服务 → 调 CMA → 加采集门控 |
| R5 | **rootfs 重编失败** | 低 | 备线：手工交叉编译 + scp，跳过整编 |
| R6 | 与 Python 版冲突 | 低 | `run_rv1106.sh start` 已内置检测并拒绝启动 |

---

## 7. 回滚

- 本方案**不修改** Python 版 `/opt/xiaozhi`；C++ 版独立落在 `/opt/xiaozhi-linux/`。
- 回滚 = `run_rv1106.sh stop` + 删除 `/opt/xiaozhi-linux`、`/userdata/xiaozhi-linux`；rootfs 侧删除 `package/xiaozhi-linux/` 与 defconfig 新增项后重编。
- 源码改动集中在 `xiaozhi-linux/`（已在 git 中，可直接 `git checkout`）。

---

## 8. 关键提醒（踩过的坑）

1. 改 defconfig 后**必须** `rm -f buildroot-2024.11.4/.config`，否则不生效。
2. buildroot sysroot 路径是 `output/host/**arm-buildroot-**linux-uclibcgnueabihf/sysroot`（不是 arm-rockchip）。
3. 交叉编译**必须**带 `--sysroot`（工具链自带 sysroot 里没有 alsa/opus）。
4. `make python-numpy-dirclean` 不删 `.stamp_patched` —— 同类问题：改包后须 `rm -rf output/build/<pkg>-<ver>`。
5. 排查"麦克风没声音"先看日志有没有进入 LISTENING，别先查 ALSA。
6. 板端只有 `.pyc` 时热修无效 —— 那是 Python 版的问题，C++ 版无此坑。
