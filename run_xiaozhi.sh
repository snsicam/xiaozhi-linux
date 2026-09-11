#!/bin/sh
# ============================================================================
# run_xiaozhi.sh —— 板端运行 xiaozhi（sound_app + control_center）
#
# 用法:
#   ./run_xiaozhi.sh start     # 后台拉起两个进程
#   ./run_xiaozhi.sh stop      # 停止
#   ./run_xiaozhi.sh restart
#   ./run_xiaozhi.sh status    # 查看进程状态
#   ./run_xiaozhi.sh log [秒数] # 看日志；带秒数会自动退出（推荐，避免 Ctrl-C）
#   ./run_xiaozhi.sh mic       # （可选）配置麦克风采集通路
#   ./run_xiaozhi.sh install   # 显示安装来源说明（不复制文件）
#
# 说明:
#   - 本程序已随 rootfs 打包：开发机 build_rv1106.sh install 把产物放进
#     project/cfg/BoardConfig_IPC/overlay/overlay-gt-buildroot-app/opt/xiaozhi，
#     随 ./build.sh rootfs 一起进镜像，板端即 /opt/xiaozhi。
#   - 这是**手动**运行脚本，不是开机自启动脚本；本板不需要 init/S99 脚本。
#   - 与 Python 版 /opt/xiaozhi 互斥：两者不能同时运行，会抢占音频设备 hw:0,0。
#   - 无 GUI：激活码直接打印到日志（<安装目录>/config/cc.log）。
# ============================================================================

INSTALL_DIR=/opt/xiaozhi
# 运行时数据（pid / 日志 / uuid.cfg）统一放在安装目录下的 config/ 子目录，
# 相对当前工作目录，不再依赖 /userdata。
DATA_DIR="$INSTALL_DIR/config"

CC_BIN="$INSTALL_DIR/control_center"
SA_BIN="$INSTALL_DIR/sound_app"
CC_PID="$DATA_DIR/cc.pid"
SA_PID="$DATA_DIR/sa.pid"
CC_LOG="$DATA_DIR/cc.log"
SA_LOG="$DATA_DIR/sa.log"

ensure_dirs() {
    mkdir -p "$DATA_DIR"
}

is_running() {
    [ -f "$1" ] && kill -0 "$(cat "$1")" 2>/dev/null
}

do_start() {
    ensure_dirs
    if is_running "$CC_PID" || is_running "$SA_PID"; then
        echo "已在运行（先执行 $0 stop）"
        return 1
    fi
    # 防止与 Python 版抢音频设备
    if ps | grep -v grep | grep -q "[o]pt/xiaozhi/"; then
        echo "!! 检测到 Python 版小智正在运行，它会抢占 hw:0,0。请先停止它。"
        return 1
    fi

    cd "$INSTALL_DIR" || return 1
    # 麦克风软件增益：板端可用环境变量覆盖，例如 XZ_MIC_GAIN=4 ./run_xiaozhi.sh start
    export XZ_MIC_GAIN="${XZ_MIC_GAIN:-1}"
    # 必须用 setsid：否则进程与当前 shell 同进程组，
    # 退出 log 时的 Ctrl-C 会把它俩一起杀掉（表现为"莫名其妙进程没了"）
    if command -v setsid >/dev/null 2>&1; then
        setsid "$CC_BIN" >> "$CC_LOG" 2>&1 &
        echo $! > "$CC_PID"
        setsid "$SA_BIN" >> "$SA_LOG" 2>&1 &
        echo $! > "$SA_PID"
    else
        nohup "$CC_BIN" >> "$CC_LOG" 2>&1 &
        echo $! > "$CC_PID"
        nohup "$SA_BIN" >> "$SA_LOG" 2>&1 &
        echo $! > "$SA_PID"
    fi
    sleep 1
    echo "control_center pid=$(cat "$CC_PID")  sound_app pid=$(cat "$SA_PID")"
    echo "日志: $CC_LOG / $SA_LOG"
    echo "若首次运行，用 '$0 log' 查看激活码。"
}

do_stop() {
    for p in "$SA_PID" "$CC_PID"; do
        if [ -f "$p" ]; then
            kill "$(cat "$p")" 2>/dev/null && echo "已停止 pid=$(cat "$p")"
            rm -f "$p"
        fi
    done
    # 兜底：按名字清理
    killall -q control_center 2>/dev/null
    killall -q sound_app 2>/dev/null
}

