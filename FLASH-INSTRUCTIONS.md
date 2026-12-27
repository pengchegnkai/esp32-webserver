# ESP32-S3 OTG USB 烧录指南

## 方法 1：使用 Espressif Flash Download Tool（Windows/Mac/Linux GUI）

### 下载工具
- **Windows/Mac**: https://github.com/espressif/esptool-js/releases
- **在线版本**: https://espressif.github.io/esptool-js/

### 烧录步骤

1. **下载固件**
   - 访问: https://github.com/pengchegnkai/esp32-webserver/actions/runs/52136137466
   - 下载 `esp32-s3-firmware` artifact
   - 解压获得 `esp32-cf-webserver.bin`

2. **连接设备**
   - 用 USB-C 线连接 ESP32-S3 的 OTG 接口到电脑
   - 设备应显示为 USB 串行设备（无需驱动，Windows 可能需要 CH340/CP210x 驱动）

3. **进入下载模式**（如果自动烧录失败）
   - 按住 BOOT 按钮
   - 短按 RESET 按钮
   - 松开 BOOT 按钮
   - 设备进入下载模式

4. **使用在线工具烧录**
   - 访问: https://espressif.github.io/esptool-js/
   - 点击 "Connect" 选择串口
   - 地址 `0x0` 添加文件: `esp32-cf-webserver.bin`
   - 点击 "Flash" 开始烧录

5. **或使用桌面工具**
   - 下载 Espressif Flash Download Tool
   - 添加 `esp32-cf-webserver.bin`，地址 `0x0`
   - 波特率选择 `115200` 或更高
   - 点击 "START" 开始烧录

---

## 方法 2：使用 Python esptool（Linux/Mac/WSL）

### 安装 esptool
```bash
# Ubuntu/Debian
sudo apt install python3-pip
pip3 install esptool

# macOS
brew install esptool

# Windows (使用 WSL 或 Git Bash)
pip install esptool
```

### 烧录命令
```bash
# 1. 下载固件
wget https://github.com/pengchegnkai/esp32-webserver/releases/download/v1.0/esp32-cf-webserver.bin

# 2. 查找串口号
ls /dev/ttyUSB* /dev/ttyACM*  # Linux
ls /dev/cu.usbserial-* /dev/cu.usbmodem-*  # macOS

# 3. 烧录（替换 /dev/ttyUSB0 为实际串口号）
esptool.py --chip esp32s3 -p /dev/ttyUSB0 -b 460800 write_flash 0x0 esp32-cf-webserver.bin

# 4. 如果烧录失败，尝试降低波特率
esptool.py --chip esp32s3 -p /dev/ttyUSB0 -b 115200 write_flash 0x0 esp32-cf-webserver.bin
```

---

## 方法 3：使用 Arduino IDE

### 安装 ESP32 板支持
1. 打开 Arduino IDE
2. Preferences → Additional Board Manager URLs 添加:
   ```
   https://raw.githubusercontent.com/espressif/arduino-esp32/package_esp32_index.json
   ```
3. Boards Manager → 搜索 "esp32" → 安装 "esp32 by Espressif Systems"

### 烧录步骤
1. 打开 Arduino IDE
2. Tools → Board → ESP32 Arduino → "ESP32S3 Dev Module"
3. Tools → Port → 选择对应的串口
4. Tools → Upload Speed → "921600"
5. 使用 "ESP32SketchUpload" 工具或第三方 esptool 集成

---

## 方法 4：使用 PlatformIO（跨平台 CLI）

### 安装 PlatformIO
```bash
# Linux/Mac
pip install platformio

# Windows
# 下载 PlatformIO IDE: https://platformio.org/install/ide
```

### 创建烧录项目
```bash
mkdir esp32-flash && cd esp32-flash
cat > platformio.ini <<EOF
[env:esp32-s3]
platform = espressif32
board = esp32-s3-devkitc-1
framework = espidf
upload_port = /dev/ttyUSB0  # 修改为实际串口号
upload_speed = 460800
EOF

# 下载固件到项目目录
wget https://github.com/pengchegnkai/esp32-webserver/releases/download/v1.0/esp32-cf-webserver.bin

# 使用 esptool 烧录
pio run -t exec -- -c "esptool.py --chip esp32s3 write_flash 0x0 esp32-cf-webserver.bin"
```

---

## 故障排除

### 问题 1：找不到串口设备
**解决方案**:
- Linux: `sudo modprobe ch341` 或 `sudo modprobe cp210x`
- Windows: 安装 CH340 或 CP210x 驱动
- 检查 USB 线是否支持数据传输（有些线只充电）

### 问题 2：权限不足（Linux）
```bash
sudo usermod -a -G dialout $USER
# 注销重新登录
# 或临时使用:
sudo esptool.py --chip esp32s3 -p /dev/ttyUSB0 write_flash 0x0 esp32-cf-webserver.bin
```

### 问题 3：烧录失败或超时
**解决方案**:
1. 降低波特率: `-b 115200`
2. 手动进入下载模式:
   - 按住 BOOT
   - 短按 RESET
   - 松开 BOOT
3. 检查 USB 线质量（使用短的高质量线）
4. 尝试不同的 USB 端口

### 问题 4：设备无法启动
**解决方案**:
1. 擦除 flash: `esptool.py --chip esp32s3 -p /dev/ttyUSB0 erase_flash`
2. 重新烧录
3. 检查电源供应（USB 端口可能供电不足，使用外部电源）

---

## 烧录后配置

1. **连接 WiFi 热点**
   - 名称: `ESP32-Setup`
   - 密码: 无（开放热点）

2. **访问配置页面**
   - 浏览器打开: `http://192.168.4.1`
   - 填写 WiFi 名称和密码
   - 粘贴 Cloudflare Tunnel Token:
     ```
     eyJhIjoiNzY3ZGQ1OGIxYTAyMGUwZDY3Zjk1MTFkNDRkYWE3M2YiLCJ0IjoiNWY2NmQ1MDItNmQyNi00NTQwLWE2ZGEtNzZlODg1NTUxZDUxIiwicyI6Ik5XUXhZekprWW1RdE9HUmtOUzAwTVRCaUxXRXdNVE10TldZeE5EQmtOV1F5WkdOaCJ9
     ```
   - 点击保存，设备自动重启

3. **验证连接**
   - 设备重启后连接到你的 WiFi
   - 通过 Cloudflare Tunnel 访问公网 URL

---

## 快速参考命令

```bash
# 擦除 flash
esptool.py --chip esp32s3 -p /dev/ttyUSB0 erase_flash

# 烧录固件
esptool.py --chip esp32s3 -p /dev/ttyUSB0 -b 460800 write_flash 0x0 esp32-cf-webserver.bin

# 监控串口输出
picocom -b 115200 /dev/ttyUSB0
# 或
screen /dev/ttyUSB0 115200
# 或
minicom -b 115200 -o -D /dev/ttyUSB0
```

---

## 推荐工具下载链接

- **esptool-js (在线)**: https://espressif.github.io/esptool-js/
- **Espressif Flash Download Tool**: https://github.com/espressif/esptool-js/releases
- **ESP32 Flash Download Tool (Windows)**: https://www.espressif.com/en/support/download/other-tools
- **Arduino IDE**: https://www.arduino.cc/en/Main/downloads
- **PlatformIO**: https://platformio.org/install

选择适合你操作系统的方法进行烧录。推荐 Windows/Mac 用户使用在线工具 esptool-js，Linux 用户使用 esptool CLI。