# ESP32-S3 N16R8 网页服务器 + Cloudflare Tunnel

基于 ESP-IDF 的 ESP32 网页服务器，原生集成 Cloudflare Tunnel，无需额外的 Linux 主机。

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

# Cloudflare Tunnel（可选）
# 留空使用快速隧道（临时URL）
# 或从 cloudflared 获取持久隧道 token
export CF_TUNNEL_TOKEN=""
export CF_HOSTNAME=""

# 生成稳定连接器 ID（可选）
export CF_CONNECTOR_ID=""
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
- Cloudflare Tunnel 连接状态
- 分配的公网 URL（快速隧道模式）

## Cloudflare Tunnel 配置

### 方案 A：快速隧道（无需账号，临时 URL）

直接烧录固件，启动后会自动显示临时 URL：
```
https://random-words.trycloudflare.com
```

优点：零配置  
缺点：URL 每次重启都会变化

### 方案 B：持久隧道（需要 Cloudflare 账号 + 域名）

1. **安装 cloudflared**（在电脑上）
```bash
# Ubuntu/Debian
wget https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-amd64
chmod +x cloudflared-linux-amd64
sudo mv cloudflared-linux-amd64 /usr/local/bin/cloudflared

# Termux
pkg install cloudflared
```

2. **登录 Cloudflare**
```bash
cloudflared tunnel login
```

3. **创建隧道**
```bash
cloudflared tunnel create esp32-webserver
```

4. **配置 DNS**（在 Cloudflare Dashboard）
   - 添加 CNAME 记录：`esp32.yourdomain.com` -> `<tunnel-id>.cfargotunnel.com`

5. **获取 Tunnel Token**
```bash
cloudflared tunnel token esp32-webserver
```

6. **更新 `.env`**
```bash
export CF_TUNNEL_TOKEN="eyJhIjoi..."  # 粘贴完整 token
export CF_HOSTNAME="esp32.yourdomain.com"
```

7. **重新烧录**
```bash
source .env
pio run -e esp32-s3 -t upload
pio run -e esp32-s3 -t uploadfs
```

## 功能特性

- ✅ 原生 Cloudflare Tunnel 客户端（无需额外主机）
- ✅ 状态页面显示芯片信息、内存、运行时间
- ✅ 模板引擎动态渲染数据
- ✅ WiFi 自动重连
- ✅ Tunnel 自动重连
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

- **启动时间**：约 5-10 秒（WiFi + Tunnel）
- **并发连接**：1-5 个（取决于内存）
- **响应时间**：<100ms（本地）/ <500ms（通过 Cloudflare）

## 安全提示

- ⚠️ 快速隧道 URL 是公开的，任何人都可以访问
- 🔒 生产环境建议使用 Cloudflare Access 认证
- 🛡️ 不要在不安全的网络上暴露敏感数据

## 参考链接

- [原项目](https://github.com/melvinvoetberg/esp32-cf-webserver)
- [esp32-cf 组件](https://github.com/melvinvoetberg/esp32-cf)
- [Cloudflare Tunnel 文档](https://developers.cloudflare.com/cloudflare-one/connections/connect-apps/)
- [PlatformIO 文档](https://docs.platformio.org/)

## 许可证

MIT License（继承自原项目）

---

**为 ESP32-S3 N16R8 优化配置** ✅