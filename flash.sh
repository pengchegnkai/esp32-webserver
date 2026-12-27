#!/bin/bash
# ESP32-S3 USB OTG 烧录脚本
# 使用方法: ./flash.sh [串口设备] [波特率]

set -e

PORT="${1:-/dev/ttyUSB0}"
BAUD="${2:-460800}"
FIRMWARE="esp32-cf-webserver.bin"

echo "🔌 ESP32-S3 USB OTG 烧录脚本"
echo "========================"
echo "串口: $PORT"
echo "波特率: $BAUD"
echo "固件: $FIRMWARE"
echo ""

# 检查固件文件
if [ ! -f "$FIRMWARE" ]; then
    echo "❌ 固件文件不存在: $FIRMWARE"
    echo ""
    echo "下载固件:"
    echo "  wget https://github.com/pengchegnkai/esp32-webserver/releases/download/v1.0/esp32-cf-webserver.bin"
    exit 1
fi

# 检查 esptool
if ! command -v esptool.py &> /dev/null; then
    echo "❌ esptool.py 未安装"
    echo ""
    echo "安装方法:"
    echo "  pip install esptool"
    exit 1
fi

# 检查串口设备
if [ ! -e "$PORT" ]; then
    echo "⚠️  警告: 串口设备 $PORT 不存在"
    echo ""
    echo "可用的串口设备:"
    ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null || echo "  未找到 USB 串口设备"
    echo ""
    read -p "按 Enter 继续烧录（如果设备已连接）..."
fi

echo "🚀 开始烧录..."
echo ""

# 烧录
esptool.py --chip esp32s3 -p "$PORT" -b "$BAUD" write_flash 0x0 "$FIRMWARE"

echo ""
echo "✅ 烧录完成！"
echo ""
echo "📱 下一步:"
echo "  1. 重置设备"
echo "  2. 连接 WiFi: ESP32-Setup"
echo "  3. 访问 http://192.168.4.1 配置网络"
echo ""
echo "🔍 监控串口输出:"
echo "  picocom -b 115200 $PORT"
