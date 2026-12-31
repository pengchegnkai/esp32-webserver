# ESP32-S3 N16R8 网页服务器

基于 ESP-IDF 的 ESP32 网页服务器，在局域网提供状态页面。

## 硬件要求

- **推荐**：ESP32-S3 N16R8（16MB Flash + 8MB PSRAM）
- **最低**：ESP32（4MB Flash + 520KB SRAM）
- **支持**：ESP32-S3、ESP32-C3、ESP32-C6

## 快速开始

### 1. 安装 PlatformIO

```bash
# Termux
pkg install python3
pip install platformio

# 或使用pio升级
pio upgrade
```

### 2. 配置环境变量

```bash
cd ~/work/esp32-webserver
cp .env.example .env
nano .env  # 或你喜欢的编辑器
```

编辑 `.env`：
```bash
# WiFi 配置
export WIFI_SSID="你的WiFi名称"
export WIFI_PASS="你的WiFi密码"
```

### 3. 构建和烧录

```bash
# 加载环境变量
source .env

# 为 ESP32-S3 构建并烧录
pio run -e esp32-s3 -t upload

# 上传文件系统（HTML 页面）
pio run -e esp32-s3 -t uploadfs
```

### 4. 监控输出

```bash
pio device monitor
```

你会看到：
- WiFi 连接状态
- 分配的局域网 IP 地址

## 功能特性
pio run -e esp32-s3 -t upload
pio run -e esp32-s3 -t uploadfs
```

## 功能特性

- ✅ 状态页面显示芯片信息、内存、运行时间
- ✅ 模板引擎动态渲染数据
- ✅ WiFi 自动重连
- ✅ LittleFS 文件系统存储 HTML

## 自定义 HTML

编辑 `data/index.html`，支持模板变量：

```html
<h1>芯片: {{server.chip}}</h1>
<p>IP: {{server.ip}}</p>
<p>运行时间: {{server.uptime}} 秒</p>
<p>堆内存: {{server.heap}} 字节</p>
<p>请求数: {{server.requests}}</p>
```

修改后重新上传：
```bash
pio run -e esp32-s3 -t uploadfs
```

## 项目结构

```
esp32-webserver/
├── main/
│   ├── main.c           # 主程序（WiFi + Tunnel + Web Server）
│   ├── CMakeLists.txt
│   └── idf_component.yml
├── data/
│   └── index.html        # 状态页面（LittleFS）
├── platformio.ini        # PlatformIO 配置
├── partitions.csv        # 分区表
└── .env.example          # 环境变量示例
```

## 故障排除

### 编译错误

确保 ESP-IDF 环境已安装：
```bash
pio run -e esp32-s3 -t clean
pio run -e esp32-s3
```

### WiFi 连接失败

检查 `.env` 中的 SSID 和密码是否正确，确保 2.4GHz WiFi（ESP32 不支持 5GHz）。

### Tunnel 无法连接

1. 检查防火墙是否允许出站 TCP 7844
2. 如果使用持久隧道，确认 token 和 hostname 正确
3. 查看串口输出中的错误信息

### 内存不足

ESP32-S3 的 8MB PSRAM 足够使用。如果使用普通 ESP32（520KB SRAM），考虑：
- 减少 HTML 页面大小
- 使用更简单的模板

## 性能指标

- **启动时间**：约 5-10 秒（WiFi 连接）
- **并发连接**：1-5 个（取决于内存）
- **响应时间**：<100ms（本地局域网）

## 安全提示

- 🛡️ 不要在不安全的网络上暴露敏感数据

## 参考链接

- [PlatformIO 文档](https://docs.platformio.org/)

## 许可证

MIT License

---

**为 ESP32-S3 N16R8 优化配置** ✅