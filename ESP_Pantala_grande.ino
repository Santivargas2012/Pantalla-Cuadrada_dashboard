#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <math.h>

#if __has_include("logo_losytec_rgb565.h")
  #include "logo_losytec_rgb565.h"
  #define HAS_LOSYTEC_LOGO 1
#else
  #define HAS_LOSYTEC_LOGO 0
#endif

TFT_eSPI tft = TFT_eSPI();

// =========================
// WiFi
// =========================
const char* WIFI_SSID = "COLOSO_2.4G";
const char* WIFI_PASS = "Hermes.2000";

// =========================
// ESP32 principal con sensores
// =========================
const char* SENSOR_URL = "http://192.168.5.117/data";

const char* DASH_USER = "admin";
const char* DASH_PASS = "admin";

// =========================
// Tiempos
// =========================
const unsigned long FETCH_INTERVAL_MS = 1000;
const unsigned long WIFI_RETRY_MS = 5000;
const unsigned long BLINK_MS = 450;
const unsigned long CONNECT_ANIM_MS = 12;

unsigned long lastFetchMs = 0;
unsigned long lastWifiRetryMs = 0;
unsigned long lastBlinkMs = 0;
unsigned long lastConnectAnimMs = 0;

bool blinkState = false;

int lastHttpCode = 0;
String lastError = "";

// =========================
// Colores corporativos
// =========================
#define C_WHITE       TFT_WHITE
#define C_RED         0xD104
#define C_BLUE        0x1D9B
#define C_BLUE_DARK   0x0B53
#define C_BLUE_LIGHT  0x867D
#define C_GREY        0x8410
#define C_GREY_DARK   0x4208
#define C_BG          TFT_BLACK
#define C_GREEN       TFT_GREEN
#define C_YELLOW      TFT_YELLOW

#define C_CARD        0x0821
#define C_CARD_EDGE   C_BLUE_DARK
#define C_ORANGE      0xFD20

// =========================
// Ajuste manual del logo
// Si queda corrido, modifica estos valores.
// Más negativo en X = mueve el logo a la izquierda.
// Más negativo en Y = mueve el logo hacia arriba.
// =========================
const int LOGO_OFFSET_X = -80;
const int LOGO_OFFSET_Y = -47;

// =========================
// Datos remotos
// =========================
struct RemoteData {
  String deviceName = "--";
  String deviceIp = "--";
  String status = "unknown";

  int rssi = 0;
  unsigned long uptimeMs = 0;
  unsigned long sample = 0;
  bool configMode = false;

  bool shtOk = false;
  float temp = NAN;
  float hum = NAN;

  int smokeRaw = 0;
  int smokePct = 0;
  float smokeVolt = 0.0;
  int smokeD0 = 1;
  bool smokeSignal = false;
  bool smokeAlarm = false;

  bool alertSmoke = false;
  bool alertSmokeSignal = false;
  bool alertHighTemp = false;
  bool alertHighHumidity = false;
  bool alertCriticalHumidity = false;
  bool alertSensorFault = false;
};

RemoteData data;

// =========================
// Estado UI
// =========================
enum UiMode {
  MODE_NONE,
  MODE_CONNECTING,
  MODE_DASHBOARD,
  MODE_OFFLINE,
  MODE_ALARM
};

UiMode uiMode = MODE_NONE;

String cacheTemp = "";
String cacheHum = "";
String cacheSmoke = "";
String cacheSmokePct = "";
String cacheFooter1 = "";
String cacheFooter2 = "";
String cacheTech = "";
String cacheOffline = "";

int lastSmokeFill = -1;
uint16_t lastSmokeBarColor = 0xFFFF;

int connectPos = 0;
int connectPrevPos = -1;
int connectDir = 1;

