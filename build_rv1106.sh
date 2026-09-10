#!/bin/bash
# ============================================================================
# build_rv1106.sh —— 交叉编译 xiaozhi-linux（sound_app + control_center）到 RV1106
#
# 用法:
#   ./build_rv1106.sh                # 编译两个程序（默认）
#   ./build_rv1106.sh sound_app      # 只编译音频进程
#   ./build_rv1106.sh control_center # 只编译业务进程
#   ./build_rv1106.sh check          # 只检查工具链与依赖，不编译
#   ./build_rv1106.sh install        # 把产物装进 buildroot overlay（随 rootfs 打包）
#   ./build_rv1106.sh clean          # 清理产物
#
# 可选环境变量:
#   BUILD_OPT=-Os     # 优化级别，默认 -O2
#   BUILD_JOBS=4      # 并行编译数，默认 nproc
#
# 产物: ./build/sound_app  ./build/control_center
#
# 注意: 本脚本直接调用交叉编译器，不依赖上游各目录的 Makefile
#       （上游 Makefile 不支持传 --sysroot，见 RV1106_PORTING.md §3.5）。
# ============================================================================

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

BR_DIR="$SDK_ROOT/sysdrv/source/buildroot/buildroot-2024.11.4"
TC_BIN="$SDK_ROOT/tools/linux/toolchain/arm-rockchip830-linux-uclibcgnueabihf/bin"
TC_PREFIX="$TC_BIN/arm-rockchip830-linux-uclibcgnueabihf-"
SYSROOT="$BR_DIR/output/host/arm-buildroot-linux-uclibcgnueabihf/sysroot"

OUT_DIR="$SCRIPT_DIR/build"
OBJ_DIR="$OUT_DIR/obj"

# 安装目录 = buildroot overlay 源目录（会随 rootfs 一起打包进镜像）
# 与 Python 版 /opt/xiaozhi 同一层：overlay/opt/xiaozhi-linux -> 板端 /opt/xiaozhi-linux
OVERLAY_DIR="$SDK_ROOT/project/cfg/BoardConfig_IPC/overlay/overlay-geeetech-buildroot-app/opt/xiaozhi-linux"

CXX="${TC_PREFIX}g++"
STRIP="${TC_PREFIX}strip"
# 必须用 C++17：control_center/http.cpp 用了结构化绑定
# (for (const auto& [key, value] : headerJson.items()))，上游 gui/CMakeLists.txt 也是 C++17
STD="gnu++17"
OPT="${BUILD_OPT:--O2}"
JOBS="${BUILD_JOBS:-$(nproc 2>/dev/null || echo 4)}"

# 源文件与链接库（与上游 Makefile 的 objs 保持一致）
SA_SRCS="sound_app.cpp aplay.cpp record.cpp opus.cpp ipc_udp.cpp"
SA_LIBS="-lasound -pthread -lopus -lspeexdsp"
CC_SRCS="control_center.cpp websocket_client.cpp ipc_udp.cpp http.cpp uuid.cpp"
CC_LIBS="-lboost_system -lssl -lcrypto -lpthread -lcurl"

# 需要的头文件 -> 对应的 buildroot 包（defconfig 项）
DEP_HEADERS_SA="opus/opus.h:OPUS alsa/asoundlib.h:ALSA_LIB \
speex/speex_resampler.h:SPEEXDSP speex/speex_preprocess.h:SPEEXDSP"
DEP_HEADERS_CC="curl/curl.h:LIBCURL websocketpp/client.hpp:WEBSOCKETPP \
boost/asio.hpp:BOOST openssl/ssl.h:OPENSSL"

msg()  { echo "==> $*"; }
err()  { echo "!!  $*" >&2; }
die()  { err "$*"; exit 1; }

# ---------------------------------------------------------------- 环境检查
check_env() {
    [ -x "${CXX}" ]   || die "找不到交叉编译器: ${CXX}
   请确认 SDK 路径正确: $SDK_ROOT"
    [ -d "$SYSROOT" ] || die "找不到 buildroot sysroot: $SYSROOT
   请先至少编译过一次 rootfs（./build.sh rootfs）"
    echo "  工具链 : ${CXX}"
    echo "  sysroot: $SYSROOT"
}

# 检查某一组依赖头文件是否齐全，缺失则提示要加的 defconfig 项
check_deps() {
    local label="$1" deps="$2" missing=0 pkg_list=""
    for item in $deps; do
        local hdr="${item%%:*}" pkg="${item##*:}"
        if [ ! -e "$SYSROOT/usr/include/$hdr" ]; then
            err "[$label] 缺头文件: $hdr"
            case " $pkg_list " in *" $pkg "*) ;; *) pkg_list="$pkg_list $pkg";; esac
            missing=1
        fi
    done
    if [ "$missing" = 1 ]; then
        echo
        echo "  请在 sysdrv/source/buildroot/buildroot-2024.11.4/configs/geeetech_m2v_defconfig 追加："
        for p in $pkg_list; do echo "    BR2_PACKAGE_${p}=y"; done
        echo "  然后执行："
        echo "    rm -f sysdrv/source/buildroot/buildroot-2024.11.4/.config"
        echo "    ./build.sh rootfs"
        return 1
    fi
    echo "  [$label] 依赖齐全"
    return 0
}

