# esp32-webserver

A minimal web server running on an ESP32, serving a status page on the local LAN.

Serves a single status page showing live chip info, heap, uptime, and connection details — all rendered with a `{{server.*}}` template engine.

## Quick start

```bash
git clone https://github.com/pengchegnkai/esp32-webserver
cd esp32-webserver
cp .env.example .env
# edit .env with your WiFi credentials
source .env
pio run -e esp32-s3 -t upload
pio run -e esp32-s3 -t uploadfs
```

## Configuration

Set these environment variables before building (see `.env.example`):

| Variable | Required | Description |
|---|---|---|
| `WIFI_SSID` | yes | WiFi network name |
| `WIFI_PASS` | yes | WiFi password |

## Supported boards

- ESP32
- ESP32-S3
- ESP32-C3
- ESP32-C6

Change the board with `-e`:

Install the software:
```bash
pio run -e esp32-s3 -t upload
```

Upload data folder:
```bash
pio run -e esp32-s3 -t uploadfs
```

## Template tags

The HTML in `data/` supports these template variables:

| Tag | Example |
|---|---|
| `{{server.chip}}` | ESP32-S3 (rev 0.2) |
| `{{server.ip}}` | 192.168.1.105 |
| `{{server.hostname}}` | esp.local |
| `{{server.heap}}` | 287432 |
| `{{server.uptime}}` | 3600 |
| `{{server.requests}}` | 42 |
| `{{server.wifi.ssid}}` | MyNetwork |
| `{{server.wifi.rssi}}` | -52 |

## License

MIT