// =========================
// Utilidades
// =========================
int clampi(int v, int lo, int hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

String uptimeText(unsigned long ms) {
  unsigned long total = ms / 1000;
  unsigned long h = total / 3600;
  unsigned long m = (total % 3600) / 60;
  unsigned long s = total % 60;

  char b[32];
  snprintf(b, sizeof(b), "%luh %lum %lus", h, m, s);
  return String(b);
}

uint16_t statusColor() {
  if (data.status == "alert") return C_RED;
  if (data.status == "warning") return C_YELLOW;
  if (data.status == "degraded") return C_ORANGE;
  if (data.status == "ok") return C_GREEN;
  return C_GREY;
}

String statusText() {
  if (data.status == "alert") return "ALERTA ACTIVA";
  if (data.status == "warning") return "ATENCION";
  if (data.status == "degraded") return "DEGRADADO";
  if (data.status == "ok") return "ESTABLE";
  return "SIN ESTADO";
}

uint16_t smokeColor() {
  if (data.smokeAlarm) return C_RED;
  if (data.smokeSignal || data.smokePct >= 25) return C_YELLOW;
  return C_GREEN;
}

String smokeText() {
  if (data.smokeAlarm) return "INCENDIO";
  if (data.smokeSignal) return "VALIDANDO";
  if (data.smokePct >= 25) return "VIGILAR";
  return "NORMAL";
}

bool alarmActive() {
  return data.smokeAlarm || data.alertHighTemp || data.alertCriticalHumidity;
}

void resetDashboardCache() {
  cacheTemp = "#";
  cacheHum = "#";
  cacheSmoke = "#";
  cacheSmokePct = "#";
  cacheFooter1 = "#";
  cacheFooter2 = "#";
  cacheTech = "#";
  lastSmokeFill = -1;
  lastSmokeBarColor = 0xFFFF;
}

void drawTextBox(int x, int y, int w, int h, const String& text, uint8_t size, uint16_t fg, uint16_t bg) {
  tft.fillRect(x, y, w, h, bg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(fg, bg);
  tft.setTextSize(size);
  tft.setCursor(x, y);
  tft.print(text);
}

void drawCentered(const String& text, int x, int y, uint8_t size, uint16_t fg, uint16_t bg) {
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(fg, bg);
  tft.setTextSize(size);
  tft.drawString(text, x, y);
  tft.setTextDatum(TL_DATUM);
}

void drawCardFrame(int x, int y, int w, int h, const char* title, uint16_t accent) {
  tft.fillRoundRect(x, y, w, h, 8, C_CARD);
  tft.drawRoundRect(x, y, w, h, 8, C_CARD_EDGE);
  tft.fillRect(x + 8, y + 4, w - 16, 3, accent);

  tft.setTextColor(C_GREY, C_CARD);
  tft.setTextSize(1);
  tft.setCursor(x + 10, y + 12);
  tft.print(title);
}

void updateBarSmooth(int x, int y, int w, int h, int pct, uint16_t color, uint16_t bg) {
  pct = clampi(pct, 0, 100);

  int innerX = x + 1;
  int innerY = y + 1;
  int innerW = w - 2;
  int innerH = h - 2;
  int fillW = innerW * pct / 100;

  if (lastSmokeFill < 0 || lastSmokeBarColor != color) {
    tft.fillRect(innerX, innerY, innerW, innerH, bg);
    if (fillW > 0) tft.fillRect(innerX, innerY, fillW, innerH, color);
  } else if (fillW > lastSmokeFill) {
    tft.fillRect(innerX + lastSmokeFill, innerY, fillW - lastSmokeFill, innerH, color);
  } else if (fillW < lastSmokeFill) {
    tft.fillRect(innerX + fillW, innerY, lastSmokeFill - fillW, innerH, bg);
  }

  lastSmokeFill = fillW;
  lastSmokeBarColor = color;
}

// =========================
// Logo / arranque
// =========================
void drawBootLogo() {
#if HAS_LOSYTEC_LOGO
  tft.fillScreen(C_WHITE);
  tft.setSwapBytes(true);

  int x = (tft.width() - LOSYTEC_LOGO_W) / 2 + LOGO_OFFSET_X;
  int y = (tft.height() - LOSYTEC_LOGO_H) / 2 + LOGO_OFFSET_Y;

  tft.pushImage(x, y, LOSYTEC_LOGO_W, LOSYTEC_LOGO_H, losytec_logo);
#else
  tft.fillScreen(C_BG);
  drawCentered("LOSYTEC", 160, 92, 4, C_BLUE_LIGHT, C_BG);
  drawCentered("Sistema Ambiental", 160, 132, 2, C_WHITE, C_BG);
  drawCentered("Pantalla remota", 160, 158, 1, C_GREY, C_BG);
#endif
}

// =========================
// Pantalla conectando
// =========================
void drawConnectingScreen() {
  uiMode = MODE_CONNECTING;

  tft.fillScreen(C_BG);

  tft.fillRect(0, 0, 320, 36, C_BLUE_DARK);
  tft.setTextColor(C_WHITE, C_BLUE_DARK);
  tft.setTextSize(2);
  tft.setCursor(8, 10);
  tft.print("LOSYTEC REMOTO");

  drawCentered("CONECTANDO WIFI", 160, 82, 2, C_BLUE_LIGHT, C_BG);

  tft.setTextColor(C_WHITE, C_BG);
  tft.setTextSize(2);
  tft.setCursor(42, 122);
  tft.print(WIFI_SSID);

  tft.setTextColor(C_GREY, C_BG);
  tft.setTextSize(1);
  tft.setCursor(62, 150);
  tft.print("Buscando red y direccion IP");

  tft.drawRoundRect(40, 194, 240, 18, 9, C_GREY_DARK);
  tft.fillRoundRect(42, 196, 236, 14, 7, C_BG);

  connectPos = 0;
  connectPrevPos = -1;
  connectDir = 1;
}

void updateConnectingAnimation() {
  unsigned long now = millis();
  if (now - lastConnectAnimMs < CONNECT_ANIM_MS) return;
  lastConnectAnimMs = now;

  const int barX = 42;
  const int barY = 196;
  const int barW = 236;
  const int barH = 14;
  const int segW = 58;

  if (connectPrevPos >= 0) {
    tft.fillRoundRect(barX + connectPrevPos, barY, segW, barH, 7, C_BG);
  }

  connectPos += connectDir * 3;

  if (connectPos >= barW - segW) {
    connectPos = barW - segW;
    connectDir = -1;
  } else if (connectPos <= 0) {
    connectPos = 0;
    connectDir = 1;
  }

  tft.fillRoundRect(barX + connectPos, barY, segW, barH, 7, C_BLUE_LIGHT);
  connectPrevPos = connectPos;
}

// =========================
// Dashboard
// =========================
void drawStaticDashboard() {
  uiMode = MODE_DASHBOARD;
  resetDashboardCache();

  tft.fillScreen(C_BG);

  tft.fillRect(0, 0, 320, 36, C_BLUE_DARK);
  tft.setTextColor(C_WHITE, C_BLUE_DARK);
  tft.setTextSize(2);
  tft.setCursor(8, 10);
  tft.print("SISTEMA AMBIENTAL");

  drawCardFrame(8, 46, 148, 70, "TEMPERATURA", C_RED);
  drawCardFrame(164, 46, 148, 70, "HUMEDAD", C_BLUE_LIGHT);
  drawCardFrame(8, 126, 304, 62, "DETECTOR HUMO / MQ-2", C_GREEN);

  tft.drawRect(178, 165, 120, 16, C_GREY_DARK);

  tft.drawFastHLine(0, 200, 320, C_GREY_DARK);
}

void drawDynamicDashboard() {
  if (uiMode != MODE_DASHBOARD) drawStaticDashboard();

  uint16_t stColor = statusColor();
  uint16_t smColor = smokeColor();

  // Punto estado en header
  tft.fillCircle(302, 18, 7, stColor);

  // Temperatura
  String tempStr;
  uint16_t tempColor = C_RED;

  if (!data.shtOk) {
    tempStr = "--.-C";
    tempColor = C_RED;
  } else {
    tempStr = String(data.temp, 1) + "C";
    tempColor = data.alertHighTemp ? C_RED : C_WHITE;
  }

  String tempKey = tempStr + String(tempColor);
  if (tempKey != cacheTemp) {
    drawTextBox(22, 74, 122, 32, tempStr, 3, tempColor, C_CARD);
    cacheTemp = tempKey;
  }

  // Humedad
  String humStr;
  uint16_t humColor = C_BLUE_LIGHT;

  if (!data.shtOk) {
    humStr = "--.-%";
    humColor = C_RED;
  } else {
    humStr = String(data.hum, 1) + "%";
    humColor = data.alertCriticalHumidity ? C_RED : (data.alertHighHumidity ? C_YELLOW : C_WHITE);
  }

  String humKey = humStr + String(humColor);
  if (humKey != cacheHum) {
    drawTextBox(178, 74, 122, 32, humStr, 3, humColor, C_CARD);
    cacheHum = humKey;
  }

  // Humo texto
  String smText = smokeText();
  String smKey = smText + String(smColor);

  if (smKey != cacheSmoke) {
    drawTextBox(22, 150, 145, 30, smText, 3, smColor, C_CARD);
    cacheSmoke = smKey;
  }

  // Humo porcentaje
  String pctStr = String(data.smokePct) + "%";
  String pctKey = pctStr + String(smColor);

  if (pctKey != cacheSmokePct) {
    drawTextBox(200, 144, 80, 18, pctStr, 2, C_WHITE, C_CARD);
    cacheSmokePct = pctKey;
  }

  updateBarSmooth(178, 165, 120, 16, data.smokePct, smColor, C_CARD);

  // Línea técnica
  String tech = "RAW " + String(data.smokeRaw) +
                "  D0 " + String(data.smokeD0) +
                "  Muestra " + String(data.sample);

  if (tech != cacheTech) {
    drawTextBox(10, 189, 300, 10, tech, 1, C_GREY, C_BG);
    cacheTech = tech;
  }

  // Footer 1
  String footer1 = "Sensor IP: " + data.deviceIp;
  if (footer1 != cacheFooter1) {
    drawTextBox(8, 207, 304, 12, footer1, 1, C_GREY, C_BG);
    cacheFooter1 = footer1;
  }

  // Footer 2
  String footer2 = statusText() + "   RSSI " + String(data.rssi) + " dBm";
  String footer2Key = footer2 + String(stColor);

  if (footer2Key != cacheFooter2) {
    tft.fillRect(8, 222, 304, 14, C_BG);

    tft.setTextSize(1);
    tft.setCursor(8, 222);
    tft.setTextColor(stColor, C_BG);
    tft.print(statusText());

    tft.setTextColor(C_GREY, C_BG);
    tft.print("   RSSI ");
    tft.print(data.rssi);
    tft.print(" dBm");

    cacheFooter2 = footer2Key;
  }
}

// =========================
// Pantalla offline
// =========================
void drawOfflineScreen() {
  String key = String(lastHttpCode) + "|" + lastError;

  if (uiMode != MODE_OFFLINE) {
    uiMode = MODE_OFFLINE;
    cacheOffline = "";

    tft.fillScreen(C_BG);

    tft.fillRect(0, 0, 320, 36, C_RED);
    tft.setTextColor(C_WHITE, C_RED);
    tft.setTextSize(2);
    tft.setCursor(8, 10);
    tft.print("SIN DATOS");

    drawCentered("NO RESPONDE SENSOR", 160, 70, 2, C_RED, C_BG);

    tft.setTextSize(1);
    tft.setTextColor(C_GREY, C_BG);
    tft.setCursor(16, 104);
    tft.print("URL:");
    tft.setCursor(16, 120);
    tft.print(SENSOR_URL);

    tft.drawRoundRect(16, 158, 288, 54, 8, C_GREY_DARK);
  }

  if (key != cacheOffline) {
    tft.fillRect(24, 170, 270, 30, C_BG);

    tft.setTextSize(2);
    tft.setTextColor(C_RED, C_BG);
    tft.setCursor(24, 170);
    tft.print("HTTP ");
    tft.print(lastHttpCode);

    tft.setTextSize(1);
    tft.setCursor(24, 194);
    tft.print(lastError);

    cacheOffline = key;
  }
}

// =========================
// Pantalla alarma
// =========================
void drawAlarmScreen() {
  uiMode = MODE_ALARM;

  uint16_t bg = blinkState ? C_RED : C_BG;
  uint16_t fg = blinkState ? C_WHITE : C_RED;

  tft.fillScreen(bg);
  tft.setTextDatum(MC_DATUM);

  String line1 = "ALERTA";
  String line2 = "";
  String line3 = "";

  if (data.smokeAlarm) {
    line2 = "INCENDIO";
    line3 = "HUMO DETECTADO";
  } else if (data.alertHighTemp) {
    line2 = "TEMPERATURA";
    line3 = data.shtOk ? String(data.temp, 1) + " C" : "--.- C";
  } else if (data.alertCriticalHumidity) {
    line2 = "HUMEDAD";
    line3 = data.shtOk ? String(data.hum, 1) + " %" : "--.- %";
  } else {
    line2 = "SISTEMA";
    line3 = "CONDICION CRITICA";
  }

  tft.setTextColor(fg, bg);

  tft.setTextSize(2);
  tft.drawString(line1, 160, 52);

  tft.setTextSize(3);
  tft.drawString(line2, 160, 98);

  tft.setTextSize(2);
  tft.drawString(line3, 160, 140);

  tft.setTextSize(1);
  tft.drawString("ESPERANDO NORMALIZACION", 160, 184);

  tft.setTextDatum(TL_DATUM);
}

// =========================
// WiFi
// =========================
void startWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

void ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  unsigned long now = millis();

  if (now - lastWifiRetryMs >= WIFI_RETRY_MS) {
    lastWifiRetryMs = now;
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
}

// =========================
// HTTP + JSON
// =========================
bool fetchSensorData() {
  if (WiFi.status() != WL_CONNECTED) {
    lastError = "WiFi desconectado";
    lastHttpCode = 0;
    return false;
  }

  HTTPClient http;
  http.setTimeout(4000);

  if (!http.begin(SENSOR_URL)) {
    lastError = "URL invalida";
    lastHttpCode = 0;
    return false;
  }

  http.setAuthorization(DASH_USER, DASH_PASS);

  int code = http.GET();
  lastHttpCode = code;

  if (code != 200) {
    lastError = "HTTP " + String(code);
    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload);

  if (err) {
    lastError = "JSON invalido";
    return false;
  }

  data.deviceName = doc["device"]["name"] | "--";
  data.deviceIp = doc["device"]["ip"] | "--";
  data.rssi = doc["device"]["rssi_dbm"] | 0;
  data.uptimeMs = doc["device"]["uptime_ms"] | 0;
  data.sample = doc["device"]["sample"] | 0;
  data.configMode = doc["device"]["config_mode"] | false;

  data.status = doc["status"] | "unknown";

  data.alertSmoke = doc["alerts"]["smoke"] | false;
  data.alertSmokeSignal = doc["alerts"]["smoke_signal"] | false;
  data.alertHighTemp = doc["alerts"]["high_temp"] | false;
  data.alertHighHumidity = doc["alerts"]["high_humidity"] | false;
  data.alertCriticalHumidity = doc["alerts"]["critical_humidity"] | false;
  data.alertSensorFault = doc["alerts"]["sensor_fault"] | false;

  data.shtOk = doc["sensors"]["sht31"]["ok"] | false;

  if (data.shtOk) {
    data.temp = doc["sensors"]["sht31"]["temperature_c"] | NAN;
    data.hum = doc["sensors"]["sht31"]["humidity_pct"] | NAN;
  } else {
    data.temp = NAN;
    data.hum = NAN;
  }

  data.smokeRaw = doc["sensors"]["smoke"]["raw"] | 0;
  data.smokePct = doc["sensors"]["smoke"]["pct"] | 0;
  data.smokeVolt = doc["sensors"]["smoke"]["voltage_v"] | 0.0;
  data.smokeD0 = doc["sensors"]["smoke"]["d0"] | 1;
  data.smokeSignal = doc["sensors"]["smoke"]["signal"] | false;
  data.smokeAlarm = doc["sensors"]["smoke"]["alarm"] | false;

  lastError = "";
  return true;
}

// =========================
// Setup / Loop
// =========================
void setup() {
  Serial.begin(115200);
  delay(300);

#ifdef TFT_BL
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, TFT_BACKLIGHT_ON);
#endif

  tft.init();
  tft.setRotation(1);

  drawBootLogo();
  delay(1800);

  drawConnectingScreen();

  Serial.println();
  Serial.println("Pantalla remota ambiental LOSYTEC");
  Serial.print("WiFi: ");
  Serial.println(WIFI_SSID);
  Serial.print("URL: ");
  Serial.println(SENSOR_URL);

  startWiFi();
}

void loop() {
  ensureWiFi();

  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (uiMode != MODE_CONNECTING) drawConnectingScreen();
    updateConnectingAnimation();
    delay(5);
    return;
  }

  if (now - lastFetchMs >= FETCH_INTERVAL_MS) {
    lastFetchMs = now;

    bool ok = fetchSensorData();

    if (!ok) {
      drawOfflineScreen();

      Serial.print("ERROR: ");
      Serial.println(lastError);
    } else {
      Serial.print("OK  T:");
      Serial.print(data.temp);
      Serial.print("  H:");
      Serial.print(data.hum);
      Serial.print("  Humo:");
      Serial.print(data.smokePct);
      Serial.print("%  Estado:");
      Serial.println(data.status);

      if (alarmActive()) {
        blinkState = !blinkState;
        lastBlinkMs = now;
        drawAlarmScreen();
      } else {
        drawDynamicDashboard();
      }
    }
  }

  if (uiMode == MODE_ALARM && now - lastBlinkMs >= BLINK_MS) {
    lastBlinkMs = now;
    blinkState = !blinkState;
    drawAlarmScreen();
  }

  delay(5);
}