do_status() {
    if is_running "$CC_PID"; then echo "control_center: 运行中 (pid=$(cat "$CC_PID"))"; else echo "control_center: 未运行"; fi
    if is_running "$SA_PID"; then echo "sound_app     : 运行中 (pid=$(cat "$SA_PID"))"; else echo "sound_app     : 未运行"; fi
    echo "--- 内存 ---"
    ps -eo pid,rss,comm 2>/dev/null | grep -E "control_center|sound_app" || true
}

do_log() {
    ensure_dirs
    touch "$CC_LOG" "$SA_LOG"
    # 可带秒数: log 10  -> 看 10 秒后自动退出，避免只能靠 Ctrl-C
    if [ -n "$1" ]; then
        tail -F "$CC_LOG" "$SA_LOG" &
        local t=$!
        sleep "$1"
        kill "$t" 2>/dev/null
        wait "$t" 2>/dev/null
    else
        tail -F "$CC_LOG" "$SA_LOG"
    fi
}

# 可选：麦克风通路配置。
# 说明：多数情况下无需执行（已验证）。仅当确认麦克风无输入时再手动跑一次。
do_mic() {
    echo "配置麦克风采集通路（SingadcL / MICBIAS / 取消静音 / AGC 48K）..."
    amixer -c 0 cset numid=19 1 >/dev/null 2>&1   # ADC Mode = SingadcL（单端驻极体麦）
    amixer -c 0 cset numid=21 1 >/dev/null 2>&1   # MICBIAS On
    amixer -c 0 cset numid=22 0 >/dev/null 2>&1   # 左 MIC 取消静音
    amixer -c 0 cset numid=23 0 >/dev/null 2>&1   # 右 MIC 取消静音
    amixer -c 0 cset numid=17 1 >/dev/null 2>&1   # AGC 采样率 48K
    amixer -c 0 cset numid=18 1 >/dev/null 2>&1
    echo "完成。可用: arecord -D hw:0,0 -r 48000 -c 1 -f S16_LE -d 3 /tmp/t.wav && aplay -D hw:0,0 /tmp/t.wav"
}

# 文本输入：复用 GUI 上行通道（UDP 127.0.0.1:5678），等价于 Python 版 CLI 直接输入文字。
# 可绕过麦克风验证整条链路（协议 + TTS + 喇叭）。
send_text() {
    local msg
    msg=$(printf '{"text":"%s"}' "$1")
    if command -v nc >/dev/null 2>&1; then
        printf '%s' "$msg" | nc -u -w 1 127.0.0.1 5678
    elif command -v python3 >/dev/null 2>&1; then
        MSG="$msg" python3 -c 'import os,socket;socket.socket(socket.AF_INET,socket.SOCK_DGRAM).sendto(os.environ["MSG"].encode(),("127.0.0.1",5678))'
    else
        echo "没有 nc 也没有 python3，无法发送文本"; return 1
    fi
}

do_ask() {
    # ./run_xiaozhi.sh ask 你好        —— 单次发送
    # ./run_xiaozhi.sh ask             —— 交互模式，逐行输入，q 退出
    if [ -n "$1" ]; then
        send_text "$*"
        echo "已发送: $*"
        return 0
    fi
    echo "文本对话模式（q 退出，Ctrl-D 也可）:"
    while IFS= read -r line; do
        [ "$line" = "q" ] && break
        [ -n "$line" ] && send_text "$line"
    done
}

do_install() {
    echo "本程序随 rootfs 一起打包，板端路径: $INSTALL_DIR"
    echo "  来源: buildroot overlay 的 opt/xiaozhi（开发机执行 build_rv1106.sh install 放入）"
    echo "  更新: 在开发机执行 ./build_rv1106.sh install 后重编并烧录 rootfs"
    echo "  临时: 也可直接 scp 二进制覆盖 $INSTALL_DIR/ 下同名文件后 $0 restart"
    echo
    ls -lh "$INSTALL_DIR" 2>/dev/null || echo "（当前 $INSTALL_DIR 不存在）"
}

case "$1" in
    start)   do_start ;;
    stop)    do_stop ;;
    restart) do_stop; sleep 1; do_start ;;
    status)  do_status ;;
    log)     do_log ;;
    mic)     do_mic ;;
    ask)     do_ask "$2" "$3" "$4" "$5" "$6" "$7" "$8" "$9" ;;
    install) do_install ;;
    *)
        echo "用法: $0 {start|stop|restart|status|log|mic|install}"
        exit 1
        ;;
esac
