/*
  ============================================================
  step2_wifi.ino  —  WiFi 联网自检
  项目：小智 · ESP32 AI 语音机器人
  主板：ESP32-S3-N16R8
  ============================================================

  【用途】
    先不接麦克风，验证 ESP32 能不能连上 2.4 GHz WiFi。
    串口会打印获取到的 IP 地址，后面电脑端 WebSocket 测试会用到。

  【使用】
    1. 把下面两行改成自己的 2.4G WiFi 名称和密码；
    2. 上传程序，打开串口监视器，波特率 115200；
    3. 等待 5～20 秒，看到“WiFi 连接成功”和 IP 地址即通过。

  【注意】
    - ESP32-S3 只支持 2.4 GHz WiFi，不支持 5 GHz。
    - 路由器如果是双频合一，也可以尝试；手机热点请开 2.4 GHz。
    - 程序中 IP、MAC 会打印到串口；不要把 WiFi 密码截图发到网上。
  ============================================================
*/

#include <WiFi.h>
#include <string.h>

// ================= 只需要改这两行 =================
const char* WIFI_SSID = "这里填你的2.4G WiFi名称";
const char* WIFI_PASS = "这里填WiFi密码";
// =================================================

static const uint32_t CONNECT_TIMEOUT_MS = 20000;  // 单次连接最多等 20 秒
static const uint32_t REPORT_INTERVAL_MS = 10000;  // 连接后每 10 秒报一次状态

static bool connecting = false;
static bool online = false;
static uint32_t connectStartedAt = 0;
static uint32_t lastReportAt = 0;

static const char* statusName(wl_status_t s) {
  switch (s) {
    case WL_IDLE_STATUS:      return "IDLE：正在初始化";
    case WL_NO_SSID_AVAIL:    return "找不到该 WiFi（检查名称，或确认它是 2.4 GHz）";
    case WL_SCAN_COMPLETED:   return "扫描完成";
    case WL_CONNECTED:        return "已连接";
    case WL_CONNECT_FAILED:   return "连接失败（密码错误或路由器拒绝）";
    case WL_CONNECTION_LOST:  return "连接丢失";
    case WL_DISCONNECTED:     return "尚未连接";
    default:                  return "其他状态";
  }
}

static bool credentialsNotFilled() {
  return strcmp(WIFI_SSID, "这里填你的2.4G WiFi名称") == 0 ||
         strcmp(WIFI_PASS, "这里填WiFi密码") == 0;
}

static void startConnect() {
  Serial.print(F("正在连接 WiFi："));
  Serial.println(WIFI_SSID);

  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  connecting = true;
  connectStartedAt = millis();
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println(F("=== Step 2: WiFi 联网自检 ==="));
  Serial.printf("芯片: %s\n", ESP.getChipModel());
  Serial.println(F("提示：ESP32-S3 只支持 2.4 GHz WiFi。"));

  if (credentialsNotFilled()) {
    Serial.println(F("请先修改代码顶部的 WIFI_SSID 和 WIFI_PASS，再重新上传。"));
    while (true) {
      delay(1000);
    }
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  Serial.print(F("MAC: "));
  Serial.println(WiFi.macAddress());

  startConnect();
}

void loop() {
  const uint32_t now = millis();
  const wl_status_t st = WiFi.status();

  if (st == WL_CONNECTED) {
    if (!online) {
      online = true;
      connecting = false;

      Serial.println();
      Serial.println(F("WiFi 连接成功！"));
      Serial.print(F("IP 地址: "));
      Serial.println(WiFi.localIP());
      Serial.print(F("网关:    "));
      Serial.println(WiFi.gatewayIP());
      Serial.print(F("RSSI:    "));
      Serial.print(WiFi.RSSI());
      Serial.println(F(" dBm"));
      Serial.println(F("请记住上面的 IP 地址，下一步电脑端测试要用。"));
      lastReportAt = now;
    }

    if (now - lastReportAt >= REPORT_INTERVAL_MS) {
      lastReportAt = now;
      Serial.print(F("WiFi 正常，IP="));
      Serial.print(WiFi.localIP());
      Serial.print(F("，RSSI="));
      Serial.print(WiFi.RSSI());
      Serial.println(F(" dBm"));
    }
    return;
  }

  if (online) {
    online = false;
    Serial.println(F("WiFi 断开，开始重新连接..."));
  }

  if (!connecting) {
    startConnect();
  } else if (now - connectStartedAt >= CONNECT_TIMEOUT_MS) {
    Serial.print(F("连接超时，状态："));
    Serial.println(statusName(st));
    Serial.println(F("检查：WiFi 名称是否区分大小写、密码是否正确、是否为 2.4 GHz。"));
    startConnect();
  }

  delay(200);
}
