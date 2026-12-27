# ESP32-S3 快速烧录指南

## 推荐方案：使用电脑烧录（最简单可靠）

### Windows/Mac 用户

1. **下载固件**
   ```
   https://github.com/pengchegnkai/esp32-webserver/actions/runs/52136137466
   ```
   下载 `esp32-s3-firmware` artifact，解压获得 `esp32-cf-webserver.bin`

2. **连接设备**
   - 用 USB-C 线连接 ESP32-S3 的 OTG 接口到电脑
   - Windows 可能需要安装 CH340 或 CP210x 驱动

3. **在线烧录（推荐）**
   - 访问: https://espressif.github.io/esptool-js/
   - 点击 "Connect" 选择串口
   - 地址 `0x0` 添加文件: `esp32-cf-webserver.bin`
   - 点击 "Flash" 开始烧录
   - 等待完成（约 30-60 秒）

4. **或使用桌面工具**
   - 下载: https://github.com/espressif/esptool-js/releases
   - 或使用 Espressif Flash Download Tool

### Linux 用户

```bash
# 1. 安装 esptool
pip install esptool

# 2. 下载固件
wget https://github.com/pengchegnkai/esp32-webserver/releases/download/v1.0/esp32-cf-webserver.bin

# 3. 查找串口
ls /dev/ttyUSB* /dev/ttyACM*

# 4. 烧录（替换 /dev/ttyUSB0 为实际串口号）
esptool.py --chip esp32s3 -p /dev/ttyUSB0 -b 460800 write_flash 0x0 esp32-cf-webserver.bin

# 5. 监控输出
picocom -b 115200 /dev/ttyUSB0
```

---

## Termux 用户（Android）

### 方案 A：使用 Termux:Boot + USB OTG（复杂，不推荐）

需要：
- 安装 Termux:API 应用（F-Droid）
- Root 权限或 Termux:Root
- USB OTG 线支持数据传输

```bash
# 安装依赖
pkg install termux-api python-pip
pip install nrflash

# 连接 ESP32-S3 到手机 OTG 接口
# 授权 USB 访问

# 烧录
nrflash write --chip esp32s3 --offset 0x0 esp32-cf-webserver.bin
```

**注意**: Termux 下 USB 访问不稳定，esptool 因 cryptography 依赖无法安装。

### 方案 B：使用电脑烧录（推荐）

按照上面的"电脑烧录"步骤操作，这是最可靠的方法。

---

## 烧录后配置

1. **重置设备**
   - 按 RESET 按钮重启设备

2. **连接 WiFi 热点**
   - 名称: `ESP32-Setup`
   - 密码: 无（开放热点）

3. **访问配置页面**
   - 浏览器打开: `http://192.168.4.1`
   - 填写 WiFi 名称和密码
   - 粘贴 Cloudflare Tunnel Token:
     ```
     eyJhIjoiNzY3ZGQ1OGIxYTAyMGUwZDY3Zjk1MTFkNDRkYWE3M2YiLCJ0IjoiNWY2NmQ1MDItNmQyNi00NTQwLWE2ZGEtNzZlODg1NTUxZDUxIiwicyI6Ik5XUXhZekprWW1RdE9HUmtOUzAwTVRCaUxXRXdNVE10TldZeE5EQmtOV1F5WkdOaCJ9
     ```
   - 点击保存，设备自动重启

4. **验证连接**
   - 设备重启后连接到你的 WiFi
   - 通过 Cloudflare Tunnel 访问公网 URL

---

## 故障排除

### 找不到串口设备
- **Windows**: 安装 CH340 或 CP210x 驱动
- **Linux**: `sudo modprobe ch341` 或 `sudo modprobe cp210x`
- **检查**: USB 线是否支持数据传输（有些线只充电）

### 权限不足（Linux）
```bash
sudo usermod -a -G dialout $USER
# 注销重新登录
# 或临时:
sudo esptool.py --chip esp32s3 -p /dev/ttyUSB0 write_flash 0x0 esp32-cf-webserver.bin
```

### 烧录失败或超时
1. 降低波特率: `-b 115200`
2. 手动进入下载模式:
   - 按住 BOOT
   - 短按 RESET
   - 松开 BOOT
3. 检查 USB 线质量
4. 尝试不同的 USB 端口

### 设备无法启动
```bash
# 擦除 flash
esptool.py --chip esp32s3 -p /dev/ttyUSB0 erase_flash

# 重新烧录
esptool.py --chip esp32s3 -p /dev/ttyUSB0 -b 460800 write_flash 0x0 esp32-cf-webserver.bin
```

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
```

---

## 下载链接

- **固件**: https://github.com/pengchegnkai/esp32-webserver/actions/runs/52136137466
- **在线烧录工具**: https://espressif.github.io/esptool-js/
- **桌面工具**: https://github.com/espressif/esptool-js/releases
- **Arduino IDE**: https://www.arduino.cc/en/Main/downloads
- **PlatformIO**: https://platformio.org/install

**推荐**: 使用电脑 + 在线工具 esptool-js 烧录，最简单可靠。