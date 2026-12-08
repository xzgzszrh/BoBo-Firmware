#!/usr/bin/env bash
# ==============================================================================
# BoBoOS Metalio E-Ink 4 极速智能烧录脚本
# 支持：
#   1. 自动检测与等待串口连接 (无需手动查找 /dev/cu.usbmodem* 端口)
#   2. 增量极速烧录 (app 模式，仅写 0x10000 应用分区，几秒内完成)
#   3. 全量出厂镜像烧录 (factory 模式，写入 0x0 完整镜像)
#   4. 烧录后可选直连串口监视器 (monitor 模式)
# ==============================================================================

set -e

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$DIR"

ENV_NAME="metalio_eink4"
BUILD_DIR="$DIR/.pio/build/$ENV_NAME"
APP_BIN="$BUILD_DIR/firmware.bin"
FACTORY_BIN="$BUILD_DIR/firmware.factory.bin"

echo "=================================================="
echo "   BoBoOS Metalio E-Ink 4 极速烧录助手"
echo "=================================================="

# 1. 检查固件是否存在，如果不存在则自动先编译
if [ ! -f "$APP_BIN" ]; then
    echo "⚙️ 未检测到已编译固件，正在为您编译 $ENV_NAME..."
    pio run -e "$ENV_NAME"
fi

# 2. 自动探测端口函数
detect_port() {
    # 查找常见的 ESP32-S3 / USB-CDC 串口
    ls /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* 2>/dev/null | head -n 1
}

PORT=$(detect_port)

if [ -z "$PORT" ]; then
    echo ""
    echo "⏳ 未检测到连接的设备，正在等待设备插入 USB..."
    echo "   👉 请使用 Type-C 数据线连接 BoBo 设备并开机"
    echo "   👉 若处于深度休眠或无法识别，可按一下 RST/电源键，或按住 BOOT 键再按一下 RST 键进入下载模式"
    while [ -z "$PORT" ]; do
        sleep 1
        PORT=$(detect_port)
    done
fi

echo "✅ 成功识别设备端口: $PORT"
echo ""

# 3. 确定烧录模式
# 参数1: app (默认增量) | factory (全量) | pio (标准)
MODE="${1:-app}"
WANT_MONITOR=0

if [ "$1" = "monitor" ] || [ "$2" = "monitor" ]; then
    WANT_MONITOR=1
    if [ "$1" = "monitor" ]; then
        MODE="app"
    fi
fi

ESPTOOL_BIN="esptool"
if ! command -v esptool >/dev/null 2>&1; then
    if command -v esptool.py >/dev/null 2>&1; then
        ESPTOOL_BIN="esptool.py"
    else
        ESPTOOL_BIN="python3 -m esptool"
    fi
fi

case "$MODE" in
    app)
        echo "⚡ [模式: 增量极速烧录] 仅烧录应用分区 @ 0x10000 (~5.5MB)..."
        $ESPTOOL_BIN --chip esp32s3 -p "$PORT" -b 2000000 --before default_reset --after hard_reset write_flash -z 0x10000 "$APP_BIN" || \
        $ESPTOOL_BIN --chip esp32s3 -p "$PORT" -b 921600 --before default_reset --after hard_reset write_flash -z 0x10000 "$APP_BIN"
        ;;
    factory|all)
        echo "📦 [模式: 完整安装] 写入程序和分区，保留 NVS..."
        if [ -f "$FACTORY_BIN" ]; then
            python3 - "$FACTORY_BIN" "$BUILD_DIR/boot_app0.bin" <<'PY'
import sys
from pathlib import Path
with Path(sys.argv[1]).open('rb') as f:
    f.seek(0xe000)
    data = f.read(0x2000)
if len(data) != 0x2000:
    raise SystemExit('Incomplete factory image')
Path(sys.argv[2]).write_bytes(data)
PY
            IMAGES=(0x0 "$BUILD_DIR/bootloader.bin" 0x8000 "$BUILD_DIR/partitions.bin"
                    0xe000 "$BUILD_DIR/boot_app0.bin" 0x10000 "$APP_BIN")
            $ESPTOOL_BIN --chip esp32s3 -p "$PORT" -b 2000000 --before default_reset --after hard_reset write_flash -z "${IMAGES[@]}" || \
            $ESPTOOL_BIN --chip esp32s3 -p "$PORT" -b 921600 --before default_reset --after hard_reset write_flash -z "${IMAGES[@]}"
        else
            pio run -e "$ENV_NAME" -t upload --upload-port "$PORT"
        fi
        ;;
    pio)
        echo "🔧 [模式: PlatformIO 标准烧录]..."
        pio run -e "$ENV_NAME" -t upload --upload-port "$PORT"
        ;;
    *)
        echo "❌ 未知模式: $MODE"
        echo "用法: $0 [app | factory | pio] [monitor]"
        echo "示例:"
        echo "  $0                # 极速增量烧录 (推荐日常开发)"
        echo "  $0 monitor        # 极速增量烧录并自动打开串口日志"
        echo "  $0 factory        # 全量出厂镜像烧录"
        echo "  $0 pio            # 使用 PlatformIO 原生命令烧录"
        exit 1
        ;;
esac

echo ""
echo "🎉 烧录完成！BoBo 设备正在启动..."

# 4. 自动连接串口日志
if [ "$WANT_MONITOR" -eq 1 ]; then
    echo "🔍 正在启动串口监视器 (115200)..."
    sleep 1
    pio device monitor -p "$PORT" -b 115200
fi