# ---------------------------------------------------------------- 编译
build_target() {
    local name="$1" libs="$2"; shift 2
    local srcs="$*"
    local objs="" pids=() s o p

    # 必须清空旧的 .o：否则编译失败时会拿上次的 .o 链接出一个"看起来成功"的二进制
    rm -rf "$OBJ_DIR/$name"
    mkdir -p "$OBJ_DIR/$name"
    msg "编译 $name"

    for s in $srcs; do
        o="$OBJ_DIR/$name/${s%.cpp}.o"
        objs="$objs $o"
        echo "  CC  $s"
        # -Wno-psabi: 屏蔽 ARM 上 GCC 7.1 参数传递 ABI 变更的无害 note
        #             （boost.asio / nlohmann json 模板会刷屏几百行，看着像报错）
        "$CXX" --sysroot="$SYSROOT" -std="$STD" $OPT -Wno-psabi \
            -I "$SCRIPT_DIR/$name" -c -o "$o" "$SCRIPT_DIR/$name/$s" &
        pids+=($!)
        # 达到并发上限就回收一个，并检查其退出码
        if [ "${#pids[@]}" -ge "$JOBS" ]; then
            wait "${pids[0]}" || die "编译失败: $name（详见上方错误）"
            pids=("${pids[@]:1}")
        fi
    done
    # 回收剩余任务并检查退出码（后台任务的失败不会被 set -e 捕获，必须显式 wait）
    for p in "${pids[@]:-}"; do
        [ -n "$p" ] && { wait "$p" || die "编译失败: $name（详见上方错误）"; }
    done

    # 链接前确认所有目标文件都已生成
    for o in $objs; do
        [ -f "$o" ] || die "缺少目标文件: $o"
    done

    msg "链接 $name"
    "$CXX" --sysroot="$SYSROOT" -o "$OUT_DIR/$name" $objs $libs
    "$STRIP" "$OUT_DIR/$name"
    echo "  -> $OUT_DIR/$name  ($(du -h "$OUT_DIR/$name" | cut -f1))"
}

cmd_clean() {
    rm -rf "$OUT_DIR"
    echo "已清理 $OUT_DIR"
}

cmd_check() {
    msg "检查环境"
    check_env
    msg "检查依赖"
    local rc=0
    check_deps sound_app     "$DEP_HEADERS_SA" || rc=1
    check_deps control_center "$DEP_HEADERS_CC" || rc=1
    [ $rc -eq 0 ] && echo "全部就绪，可以编译。" || exit 1
}

# 把产物装进 overlay，随 rootfs 一起打包（不需要手动 scp 到板子）
cmd_install() {
    local n=0
    for b in sound_app control_center; do
        if [ -f "$OUT_DIR/$b" ]; then n=$((n+1)); else err "缺少产物: $OUT_DIR/$b"; fi
    done
    [ $n -eq 2 ] || die "请先执行 $0 完成编译"

    local parent="$(dirname "$OVERLAY_DIR")"
    [ -d "$parent" ] || die "overlay 目录不存在: $parent
   请确认 SDK 结构: project/cfg/BoardConfig_IPC/overlay/overlay-geeetech-buildroot-app/opt"

    mkdir -p "$OVERLAY_DIR"
    cp "$OUT_DIR/sound_app"      "$OVERLAY_DIR/"
    cp "$OUT_DIR/control_center" "$OVERLAY_DIR/"
    cp "$SCRIPT_DIR/run_rv1106.sh" "$OVERLAY_DIR/"
    chmod 755 "$OVERLAY_DIR/sound_app" "$OVERLAY_DIR/control_center" "$OVERLAY_DIR/run_rv1106.sh"

    msg "已安装到 overlay"
    ls -lh "$OVERLAY_DIR"
    echo
    echo "  下一步: 重新打包 rootfs，烧录后板端即为 /opt/xiaozhi-linux"
    echo "    rm -f sysdrv/source/buildroot/buildroot-2024.11.4/.config"
    echo "    ./build.sh rootfs"
}

# ---------------------------------------------------------------- 主流程
mkdir -p "$OUT_DIR"
case "${1:-all}" in
    check)
        cmd_check
        ;;
    install)
        cmd_install
        ;;
    clean)
        cmd_clean
        ;;
    sound_app)
        check_env
        check_deps sound_app "$DEP_HEADERS_SA"
        build_target sound_app "$SA_LIBS" $SA_SRCS
        ;;
    control_center)
        check_env
        check_deps control_center "$DEP_HEADERS_CC"
        build_target control_center "$CC_LIBS" $CC_SRCS
        ;;
    all|"")
        check_env
        rc=0
        check_deps sound_app      "$DEP_HEADERS_SA" || rc=1
        check_deps control_center "$DEP_HEADERS_CC" || rc=1
        [ $rc -eq 0 ] || die "有依赖缺失，先按上面提示补包后重试（或先单独编译已满足的那个）"
        build_target sound_app      "$SA_LIBS" $SA_SRCS
        build_target control_center "$CC_LIBS" $CC_SRCS
        msg "完成"
        ls -lh "$OUT_DIR"/sound_app "$OUT_DIR"/control_center
        ;;
    *)
        echo "用法: $0 [all|sound_app|control_center|check|install|clean]"
        exit 1
        ;;
esac
