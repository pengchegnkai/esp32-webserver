#!/bin/bash
# ESP32-S3 N16R8 快速启动脚本

set -e

echo "🚀 ESP32-S3 N16R8 Web Server + Cloudflare Tunnel"
echo ""

# 检查 PlatformIO
if ! command -v pio &> /dev/null; then
    echo "❌ PlatformIO 未安装"
    echo ""
    echo "安装方法："
    echo "  pip install platformio"
    echo ""
    exit 1
fi

echo "✅ PlatformIO: $(pio --version)"
echo ""

# 检查 .env 文件
if [ ! -f .env ]; then
    echo "⚠️  .env 文件不存在"
    echo ""
    echo "请运行："
    echo "  cp .env.example .env"
    echo "  nano .env  # 填入 WiFi 和 Tunnel 配置"
    echo ""
    exit 1
fi

# 加载环境变量
echo "📋 加载环境变量..."
source .env

if [ -z "$WIFI_SSID" ] || [ "$WIFI_SSID" = "your-wifi-ssid" ]; then
    echo "❌ 请先在 .env 中配置 WiFi_SSID 和 WIFI_PASS"
    exit 1
fi

echo "✅ WiFi SSID: $WIFI_SSID"
echo ""

# 构建
echo "🔨 构建固件（ESP32-S3）..."
pio run -e esp32-s3

echo ""
echo "✅ 构建完成"
echo ""

# 烧录
echo "📤 烧录固件到设备..."
echo "   请确保 ESP32-S3 已通过 USB 连接"
echo ""
pio run -e esp32-s3 -t upload

echo ""
echo "📦 上传文件系统..."
pio run -e esp32-s3 -t uploadfs

echo ""
echo "✅ 完成！"
echo ""
echo "📺 监控输出："
echo "   pio device monitor"
echo ""
echo "🌐 访问服务："
echo "   本地: http://<设备IP>"
echo "   公网: 查看串口输出中的 Cloudflare URL"
