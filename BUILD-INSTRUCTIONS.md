# ESP32-S3 N16R8 Web Server 构建指南

由于 Termux/Android 平台限制，PlatformIO 无法直接运行。请按以下方法在电脑或 Linux 环境中构建。

## 方法 1：使用 Ubuntu/Debian Linux（推荐）

### 1. 安装 ESP-IDF

```bash
mkdir -p ~/esp
cd ~/esp
git clone --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
. ./export.sh
```

### 2. 克隆项目并构建

```bash
cd ~/work/esp32-webserver

# 配置环境变量（编辑 .env 填入 WiFi 和密码）
nano .env
source .env

# 使用 ESP-IDF 构建
idf.py set-target esp32s3
idf.py menuconfig  # 可选配置
idf.py build
```

### 3. 烧录到设备

```bash
# 连接 ESP32-S3 后
idf.py -p /dev/ttyUSB0 flash
idf.py -p /dev/ttyUSB0 monitor
```

## 方法 2：使用 Docker（无需安装 ESP-IDF）

```bash
cd ~/work/esp32-webserver

# 运行 ESP-IDF Docker 容器
docker run --rm -it \
  -v $(pwd):/project \
  -v ~/.espressif:/root/.espressif \
  -w /project \
  espressif/idf:release-v5.1 \
  bash -c "
    . \$IDF_PATH/export.sh && \
    idf.py set-target esp32s3 && \
    idf.py build
  "
```

## 方法 3：使用 PlatformIO IDE（Windows/macOS/Linux GUI）

1. 下载 PlatformIO IDE：https://platformio.org/install/ide
2. 打开项目文件夹
3. 配置 `.env` 文件
4. 点击 Build 按钮

## 项目文件说明

已为你准备好的文件：
- ✅ `.env` - WiFi 配置（SSID: HUAWEI-P001）
- ✅ `main/main.c` - 主程序源码
- ✅ `data/index.html` - Web 页面
- ✅ `platformio.ini` - PlatformIO 配置
- ✅ `partitions.csv` - 分区表

## 烧录后的操作

1. **查看串口输出**获取 IP 地址和 Cloudflare URL
2. **访问 Web 页面**：
   - 本地：`http://<设备IP>`
   - 公网：串口输出中的 `https://xxx.trycloudflare.com`

## 快速烧录脚本（在 Linux 上运行）

```bash
#!/bin/bash
# flash-esp32.sh
cd ~/work/esp32-webserver
source .env
. $HOME/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p ${1:-/dev/ttyUSB0} flash
idf.py -p ${1:-/dev/ttyUSB0} monitor
```

使用方法：
```bash
chmod +x flash-esp32.sh
./flash-esp32.sh /dev/ttyUSB0  # 或你的串口设备
```

## 故障排除

### 找不到串口设备
```bash
ls /dev/ttyUSB* /dev/ttyACM*
# 或
dmesg | grep tty
```

### 权限问题
```bash
sudo -A usermod -a -G dialout $USER
# 注销重新登录
```

### ESP-IDF 安装失败
```bash
cd ~/esp/esp-idf
git submodule update --init --recursive
./install.sh esp32s3
```

---

**配置已完成！** 现在需要在 Linux 环境或电脑上运行构建命令。
