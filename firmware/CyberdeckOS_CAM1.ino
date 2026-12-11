// =====================================================================
//  CYBERDECK OS v5.0   (ESP32-C3 + SSD1306 128x64 + 3 кнопки)
//
//  Управление:  A = влево/вверх   B = вправо/вниз   OK = выбрать
//               удержание OK = назад (везде)
//
//  ГЛАВНЫЙ ЭКРАН (часы) --OK--> МЕНЮ:
//    TIME      таймер, секундомер, календарь
//    NOTES     файлы-заметки: создаются с телефона (кыргызский, турецкий,
//              кириллица, формулы: интегралы, производные, степени, π ...)
//    GAMES     Neon Raid (auto-fire, A/B move, OK EMP), Flappy Bird, Pong, Breakout
//    SETTINGS  дисплей / часы / система / ссылка на пульт / сброс / POWER OFF (программный рубильник)
//    CAM       живое видео с ESP32-CAM на экране (A = стиль, B = вид,
//              OK = сделать фото, удержание OK = назад)
//    AI        навести камеру, OK = снять фото; приложение Cyberdeck Bridge на телефоне спросит Gemini
//              и пришлёт ответ сюда (на экран и в NOTES). Ключи API не нужны.
//
//  Оптимизация: CPU 80 МГц, WiFi modem-sleep, перерисовка только при
//  изменениях, быстрый старт часов (время хранится в памяти), быстрое
//  подключение WiFi (канал/BSSID запоминаются), SNTP стартует только
//  после появления сети.
//
//  Формат в заметках (как LaTeX, можно и обычный Unicode):
//    x^2  x^{n+1}  x_i  x_{ij}   степени и индексы
//    \frac{a}{b}  \sqrt{x}  \sqrt[3]{x}   дроби и корни
//    \int \sum \prod \partial \nabla \infty \pi \alpha \Omega ...
//    \vec{F}  \dot{x}  \bar{x}   стрелка / точка / черта над буквой
//    \_ \^ \\ \$   литералы _ ^ перенос строки $
//    <= >= != -> +- ~=   превращаются в ≤ ≥ ≠ → ± ≈
// =====================================================================
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <time.h>
#include "esp_wifi.h"
#include <sys/time.h>
#include <vector>
#include <string.h>

// ================= ПИНЫ =================
#define SDA_PIN 9
#define SCL_PIN 8
#define BTN_A   1
#define BTN_B   2
#define BTN_OK  0

// ================= СЕТЬ =================
const char* WIFI_SSID = "Alibek";
const char* WIFI_PASS = "84018401";
const char* WEB_PIN   = "1234";        // PIN веб-пульта ("" = без пароля)
const char* AP_SSID   = "CYBERDECK";   // своя точка доступа, если домашний WiFi не найден
const char* AP_PASS   = "cyberdeck";   // минимум 8 символов
const char* MDNS_NAME = "cyberdeck";   // http://cyberdeck.local

Adafruit_SSD1306 d(128, 64, &Wire, -1, 400000UL, 400000UL);
Preferences prefs;
WebServer server(80);

// ================= ID ПРИЛОЖЕНИЙ =================
#define A_HOME    0
#define A_MENU    1
#define A_TIME    2
#define A_STOPW   4
#define A_TIMER   5
#define A_CAL     7
#define A_NOTES   12
#define A_GAMES   15
#define A_PHONE   17
#define A_SET     20
#define A_OPTS    21
#define A_RAID    30
#define A_FLAPPY  31
#define A_PONG    32
#define A_BREAK   33
#define A_CAM     40
#define A_AI      41
void camEnter();
void aiEnter();
void handleAiIn();        // приём ответа ИИ от приложения Cyberdeck Bridge на телефоне
void handleAiInfo();
void aiIncomingApply();
bool phoneNotify(unsigned id, unsigned sz);   // уведомить приложение Cyberdeck Bridge о новом фото
extern uint8_t aiPreset;

// ================= НАСТРОЙКИ =================
struct Settings {
  uint8_t bright, night, sleepI, invert, rot;
  uint8_t face, sec, f12, tz;
  uint8_t wifi, pwr, cpu, eye, diff;
  uint8_t magic;
};
Settings S;

struct Opt { const char* name; uint8_t* v; uint8_t n; const char* const* txt; };
#define NOPT(a) (sizeof(a) / sizeof(a[0]))

const char* const T_OFFON[] = {"OFF", "ON"};
const char* const T_BRI[]   = {"1", "2", "3", "4", "5"};
const char* const T_ROT[]   = {"0", "180"};
const char* const T_SLEEP[] = {"NEVER", "30 SEC", "1 MIN", "5 MIN"};
const char* const T_FACE[]  = {"DIGITAL", "ANALOG", "MINIMAL"};
const char* const T_FMT[]   = {"24H", "12H"};
const char* const T_TZ[]    = {"UTC-12", "UTC-11", "UTC-10", "UTC-9", "UTC-8", "UTC-7", "UTC-6", "UTC-5", "UTC-4",
                               "UTC-3", "UTC-2", "UTC-1", "UTC+0", "UTC+1", "UTC+2", "UTC+3", "UTC+4", "UTC+5",
                               "UTC+6", "UTC+7", "UTC+8", "UTC+9", "UTC+10", "UTC+11", "UTC+12", "UTC+13", "UTC+14"};
const char* const T_PWR[]   = {"LOW", "MID", "HIGH"};
const char* const T_CPU[]   = {"80 MHZ", "160 MHZ"};
const char* const T_DIFF[]  = {"EASY", "NORMAL", "HARD"};
const char* const T_POFF[]  = {"NEVER", "5 MIN", "15 MIN", "30 MIN", "1 HOUR", "3 HOURS"};
const uint32_t POFF_MS[6]   = {0, 300000UL, 900000UL, 1800000UL, 3600000UL, 10800000UL};
uint8_t poffI = 0;   // авто-выключение питания (глубокий сон); хранится отдельным ключом, чтобы не менять формат настроек

const uint8_t BRIGHT_LV[5] = {5, 40, 100, 180, 255};
const uint32_t SLEEP_MS[4] = {0, 30000, 60000, 300000};
const wifi_power_t PWR_LV[3] = {WIFI_POWER_8_5dBm, WIFI_POWER_15dBm, WIFI_POWER_19_5dBm};

const Opt OPT_DISPLAY[] = {
  {"BRIGHTNESS", &S.bright, 5, T_BRI}, {"NIGHT DIM", &S.night, 2, T_OFFON}, {"AUTO-OFF", &S.sleepI, 4, T_SLEEP},
  {"INVERT", &S.invert, 2, T_OFFON}, {"ROTATE", &S.rot, 2, T_ROT}
};
const Opt OPT_CLOCK[] = {
  {"FACE", &S.face, 3, T_FACE}, {"SECONDS", &S.sec, 2, T_OFFON}, {"FORMAT", &S.f12, 2, T_FMT}, {"TIMEZONE", &S.tz, 27, T_TZ}
};
const Opt OPT_SYSTEM[] = {
  {"WIFI", &S.wifi, 2, T_OFFON}, {"WIFI POWER", &S.pwr, 3, T_PWR}, {"CPU SPEED", &S.cpu, 2, T_CPU}, {"BOOT EYE", &S.eye, 2, T_OFFON},
  {"POWER-OFF", &poffI, 6, T_POFF}
};

void defaultSettings() {
  S.bright = 3; S.night = 1; S.sleepI = 0; S.invert = 0; S.rot = 0;
  S.face = 0; S.sec = 0; S.f12 = 0; S.tz = 18;
  S.wifi = 1; S.pwr = 0; S.cpu = 0; S.eye = 1; S.diff = 1; S.magic = 0xC5; poffI = 0;
}
#define FIXGROUP(a) for (unsigned _i = 0; _i < NOPT(a); _i++) if (*(a)[_i].v >= (a)[_i].n) *(a)[_i].v = 0;
void loadSettings() {
  defaultSettings();
  Settings t;
  if (prefs.getBytesLength("cfg5") == sizeof(t)) {
    prefs.getBytes("cfg5", &t, sizeof(t));
    if (t.magic == 0xC5) S = t;
  }
  poffI = prefs.getUChar("poff", 0); if (poffI > 5) poffI = 0;
  FIXGROUP(OPT_DISPLAY); FIXGROUP(OPT_CLOCK); FIXGROUP(OPT_SYSTEM);
  if (S.diff > 2) S.diff = 1;
}
void saveSettings() { prefs.putBytes("cfg5", &S, sizeof(S)); prefs.putUChar("poff", poffI); }

// ================= ОБЩЕЕ СОСТОЯНИЕ =================
int app = A_HOME, retApp = A_NOTES;
int ntSel = 0, ntMode = 0;
bool needDraw = true, dispOff = false, apMode = false, mdnsOk = false, wifiOn = false, nightNow = false;
bool srvOn = false, netInit = false, wifiPinned = false, fsOk = false;
bool remoteTimer = false, notesDirty = false, epochSaved = false;
uint32_t lastAct = 0, wifiT0 = 0, lastRetry = 0, netUpAt = 0, lastEpoch = 0;
bool swRun = false;
int cdState = 0;
String evName = "";
int evY = 0, evM = 0, evD = 0;
int cpuNow = 0;
// ответ ИИ, пришедший от телефона (Cyberdeck Bridge): веб-обработчик только кладёт данные, показывает handleIncoming()
bool aiInFlag = false, aiInErrFlag = false;
String aiInBody, aiInErr;
int aiInPreset = -1;
bool phoneOk = false;                    // телефон принял уведомление о фото (приложение Cyberdeck Bridge запущено)

bool isGame(int a) { return a >= 30 && a <= 33; }
bool bgTimerActive() { return swRun || cdState == 1; }

uint32_t rs = 2463534242UL;
inline uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }

void setTzEnv() {
  int off = (int)S.tz - 12;
  char b[16]; snprintf(b, sizeof(b), "UTC%+d", -off);
  setenv("TZ", b, 1); tzset();
}
void applyContrast() {
  uint8_t lv = (S.night && nightNow) ? BRIGHT_LV[0] : BRIGHT_LV[S.bright];
  d.ssd1306_command(SSD1306_SETCONTRAST);
  d.ssd1306_command(lv);
}
void applyHw() {
  d.invertDisplay(S.invert);
  d.setRotation(S.rot ? 2 : 0);
  applyContrast();
  int want = S.cpu ? 160 : 80;
  if (cpuNow != want) { setCpuFrequencyMhz(want); cpuNow = want; }
}

// ================= КНОПКИ =================
const uint8_t BTN[3] = {BTN_A, BTN_B, BTN_OK};
bool cur[3], prv[3];
uint32_t since[3], nextRep[3];
bool longFired = false, clickEvt = false;

void readButtons() {
  for (int i = 0; i < 3; i++) {
    prv[i] = cur[i];
    cur[i] = !digitalRead(BTN[i]);
    if (cur[i] && !prv[i]) since[i] = millis();
  }
  clickEvt = (!cur[2] && prv[2] && !longFired && millis() - since[2] < 700);
}
bool clicked() { return clickEvt; }
bool pressed(int i) { return cur[i] && !prv[i]; }
bool held(int i) { return cur[i]; }
bool rep(int i) {
  if (pressed(i)) { nextRep[i] = millis() + 400; return true; }
  if (cur[i] && millis() >= nextRep[i]) { nextRep[i] = millis() + 90; return true; }
  return false;
}
bool okLong() {
  if (cur[2] && !longFired && millis() - since[2] > 700) { longFired = true; return true; }
  if (!cur[2]) longFired = false;
  return false;
}
void syncBtns() {
  for (int i = 0; i < 3; i++) prv[i] = cur[i];
  clickEvt = false;
  if (cur[2]) longFired = true;
}
void wakeDisp() {
  if (dispOff) {
    d.ssd1306_command(SSD1306_DISPLAYON); dispOff = false;
    int w = S.cpu ? 160 : 80; if (cpuNow != w) { setCpuFrequencyMhz(w); cpuNow = w; }
  }
  lastAct = millis();
}

// ================= WIFI (неблокирующий) =================
void saveBssid() {
  uint8_t* b = WiFi.BSSID();
  if (!b) return;
  uint8_t ch = WiFi.channel(), old[6];
  bool same = false;
  if (prefs.getBytesLength("wbs") == 6) {
    prefs.getBytes("wbs", old, 6);
    same = !memcmp(old, b, 6) && prefs.getUChar("wch", 0) == ch;
  }
  if (!same) { prefs.putBytes("wbs", b, 6); prefs.putUChar("wch", ch); }
}
void startWifi() {
  // Не используем сохранённые BSSID/канал: точка доступа могла сменить канал.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20);   // 20 МГц: стабильнее с точкой доступа телефона
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(true);                       // modem-sleep: меньше потребление и нагрев
  WiFi.setTxPower(PWR_LV[S.pwr]);

  wifiPinned = false;
  WiFi.disconnect(false, false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);          // обычное подключение с поиском сети

  wifiT0 = millis();
  lastRetry = wifiT0;
  wifiOn = true;
  apMode = false;
  netInit = false;

  if (!srvOn) {
    server.begin();
    srvOn = true;
  }
}
void stopWifi() {
  if (srvOn) { server.stop(); srvOn = false; }
  MDNS.end(); mdnsOk = false;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  wifiOn = false; apMode = false; netInit = false;
}
void applyNet() {
  if (S.wifi && !wifiOn) startWifi();
  else if (!S.wifi && wifiOn) stopWifi();
  else if (wifiOn) WiFi.setTxPower(PWR_LV[S.pwr]);
}
void netTick() {
  static uint32_t downSince = 0;
  if (!wifiOn) return;
  server.handleClient();
  uint32_t now = millis();
  if (WiFi.status() == WL_CONNECTED) {
    downSince = 0;
    if (!netInit) {
      netInit = true; netUpAt = now;
      configTime(0, 0, "time.google.com", "pool.ntp.org", "time.cloudflare.com");  // SNTP только после появления сети
      setTzEnv();
      if (!mdnsOk) { mdnsOk = MDNS.begin(MDNS_NAME); if (mdnsOk) MDNS.addService("http", "tcp", 80); }
      saveBssid();
      if (apMode) { WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); apMode = false; }
    }
  } else {
    netInit = false;
    if (!downSince) downSince = now ? now : 1;          // считаем время от момента потери связи
    // Если сеть не найдена 45 с подряд, поднимаем резервную точку доступа (раньше — мгновенно при любом сбое).
    if (!apMode && now - downSince > 45000 && now - wifiT0 > 45000) {
      WiFi.mode(WIFI_AP_STA);
      WiFi.softAP(AP_SSID, AP_PASS);
      WiFi.setTxPower(PWR_LV[S.pwr]);
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      apMode = true; lastRetry = now;
    } else if (now - lastRetry > 15000) { lastRetry = now; WiFi.reconnect(); }
  }
}
String ipStr() {
  if (WiFi.status() == WL_CONNECTED) return WiFi.localIP().toString();
  if (apMode) return WiFi.softAPIP().toString();
  return String("0.0.0.0");
}
// ================= ТЕКСТ: UTF-8, КИРИЛЛИЦА, МАТЕМАТИКА =================
void appendUtf8(String& o, uint32_t cp) {
  if (cp < 0x80) o += (char)cp;
  else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
  else { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}
uint32_t nextCp(const char* s, int n, int& i) {
  uint8_t c = s[i++];
  if (c < 0x80) return c;
  int len; uint32_t cp;
  if ((c & 0xE0) == 0xC0) { len = 1; cp = c & 0x1F; }
  else if ((c & 0xF0) == 0xE0) { len = 2; cp = c & 0x0F; }
  else if ((c & 0xF8) == 0xF0) { len = 3; cp = c & 0x07; }
  else return 0xFFFD;
  while (len-- && i < n && (((uint8_t)s[i]) & 0xC0) == 0x80) { cp = (cp << 6) | ((uint8_t)s[i] & 0x3F); i++; }
  return cp;
}
int u8len(const String& s) {
  int n = 0;
  for (unsigned i = 0; i < s.length(); i++) if ((((uint8_t)s[i]) & 0xC0) != 0x80) n++;
  return n;
}
int cpCount(const char* s) { int n = 0; for (; *s; s++) if ((((uint8_t)*s) & 0xC0) != 0x80) n++; return n; }
String u8sub(const String& s, int from, int cnt) {
  int cpi = -1; String o;
  for (unsigned i = 0; i < s.length(); i++) {
    if ((((uint8_t)s[i]) & 0xC0) != 0x80) cpi++;
    if (cpi >= from && cpi < from + cnt) o += s[i];
    else if (cpi >= from + cnt) break;
  }
  return o;
}
String oneLine(String s) { s.replace('\n', ' '); return s; }

// ---- глифы 5x7(+ выносные) : строки сверху вниз, бит4 = левая колонка ----
struct Gl { uint16_t cp; uint8_t r[8]; };
const Gl GLY[] = {
  {0xB0, {0b01100,0b10010,0b10010,0b01100,0,0,0,0}},
  {0xB1, {0,0b00100,0b00100,0b11111,0b00100,0b00100,0b11111,0}},
  {0xB7, {0,0,0,0,0b00100,0,0,0}},
  {0xD7, {0,0,0b10001,0b01010,0b00100,0b01010,0b10001,0}},
  {0xF7, {0,0,0b00100,0,0b11111,0,0b00100,0}},
  {0x131,{0,0,0b01100,0b00100,0b00100,0b00100,0b01110,0}},
  {0x394,{0b00100,0b00100,0b01010,0b01010,0b10001,0b10001,0b11111,0}},
  {0x398,{0b01110,0b10001,0b10001,0b11111,0b10001,0b10001,0b01110,0}},
  {0x39B,{0b00100,0b00100,0b01010,0b01010,0b10001,0b10001,0b10001,0}},
  {0x39E,{0b11111,0,0,0b01110,0,0,0b11111,0}},
  {0x3A3,{0b11111,0b10000,0b01000,0b00100,0b01000,0b10000,0b11111,0}},
  {0x3A6,{0b00100,0b01110,0b10101,0b10101,0b10101,0b01110,0b00100,0}},
  {0x3A8,{0b10101,0b10101,0b10101,0b10101,0b01110,0b00100,0b00100,0}},
  {0x3A9,{0b01110,0b10001,0b10001,0b10001,0b01010,0b01010,0b11011,0}},
  {0x3B1,{0,0,0b01101,0b10010,0b10010,0b10010,0b01101,0}},
  {0x3B2,{0b01100,0b10010,0b10010,0b11100,0b10010,0b10010,0b11100,0b10000}},
  {0x3B3,{0,0,0b10001,0b01010,0b01010,0b00100,0b00100,0b00100}},
  {0x3B4,{0b00110,0b01000,0b00100,0b01010,0b10001,0b10001,0b01110,0}},
  {0x3B5,{0,0,0b01110,0b10000,0b01100,0b10000,0b01110,0}},
  {0x3B6,{0b11110,0b00010,0b00100,0b01000,0b01000,0b01001,0b00110,0}},
  {0x3B7,{0,0,0b10110,0b11001,0b10001,0b10001,0b10001,0b00001}},
  {0x3B8,{0b01110,0b10001,0b10001,0b11111,0b10001,0b10001,0b01110,0}},
  {0x3B9,{0,0,0b01000,0b01000,0b01000,0b01001,0b00110,0}},
  {0x3BA,{0,0,0b10010,0b10100,0b11000,0b10100,0b10010,0}},
  {0x3BB,{0b10000,0b01000,0b00100,0b01010,0b01010,0b10001,0b10001,0}},
  {0x3BC,{0,0,0b10001,0b10001,0b10001,0b10011,0b11101,0b10000}},
  {0x3BD,{0,0,0b10001,0b10001,0b01010,0b01010,0b00100,0}},
  {0x3BE,{0b11111,0b10000,0b01110,0b10000,0b10000,0b01110,0b00001,0}},
  {0x3C0,{0,0,0b11111,0b01010,0b01010,0b01010,0b01001,0}},
  {0x3C1,{0,0,0b01110,0b10001,0b10001,0b11110,0b10000,0b10000}},
  {0x3C3,{0,0,0b01111,0b10010,0b10001,0b10001,0b01110,0}},
  {0x3C4,{0,0,0b11111,0b00100,0b00100,0b00100,0b00011,0}},
  {0x3C5,{0,0,0b10001,0b10001,0b10001,0b10001,0b01110,0}},
  {0x3C6,{0b00100,0b00100,0b01110,0b10101,0b10101,0b10101,0b01110,0b00100}},
  {0x3C7,{0,0,0b10001,0b01010,0b00100,0b01010,0b10001,0}},
  {0x3C8,{0b00100,0b00100,0b10101,0b10101,0b10101,0b01110,0b00100,0b00100}},
  {0x3C9,{0,0,0b10001,0b10001,0b10101,0b10101,0b01010,0}},
  {0x411,{0b11111,0b10000,0b10000,0b11110,0b10001,0b10001,0b11110,0}},
  {0x413,{0b11111,0b10000,0b10000,0b10000,0b10000,0b10000,0b10000,0}},
  {0x414,{0b01111,0b01001,0b01001,0b01001,0b01001,0b11111,0b10001,0}},
  {0x416,{0b10101,0b10101,0b10101,0b01110,0b10101,0b10101,0b10101,0}},
  {0x417,{0b01110,0b10001,0b00001,0b00110,0b00001,0b10001,0b01110,0}},
  {0x418,{0b10001,0b10001,0b10011,0b10101,0b11001,0b10001,0b10001,0}},
  {0x41B,{0b00111,0b01001,0b01001,0b01001,0b01001,0b01001,0b10001,0}},
  {0x41F,{0b11111,0b10001,0b10001,0b10001,0b10001,0b10001,0b10001,0}},
  {0x423,{0b10001,0b10001,0b10001,0b01111,0b00001,0b10001,0b01110,0}},
  {0x424,{0b00100,0b01110,0b10101,0b10101,0b10101,0b01110,0b00100,0}},
  {0x426,{0b10010,0b10010,0b10010,0b10010,0b10010,0b11111,0b00001,0}},
  {0x427,{0b10001,0b10001,0b10001,0b01111,0b00001,0b00001,0b00001,0}},
  {0x428,{0b10101,0b10101,0b10101,0b10101,0b10101,0b10101,0b11111,0}},
  {0x429,{0b10101,0b10101,0b10101,0b10101,0b10101,0b11111,0b00001,0}},
  {0x42A,{0b11000,0b01000,0b01000,0b01110,0b01001,0b01001,0b01110,0}},
  {0x42B,{0b10001,0b10001,0b10001,0b11001,0b10101,0b10101,0b11001,0}},
  {0x42C,{0b10000,0b10000,0b10000,0b11110,0b10001,0b10001,0b11110,0}},
  {0x42D,{0b01110,0b10001,0b00001,0b00111,0b00001,0b10001,0b01110,0}},
  {0x42E,{0b10010,0b10101,0b10101,0b11101,0b10101,0b10101,0b10010,0}},
  {0x42F,{0b01111,0b10001,0b10001,0b01111,0b00101,0b01001,0b10001,0}},
  {0x431,{0b00110,0b01000,0b11110,0b10001,0b10001,0b10001,0b01110,0}},
  {0x432,{0,0,0b11110,0b10001,0b11110,0b10001,0b11110,0}},
  {0x433,{0,0,0b11111,0b10000,0b10000,0b10000,0b10000,0}},
  {0x434,{0,0,0b01111,0b01001,0b01001,0b01001,0b11111,0b10001}},
  {0x436,{0,0,0b10101,0b10101,0b01110,0b10101,0b10101,0}},
  {0x437,{0,0,0b11110,0b00001,0b01110,0b00001,0b11110,0}},
  {0x438,{0,0,0b10001,0b10011,0b10101,0b11001,0b10001,0}},
  {0x43A,{0,0,0b10001,0b10010,0b11100,0b10010,0b10001,0}},
  {0x43B,{0,0,0b00111,0b01001,0b01001,0b01001,0b10001,0}},
  {0x43C,{0,0,0b10001,0b11011,0b10101,0b10001,0b10001,0}},
  {0x43D,{0,0,0b10001,0b10001,0b11111,0b10001,0b10001,0}},
  {0x43F,{0,0,0b11111,0b10001,0b10001,0b10001,0b10001,0}},
  {0x442,{0,0,0b11111,0b00100,0b00100,0b00100,0b00100,0}},
  {0x444,{0b00100,0b00100,0b01110,0b10101,0b10101,0b10101,0b01110,0b00100}},
  {0x446,{0,0,0b10010,0b10010,0b10010,0b10010,0b11111,0b00001}},
  {0x447,{0,0,0b10001,0b10001,0b01111,0b00001,0b00001,0}},
  {0x448,{0,0,0b10101,0b10101,0b10101,0b10101,0b11111,0}},
  {0x449,{0,0,0b10101,0b10101,0b10101,0b10101,0b11111,0b00001}},
  {0x44A,{0,0,0b11000,0b01000,0b01110,0b01001,0b01110,0}},
  {0x44B,{0,0,0b10001,0b10001,0b11001,0b10101,0b11001,0}},
  {0x44C,{0,0,0b10000,0b10000,0b11110,0b10001,0b11110,0}},
  {0x44D,{0,0,0b11110,0b00001,0b00111,0b00001,0b11110,0}},
  {0x44E,{0,0,0b10010,0b10101,0b11101,0b10101,0b10010,0}},
  {0x44F,{0,0,0b01111,0b10001,0b01111,0b01001,0b10001,0}},
  {0x4A2,{0b10001,0b10001,0b10001,0b11111,0b10001,0b10001,0b10001,0b00001}},
  {0x4A3,{0,0,0b10001,0b10001,0b11111,0b10001,0b10001,0b00001}},
  {0x4AE,{0b10001,0b10001,0b01010,0b00100,0b00100,0b00100,0b00100,0}},
  {0x4AF,{0,0,0b10001,0b10001,0b01111,0b00001,0b01110,0}},
  {0x4E8,{0b01110,0b10001,0b10001,0b11111,0b10001,0b10001,0b01110,0}},
  {0x4E9,{0,0,0b01110,0b10001,0b11111,0b10001,0b01110,0}},
  {0x2032,{0b00100,0b00100,0b01000,0,0,0,0,0}},
  {0x210F,{0b10000,0b11100,0b10110,0b11001,0b10001,0b10001,0b10001,0}},
  {0x2190,{0,0,0b00100,0b01000,0b11111,0b01000,0b00100,0}},
  {0x2191,{0b00100,0b01110,0b10101,0b00100,0b00100,0b00100,0b00100,0}},
  {0x2192,{0,0,0b00100,0b00010,0b11111,0b00010,0b00100,0}},
  {0x2193,{0b00100,0b00100,0b00100,0b00100,0b10101,0b01110,0b00100,0}},
  {0x2200,{0b10001,0b10001,0b01010,0b11111,0b01010,0b00100,0b00100,0}},
  {0x2202,{0b00110,0b00001,0b01111,0b10001,0b10001,0b10001,0b01110,0}},
  {0x2203,{0b11111,0b00001,0b00001,0b01111,0b00001,0b00001,0b11111,0}},
  {0x2205,{0b00001,0b01110,0b10011,0b10101,0b11001,0b01110,0b10000,0}},
  {0x2207,{0b11111,0b10001,0b10001,0b01010,0b01010,0b00100,0b00100,0}},
  {0x2208,{0,0,0b01110,0b10000,0b11110,0b10000,0b01110,0}},
  {0x220F,{0b11111,0b01010,0b01010,0b01010,0b01010,0b01010,0b11011,0}},
  {0x2211,{0b11111,0b10000,0b01000,0b00100,0b01000,0b10000,0b11111,0}},
  {0x2213,{0,0b11111,0,0b00100,0b11111,0b00100,0,0}},
  {0x221A,{0b00111,0b00100,0b00100,0b00100,0b00100,0b10100,0b01100,0}},
  {0x221E,{0,0,0b01010,0b10101,0b10101,0b10101,0b01010,0}},
  {0x2220,{0,0b00001,0b00010,0b00100,0b01000,0b10000,0b11111,0}},
  {0x2225,{0,0b01010,0b01010,0b01010,0b01010,0b01010,0b01010,0}},
  {0x2227,{0,0,0b00100,0b01010,0b10001,0,0,0}},
  {0x2228,{0,0,0b10001,0b01010,0b00100,0,0,0}},
  {0x2229,{0,0,0b01110,0b10001,0b10001,0b10001,0b10001,0}},
  {0x222A,{0,0,0b10001,0b10001,0b10001,0b10001,0b01110,0}},
  {0x222B,{0b00011,0b00100,0b00100,0b00100,0b00100,0b00100,0b00100,0b11000}},
  {0x2248,{0,0,0b01101,0b10010,0,0b01101,0b10010,0}},
  {0x2260,{0b00001,0b00010,0b11111,0b00100,0b11111,0b01000,0b10000,0}},
  {0x2261,{0,0,0b11111,0,0b11111,0,0b11111,0}},
  {0x2264,{0b00010,0b00100,0b01000,0b00100,0b00010,0,0b11111,0}},
  {0x2265,{0b01000,0b00100,0b00010,0b00100,0b01000,0,0b11111,0}},
  {0x2282,{0,0,0b00111,0b01000,0b01000,0b01000,0b00111,0}},
  {0x2283,{0,0,0b11100,0b00010,0b00010,0b00010,0b11100,0}},
  {0x22A5,{0,0b00100,0b00100,0b00100,0b00100,0b00100,0b11111,0}}
};
#define GL_N (sizeof(GLY) / sizeof(GLY[0]))
const uint8_t GL_BOX[8] = {0b11111,0b10001,0b10001,0b10001,0b10001,0b10001,0b11111,0};

int findGl(uint32_t c) {
  int lo = 0, hi = (int)GL_N - 1;
  while (lo <= hi) {
    int m = (lo + hi) >> 1; uint16_t k = GLY[m].cp;
    if (k == c) return m;
    if (k < c) lo = m + 1; else hi = m - 1;
  }
  return -1;
}
// ---- мелкий шрифт 3x5 для степеней/индексов ----
const uint8_t TINY[56][5] = {
  {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},{7,4,7,1,7},{7,4,7,5,7},{7,1,1,2,2},{7,5,7,5,7},{7,5,7,1,7},
  {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},{7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,2},
  {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{6,5,5,5,5},{2,5,5,5,2},{6,5,6,4,4},{2,5,5,6,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},
  {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},{7,1,2,4,7},
  {0,2,7,2,0},{0,0,7,0,0},{0,7,0,7,0},{1,2,2,2,1},{4,2,2,2,4},{0,0,0,2,4},{0,0,0,0,2},{0,5,2,5,0},{1,1,2,4,4},
  {7,5,5,5,5},{2,5,7,5,2},{3,5,5,5,3},{6,5,6,5,6},{4,2,2,5,5},{5,5,5,7,4},{0,5,5,7,7},{2,2,5,5,7},{2,7,5,7,2},
  {2,5,0,0,0},{0,0,0,0,7}
};
int tinyIdx(uint32_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'z') return 10 + c - 'a';
  if (c >= 'A' && c <= 'Z') return 10 + c - 'A';
  switch (c) {
    case '+': return 36; case '-': return 37; case '=': return 38; case '(': return 39; case ')': return 40;
    case ',': return 41; case '.': return 42; case '*': return 43; case '/': return 44; case '^': return 54; case '_': return 55;
  }
  return -1;
}
uint32_t remapCp(uint32_t c) {
  switch (c) {
    case 0xB5: return 0x3BC; case 0x3C2: return 0x3C3; case 0x3D5: return 0x3C6; case 0x3D1: return 0x3B8;
    case 0x3F5: return 0x3B5; case 0x393: return 0x413; case 0x3A0: return 0x41F; case 0x2206: return 0x394;
    case 0x2126: return 0x3A9; case 0x22C5: case 0x2219: return 0xB7;
  }
  return c;
}
int tinyIdxCp(uint32_t c) {
  if (c < 128) return tinyIdx(c);
  switch (c) {
    case 0x3C0: return 45; case 0x3B8: return 46; case 0x3B1: return 47; case 0x3B2: return 48; case 0x3BB: return 49;
    case 0x3BC: return 50; case 0x3C9: return 51; case 0x394: return 52; case 0x3C6: return 53;
  }
  return -1;
}
void tinyDraw(int i, int x, int y, uint16_t col) {
  for (int r = 0; r < 5; r++) { uint8_t b = TINY[i][r]; if (!b) continue; for (int c = 0; c < 3; c++) if (b & (4 >> c)) d.drawPixel(x + c, y + r, col); }
}
void tinyInf(int x, int y, uint16_t col) {
  d.drawPixel(x + 1, y, col); d.drawPixel(x + 3, y, col);
  d.drawPixel(x, y + 1, col); d.drawPixel(x + 2, y + 1, col); d.drawPixel(x + 4, y + 1, col);
  d.drawPixel(x + 1, y + 2, col); d.drawPixel(x + 3, y + 2, col);
}
bool supSubCp(uint32_t cp, char& ch, int& mode) {
  if (cp == 0xB2) { ch = '2'; mode = 1; return true; }
  if (cp == 0xB3) { ch = '3'; mode = 1; return true; }
  if (cp == 0xB9) { ch = '1'; mode = 1; return true; }
  if (cp >= 0x2070 && cp <= 0x207F) {
    static const char m[] = "0i??456789+-=()n";
    char c = m[cp - 0x2070]; if (c == '?') return false;
    ch = c; mode = 1; return true;
  }
  if (cp >= 0x2080 && cp <= 0x208E) { static const char m[] = "0123456789+-=()"; ch = m[cp - 0x2080]; mode = 2; return true; }
  if (cp >= 0x2090 && cp <= 0x209C) {
    static const char m[] = "aeox?hklmnpst";
    char c = m[cp - 0x2090]; if (c == '?') return false;
    ch = c; mode = 2; return true;
  }
  return false;
}
char lookalike(uint32_t c) {
  switch (c) {
    case 0x410: case 0x391: return 'A'; case 0x412: case 0x392: return 'B'; case 0x415: case 0x395: return 'E';
    case 0x41A: case 0x39A: return 'K'; case 0x41C: case 0x39C: return 'M'; case 0x41D: case 0x397: return 'H';
    case 0x41E: case 0x39F: return 'O'; case 0x420: case 0x3A1: return 'P'; case 0x421: return 'C';
    case 0x422: case 0x3A4: return 'T'; case 0x425: case 0x3A7: return 'X'; case 0x396: return 'Z'; case 0x399: return 'I';
    case 0x3A5: return 'Y';
    case 0x430: return 'a'; case 0x441: return 'c'; case 0x435: return 'e'; case 0x43E: case 0x3BF: return 'o';
    case 0x440: return 'p'; case 0x445: return 'x'; case 0x443: return 'y'; case 0x2113: return 'l';
    case 0x211D: return 'R'; case 0x2115: return 'N'; case 0x2124: return 'Z'; case 0x211A: return 'Q'; case 0x2102: return 'C';
    case 0x2212: case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: return '-';
    case 0x2018: case 0x2019: case 0x201A: return '\''; case 0x201C: case 0x201D: case 0x201E: return '"';
    case 0x2022: case 0x2217: return '*'; case 0x2215: return '/'; case 0x2223: return '|';
    case 0xA0: case 0x2009: case 0x200A: case 0x202F: case 0x2002: case 0x2003: return ' ';
  }
  return 0;
}
const char* alias2(uint32_t c) {
  switch (c) {
    case 0xBC: return "1/4"; case 0xBD: return "1/2"; case 0xBE: return "3/4";
    case 0xA9: return "(c)"; case 0xAE: return "(R)"; case 0xAB: return "<<"; case 0xBB: return ">>";
    case 0x20AC: return "EUR"; case 0x2116: return "No"; case 0x2026: return "...";
    case 0x2030: return "%o"; case 0x2031: return "%oo"; case 0x2033: return "''"; case 0x2034: return "'''";
    case 0x2122: return "TM"; case 0x2103: return "degC"; case 0x2109: return "degF";

    case 0x2204: return "!E"; case 0x2209: return "!in"; case 0x220C: return "!ni";
    case 0x2214: return "+."; case 0x2216: return "\\"; case 0x2217: return "*";
    case 0x2218: return "o"; case 0x221C: return "cbrt"; case 0x2224: return "!|"; case 0x2226: return "!||";
    case 0x222C: return "\u222B\u222B"; case 0x222D: return "\u222B\u222B\u222B"; case 0x222E: return "\u222B";
    case 0x222F: return "Int2"; case 0x2230: return "Int3"; case 0x2234: return ".:."; case 0x2235: return ":.";
    case 0x2236: return ":"; case 0x2237: return "::"; case 0x2239: return ".-."; case 0x223B: return "~";
    case 0x223C: return "~"; case 0x223D: return "~"; case 0x223E: return "~"; case 0x223F: return "~";
    case 0x2241: return "!~"; case 0x2242: return "~="; case 0x2243: return "~="; case 0x2244: return "!~=";
    case 0x2245: return "=~"; case 0x2246: return "=~"; case 0x2247: return "!~="; case 0x2249: return "!~";
    case 0x224A: return "~="; case 0x224B: return "~~~"; case 0x224C: return "=="; case 0x224D: return "~=";
    case 0x2250: return ":="; case 0x2251: return "=?"; case 0x2252: return "~="; case 0x2253: return "~=";
    case 0x2254: return ":="; case 0x2255: return "=:"; case 0x225F: return "?=";
    case 0x2262: return "!=="; case 0x2266: return "<="; case 0x2267: return ">=";
    case 0x2268: return "<="; case 0x2269: return ">="; case 0x226A: return "<<"; case 0x226B: return ">>";
    case 0x226E: return "!<"; case 0x226F: return "!>"; case 0x2270: return "!<="; case 0x2271: return "!>=";
    case 0x2272: return "<~"; case 0x2273: return ">~"; case 0x2274: return "!<~"; case 0x2275: return "!>~";
    case 0x2276: return "<~"; case 0x2277: return ">~"; case 0x2278: return "!<~"; case 0x2279: return "!>~";
    case 0x227A: return "<"; case 0x227B: return ">"; case 0x227C: return "<="; case 0x227D: return ">=";
    case 0x227E: return "~<"; case 0x227F: return "~>"; case 0x2280: return "!<"; case 0x2281: return "!>";
    case 0x2284: return "!subset"; case 0x2285: return "!sup"; case 0x2286: return "C="; case 0x2287: return "D=";
    case 0x2288: return "!C="; case 0x2289: return "!D="; case 0x228A: return "C!="; case 0x228B: return "D!=";
    case 0x22A2: return "|-"; case 0x22A3: return "-|"; case 0x22A4: return "T"; case 0x22A6: return "|-";
    case 0x22A7: return "|="; case 0x22A8: return "|="; case 0x22A9: return "|=="; case 0x22AC: return "!|-";
    case 0x22AD: return "!|="; case 0x22C0: return "AND"; case 0x22C1: return "OR";
    case 0x22C2: return "cap"; case 0x22C3: return "cup"; case 0x22C4: return "<>"; case 0x22C6: return "*";
    case 0x2308: case 0x2309: return "ceil"; case 0x230A: case 0x230B: return "floor";
  }
  return NULL;
}
bool decomp(uint32_t c, uint32_t& base, int& mk) {
  switch (c) {
    case 0xC7: base = 'C'; mk = 3; return true;   case 0xE7: base = 'c'; mk = 3; return true;
    case 0x11E: base = 'G'; mk = 2; return true;  case 0x11F: base = 'g'; mk = 2; return true;
    case 0x130: base = 'I'; mk = 6; return true; case 0x131: base = 'i'; mk = 0; return true;
    case 0xD6: base = 'O'; mk = 1; return true;   case 0xF6: base = 'o'; mk = 1; return true;
    case 0x15E: base = 'S'; mk = 3; return true;  case 0x15F: base = 's'; mk = 3; return true;
    case 0xDC: base = 'U'; mk = 1; return true;   case 0xFC: base = 'u'; mk = 1; return true;
    case 0xC2: base = 'A'; mk = 4; return true;   case 0xE2: base = 'a'; mk = 4; return true;
    case 0xCE: base = 'I'; mk = 4; return true;   case 0xEE: base = 0x131; mk = 4; return true;
    case 0xDB: base = 'U'; mk = 4; return true;   case 0xFB: base = 'u'; mk = 4; return true;
    case 0xC4: base = 'A'; mk = 1; return true;   case 0xE4: base = 'a'; mk = 1; return true;
    case 0xC9: base = 'E'; mk = 5; return true;   case 0xE9: base = 'e'; mk = 5; return true;
    case 0x401: base = 'E'; mk = 1; return true;  case 0x451: base = 'e'; mk = 1; return true;
    case 0x419: base = 0x418; mk = 2; return true; case 0x439: base = 0x438; mk = 2; return true;
  }
  return false;
}
bool capBase(uint32_t b) { return (b >= 'A' && b <= 'Z') || (b >= 0x400 && b <= 0x42F); }
void drawMark(int m, int x, int y, bool cap, uint16_t col) {
  int t = cap ? y - 2 : y;
  switch (m) {
    case 1: d.drawPixel(x + 1, t, col); d.drawPixel(x + 3, t, col); break;
    case 2: d.drawPixel(x + 1, t, col); d.drawPixel(x + 3, t, col); d.drawPixel(x + 2, t + 1, col); break;
    case 3: d.drawPixel(x + 2, y + 7, col); d.drawPixel(x + 2, y + 8, col); d.drawPixel(x + 1, y + 8, col); break;
    case 4: d.drawPixel(x + 2, t, col); d.drawPixel(x + 1, t + 1, col); d.drawPixel(x + 3, t + 1, col); break;
    case 5: d.drawPixel(x + 3, t, col); d.drawPixel(x + 2, t + 1, col); break;
    case 6: d.drawPixel(x + 2, t, col); break;
  }
}
void overMark(int k, int x, int y, uint16_t col) {   // 1 черта, 2 вектор, 3 точка
  int t = y - 2;
  if (k == 1) d.drawFastHLine(x, t, 5, col);
  else if (k == 2) { d.drawFastHLine(x, t, 5, col); d.drawPixel(x + 3, t - 1, col); d.drawPixel(x + 3, t + 1, col); }
  else d.drawPixel(x + 2, t, col);
}
void blit(const uint8_t* r, int x, int y, uint16_t col) {
  for (int i = 0; i < 8; i++) { uint8_t b = r[i]; if (!b) continue; for (int c = 0; c < 5; c++) if (b & (0x10 >> c)) d.drawPixel(x + c, y + i, col); }
}
bool zeroW(uint32_t cp) { return cp == 0x200B || cp == 0xFEFF || cp == 0x200D || cp == 0xFE0F; }

// ширина символа в пикселях (должна совпадать с drawOne)
int cpWidth(uint32_t cp, int mode) {
  if (cp >= 0xE000 && cp <= 0xE005) return 0;
  if ((cp < 32 && cp != '\t') || zeroW(cp)) return 0;
  if (mode) { uint32_t c = remapCp(cp); if (c == 0x221E) return 6; if (tinyIdxCp(c) >= 0) return 4; }
  char ch; int sm;
  if (supSubCp(cp, ch, sm) && tinyIdxCp(ch) >= 0) return 4;
  uint32_t c = remapCp(cp);
  if (c >= 0x80) { const char* al = alias2(c); if (al) return cpCount(al) * 6; }
  return 6;
}
int drawOne(uint32_t cp, int x, int y, uint16_t col, int& mode, int& pend) {
  if (cp >= 0xE000 && cp <= 0xE005) {
    if (cp == 0xE000) mode = 1; else if (cp == 0xE001) mode = 2; else if (cp == 0xE002) mode = 0; else pend = cp - 0xE002;
    return 0;
  }
  if ((cp < 32 && cp != '\t') || zeroW(cp)) return 0;
  if (cp == '\t') cp = ' ';
  if (mode) {
    uint32_t c = remapCp(cp);
    if (c == 0x221E) { tinyInf(x, mode == 1 ? y : y + 3, col); return 6; }
    int ti = tinyIdxCp(c);
    if (ti >= 0) { tinyDraw(ti, x, mode == 1 ? y : y + 4, col); return 4; }
  }
  char ch; int sm;
  if (supSubCp(cp, ch, sm)) { int ti = tinyIdx(ch); if (ti >= 0) { tinyDraw(ti, x, sm == 1 ? y : y + 4, col); return 4; } }
  if (pend) { overMark(pend, x, y, col); pend = 0; }
  if (cp < 0x80) { d.setCursor(x, y); d.setTextColor(col); d.write((uint8_t)cp); return 6; }
  uint32_t c = remapCp(cp);
  if (c < 0x80) { d.setCursor(x, y); d.setTextColor(col); d.write((uint8_t)c); return 6; }
  const char* al = alias2(c);
  if (al) {
    int n = strlen(al), i = 0, w = 0, m2 = 0, p2 = 0;
    while (i < n) { uint32_t k = nextCp(al, n, i); w += drawOne(k, x + w, y, col, m2, p2); }
    return w;
  }
  int gi = findGl(c);
  if (gi >= 0) { blit(GLY[gi].r, x, y, col); return 6; }
  char la = lookalike(c);
  if (la) { if (la != ' ') { d.setCursor(x, y); d.setTextColor(col); d.write((uint8_t)la); } return 6; }
  uint32_t base; int mk;
  if (decomp(c, base, mk)) { int m2 = 0, p2 = 0; drawOne(base, x, y, col, m2, p2); drawMark(mk, x, y, capBase(base), col); return 6; }
  blit(GL_BOX, x, y, col);
  return 6;
}
int drawRun(const char* s, int n, int x, int y, uint16_t col) {
  int i = 0, mode = 0, pend = 0;
  while (i < n) { uint32_t cp = nextCp(s, n, i); x += drawOne(cp, x, y, col, mode, pend); }
  return x;
}
int textW(const char* s, int n) {
  int i = 0, w = 0, mode = 0;
  while (i < n) {
    uint32_t cp = nextCp(s, n, i);
    if (cp == 0xE000) mode = 1; else if (cp == 0xE001) mode = 2; else if (cp == 0xE002) mode = 0;
    w += cpWidth(cp, mode);
  }
  return w;
}
int textW(const String& s) { return textW(s.c_str(), s.length()); }
void printU(const String& s, uint16_t col = WHITE) {
  int x = d.getCursorX(), y = d.getCursorY();
  int e = drawRun(s.c_str(), s.length(), x, y, col);
  d.setCursor(e, y); d.setTextColor(WHITE);
}
String fitStr(const String& s, int maxW) {
  const char* p = s.c_str(); int n = s.length(), i = 0, w = 0, mode = 0;
  while (i < n) {
    int st = i; uint32_t cp = nextCp(p, n, i);
    if (cp == 0xE000) mode = 1; else if (cp == 0xE001) mode = 2; else if (cp == 0xE002) mode = 0;
    int a = cpWidth(cp, mode);
    if (w + a > maxW) return s.substring(0, st);
    w += a;
  }
  return s;
}

// ---- конвертер разметки (LaTeX-подобной) -> текст с маркерами E000.. ----
// E000 = начало степени, E001 = начало индекса, E002 = конец, E003 черта, E004 вектор, E005 точка
struct Mac { const char* n; const char* v; };
const Mac MAC[] = {
  {"alpha","α"},{"beta","β"},{"gamma","γ"},{"delta","δ"},{"epsilon","ε"},{"varepsilon","ε"},{"zeta","ζ"},{"eta","η"},
  {"theta","θ"},{"vartheta","θ"},{"iota","ι"},{"kappa","κ"},{"lambda","λ"},{"mu","μ"},{"nu","ν"},{"xi","ξ"},{"pi","π"},
  {"rho","ρ"},{"sigma","σ"},{"tau","τ"},{"upsilon","υ"},{"phi","φ"},{"varphi","φ"},{"chi","χ"},{"psi","ψ"},{"omega","ω"},
  {"Gamma","Γ"},{"Delta","Δ"},{"Theta","Θ"},{"Lambda","Λ"},{"Xi","Ξ"},{"Pi","Π"},{"Sigma","Σ"},{"Phi","Φ"},{"Psi","Ψ"},{"Omega","Ω"},
  {"int","∫"},{"iint","∫∫"},{"iiint","∫∫∫"},{"oint","∫"},{"partial","∂"},{"nabla","∇"},{"sum","∑"},{"prod","∏"},{"infty","∞"},
  {"pm","±"},{"mp","∓"},{"times","×"},{"div","÷"},{"cdot","·"},{"circ","°"},{"deg","°"},{"degree","°"},{"approx","≈"},
  {"neq","≠"},{"ne","≠"},{"equiv","≡"},{"leq","≤"},{"le","≤"},{"geq","≥"},{"ge","≥"},{"ll","<<"},{"gg",">>"},{"propto","~"},
  {"in","∈"},{"subset","⊂"},{"supset","⊃"},{"cup","∪"},{"cap","∩"},{"forall","∀"},{"exists","∃"},{"emptyset","∅"},
  {"land","∧"},{"lor","∨"},{"wedge","∧"},{"vee","∨"},{"angle","∠"},{"perp","⊥"},{"parallel","∥"},{"hbar","ℏ"},{"ell","l"},
  {"prime","′"},{"to","→"},{"rightarrow","→"},{"leftarrow","←"},{"uparrow","↑"},{"downarrow","↓"},{"Rightarrow","=>"},
  {"Leftrightarrow","<=>"},{"leftrightarrow","<->"},{"implies","=>"},{"iff","<=>"},{"sim","~"},{"approx","≈"},
  {"sin","sin"},{"cos","cos"},{"tan","tan"},{"cot","cot"},{"sec","sec"},{"csc","csc"},{"arcsin","arcsin"},{"arccos","arccos"},
  {"arctan","arctan"},{"sinh","sinh"},{"cosh","cosh"},{"tanh","tanh"},{"ln","ln"},{"log","log"},{"exp","exp"},{"lim","lim"},
  {"max","max"},{"min","min"},{"det","det"},{"dim","dim"},{"ker","ker"},{"sup","sup"},{"inf","inf"},{"mod","mod"},{"gcd","gcd"},
  {"ldots","..."},{"dots","..."},{"cdots","..."},{"quad","  "},{"qquad","    "}
};
#define MAC_N (sizeof(MAC) / sizeof(MAC[0]))

String conv(const String& s, int depth);
String grpOf(const String& s, int& i) {          // s[i]=='{'
  int depth = 0, st = i + 1, n = s.length();
  for (; i < n; i++) {
    char c = s[i];
    if (c == '\\') { i++; continue; }
    if (c == '{') depth++;
    else if (c == '}') { depth--; if (depth == 0) { String g = s.substring(st, i); i++; return g; } }
  }
  return s.substring(st);
}
void skipSp(const String& s, int& i) { while (i < (int)s.length() && s[i] == ' ') i++; }
String scriptArg(const String& s, int& i) {
  int n = s.length();
  if (i >= n) return "";
  char c = s[i];
  if (c == '{') return grpOf(s, i);
  if (c == '\\') {
    int j = i + 1; while (j < n && isalpha((uint8_t)s[j])) j++;
    if (j == i + 1) j = min(n, i + 2);
    String t = s.substring(i, j); i = j; return t;
  }
  if (c == '+' || c == '-') {
    int j = i + 1;
    if (j < n && (isdigit((uint8_t)s[j]) || isalpha((uint8_t)s[j]))) {
      int k = j;
      if (isdigit((uint8_t)s[k])) { while (k < n && isdigit((uint8_t)s[k])) k++; } else k++;
      String t = s.substring(i, k); i = k; return t;
    }
    i++; return String(c);
  }
  if (isdigit((uint8_t)c)) { int j = i; while (j < n && isdigit((uint8_t)s[j])) j++; String t = s.substring(i, j); i = j; return t; }
  int j = i + 1; while (j < n && (((uint8_t)s[j]) & 0xC0) == 0x80) j++;
  String t = s.substring(i, j); i = j; return t;
}
bool simpleTok(const String& a) {
  for (unsigned k = 0; k < a.length(); k++) { char c = a[k]; if (c == ' ' || c == '+' || c == '-' || c == '*' || c == '/' || c == '=' || c == '(' || c == ')' || c == ',') return false; }
  return true;
}
String applyMark(const String& A, uint32_t mk) {
  String o; const char* p = A.c_str(); int n = A.length(), i = 0;
  while (i < n) {
    int st = i; uint32_t cp = nextCp(p, n, i);
    if ((cp >= 0xE000 && cp <= 0xE005) || cp == ' ') o += A.substring(st, i);
    else { appendUtf8(o, mk); o += A.substring(st, i); }
  }
  return o;
}
String argOf(const String& s, int& i) { skipSp(s, i); return (i < (int)s.length() && s[i] == '{') ? grpOf(s, i) : scriptArg(s, i); }
void macro(const String& nm, const String& s, int& i, String& o, int depth) {
  int n = s.length();
  if (nm == "frac" || nm == "dfrac" || nm == "tfrac") {
    skipSp(s, i); String a = (i < n && s[i] == '{') ? grpOf(s, i) : String("");
    skipSp(s, i); String b = (i < n && s[i] == '{') ? grpOf(s, i) : String("");
    String A = conv(a, depth), B = conv(b, depth);
    o += simpleTok(A) ? A : "(" + A + ")"; o += "/"; o += simpleTok(B) ? B : "(" + B + ")";
  } else if (nm == "sqrt") {
    String idx = "";
    if (i < n && s[i] == '[') { int e = s.indexOf(']', i); if (e > 0) { idx = s.substring(i + 1, e); i = e + 1; } }
    String A = conv(argOf(s, i), depth);
    if (idx.length()) { appendUtf8(o, 0xE000); o += conv(idx, 1); appendUtf8(o, 0xE002); }
    o += "\u221A"; o += simpleTok(A) ? A : "(" + A + ")";
  } else if (nm == "vec" || nm == "bar" || nm == "overline" || nm == "dot" || nm == "ddot" || nm == "hat" || nm == "tilde") {
    String A = conv(argOf(s, i), depth);
    uint32_t mk = (nm == "vec") ? 0xE004 : (nm == "bar" || nm == "overline" || nm == "tilde") ? 0xE003 : 0xE005;
    o += applyMark(A, mk);
  } else if (nm == "text" || nm == "mathrm" || nm == "mathbf" || nm == "mathit" || nm == "mathcal" || nm == "mathbb" ||
             nm == "mathsf" || nm == "operatorname" || nm == "textbf" || nm == "boldsymbol" || nm == "mbox") {
    o += conv(argOf(s, i), depth);
  } else if (nm == "left" || nm == "right") {
    if (i < n && s[i] == '.') i++;
  } else if (nm == "big" || nm == "Big" || nm == "bigg" || nm == "Bigg" || nm == "displaystyle" || nm == "limits" || nm == "nolimits" || nm == "rm") {
  } else {
    for (unsigned k = 0; k < MAC_N; k++) if (nm == MAC[k].n) { o += MAC[k].v; return; }
    o += nm;
  }
}
String conv(const String& s, int depth) {
  String o; o.reserve(s.length() + 16);
  int n = s.length(), i = 0;
  while (i < n) {
    uint8_t c = s[i];
    if (c == '\r' || c == '$') { i++; continue; }
    if (c == '\t') { o += ' '; i++; continue; }
    if (c == '\\') {
      i++;
      if (i >= n) { o += '\\'; break; }
      if (isalpha((uint8_t)s[i])) {
        int j = i; while (j < n && isalpha((uint8_t)s[j])) j++;
        String nm = s.substring(i, j); i = j;
        macro(nm, s, i, o, depth);
      } else {
        char e = s[i++];
        if (e == ',' || e == ';' || e == ':' || e == ' ') o += ' ';
        else if (e == '!') {}
        else if (e == '\\') o += '\n';
        else o += e;
      }
      continue;
    }
    if (c == '^' || c == '_') {
      i++;
      String a = scriptArg(s, i);
      if (depth > 0) { o += (char)c; o += conv(a, depth); }
      else { appendUtf8(o, c == '^' ? 0xE000 : 0xE001); o += conv(a, 1); appendUtf8(o, 0xE002); }
      continue;
    }
    if (i + 1 < n) {
      char c2 = s[i + 1];
      if (c == '<' && c2 == '=' && !(i + 2 < n && s[i + 2] == '>')) { o += "\u2264"; i += 2; continue; }
      if (c == '>' && c2 == '=') { o += "\u2265"; i += 2; continue; }
      if (c == '!' && c2 == '=') { o += "\u2260"; i += 2; continue; }
      if (c == '-' && c2 == '>') { o += "\u2192"; i += 2; continue; }
      if (c == '+' && c2 == '-') { o += "\u00B1"; i += 2; continue; }
      if (c == '~' && c2 == '=') { o += "\u2248"; i += 2; continue; }
    }
    o += (char)c; i++;
  }
  return o;
}

// ---- вспомогательные функции вывода ----
void ctext(const char* s, int y, int size = 1) {
  d.setTextSize(size);
  int w = strlen(s) * 6 * size;
  d.setCursor(max(0, (128 - w) / 2), y);
  d.print(s);
  d.setTextSize(1);
}
void cprint(const String& s, int y) {
  d.setCursor(max(0, (128 - textW(s)) / 2), y);
  printU(s);
}
void rtext(const String& s, int xr, int y, uint16_t col = WHITE) {
  d.setCursor(xr - textW(s), y);
  printU(s, col);
}
// ================= ПРИМИТИВЫ ИНТЕРФЕЙСА =================
void dotted(int y) { for (int x = 0; x < 128; x += 3) d.drawPixel(x, y, WHITE); }

void wifiIcon(int x, int y) {
  if (!wifiOn || WiFi.status() != WL_CONNECTED) { d.setCursor(x, y); d.print(apMode ? "AP" : "x"); return; }
  int r = WiFi.RSSI();
  int bars = r > -55 ? 4 : r > -65 ? 3 : r > -75 ? 2 : 1;
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    if (i < bars) d.fillRect(x + i * 4, y + 8 - h, 3, h, WHITE);
    else d.drawRect(x + i * 4, y + 8 - h, 3, h, WHITE);
  }
}
void drawStatus() {
  if (bgTimerActive()) {
    d.fillTriangle(98, 1, 104, 1, 101, 4, WHITE);
    d.fillTriangle(98, 8, 104, 8, 101, 5, WHITE);
  }
  wifiIcon(110, 0);
}
bool getTm(struct tm& ti) { return getLocalTime(&ti, 0); }
void fmtClock(char* buf, size_t n, const struct tm& ti, bool sec) {
  int h = ti.tm_hour;
  if (S.f12) {
    int hh = h % 12; if (hh == 0) hh = 12;
    if (sec) snprintf(buf, n, "%d:%02d:%02d", hh, ti.tm_min, ti.tm_sec);
    else snprintf(buf, n, "%d:%02d", hh, ti.tm_min);
  } else {
    if (sec) snprintf(buf, n, "%02d:%02d:%02d", h, ti.tm_min, ti.tm_sec);
    else snprintf(buf, n, "%02d:%02d", h, ti.tm_min);
  }
}
void drawBar(const String& title) {
  d.setTextSize(1); d.setTextColor(WHITE);
  d.setCursor(0, 0); printU(fitStr(title, 62));
  drawStatus();
  dotted(10);
}
void hints(const char* l, const char* c, const char* r) {
  d.setTextSize(1); d.setTextColor(WHITE);
  if (l && l[0]) { d.setCursor(0, 56); d.print(l); }
  if (c && c[0]) { d.setCursor((128 - (int)strlen(c) * 6) / 2, 56); d.print(c); }
  if (r && r[0]) { d.setCursor(128 - (int)strlen(r) * 6, 56); d.print(r); }
}
void pill(int cx, int y, int w, const char* t, bool sel) {
  int x = cx - w / 2;
  if (sel) d.fillRoundRect(x, y, w, 12, 5, WHITE); else d.drawRoundRect(x, y, w, 12, 5, WHITE);
  d.setTextColor(sel ? BLACK : WHITE);
  d.setCursor(cx - (int)strlen(t) * 3, y + 2); d.print(t);
  d.setTextColor(WHITE);
}
void drawScroll(int top, int total, int vis, int y0, int h) {
  if (total <= vis) return;
  int bh = max(5, h * vis / total);
  int by = y0 + (h - bh) * top / (total - vis);
  d.fillRect(126, by, 2, bh, WHITE);
}
void drawSpinner(int cx, int cy, int r) {
  int head = (millis() / 80) % 8;
  for (int i = 0; i < 8; i++) {
    float a = i * 0.7854f;
    int x = cx + (int)lroundf(sinf(a) * r), y = cy - (int)lroundf(cosf(a) * r);
    int k = (head - i + 8) % 8;
    if (k == 0) d.fillCircle(x, y, 2, WHITE);
    else if (k < 3) d.fillCircle(x, y, 1, WHITE);
    else d.drawPixel(x, y, WHITE);
  }
}
void drawList(const String& title, const char* const* lab, const char* const* val, int n, int sel) {
  d.clearDisplay();
  drawBar(title);
  int top = constrain(sel - 1, 0, max(0, n - 4));
  int rw = n > 4 ? 124 : 128;
  for (int i = 0; i < 4 && top + i < n; i++) {
    int y = 13 + i * 12;
    bool s = (top + i == sel);
    uint16_t col = s ? BLACK : WHITE;
    if (s) d.fillRoundRect(0, y, rw, 11, 3, WHITE);
    d.setCursor(6, y + 2); printU(String(lab[top + i]), col);
    if (val && val[top + i] && val[top + i][0]) rtext(String(val[top + i]), rw - 6, y + 2, col);
  }
  d.setTextColor(WHITE);
  drawScroll(top, n, 4, 13, 47);
  d.display();
}
int nav(int sel, int n) {
  if (n <= 0) return 0;
  if (rep(0)) { sel = (sel - 1 + n) % n; needDraw = true; }
  if (rep(1)) { sel = (sel + 1) % n; needDraw = true; }
  return sel;
}
void overBox(const char* title, const char* l1, const char* l2) {
  d.fillRoundRect(14, 10, 100, 46, 4, BLACK);
  d.drawRoundRect(14, 10, 100, 46, 4, WHITE);
  d.setTextColor(WHITE);
  ctext(title, 15); ctext(l1, 26); ctext(l2, 35); ctext("OK = RETRY", 45);
  d.display();
}
void overScreen(int score, int high) {
  char a[20], b[20];
  snprintf(a, 20, "SCORE %d", score); snprintf(b, 20, "BEST %d", high);
  overBox("GAME OVER", a, b);
}
void alarmModal(const char* l1, const char* l2, uint32_t ms) {
  wakeDisp();
  uint32_t st = millis();
  while (millis() - st < ms) {
    readButtons();
    if (pressed(0) || pressed(1) || pressed(2)) break;
    bool blink = ((millis() - st) / 350) % 2;
    d.invertDisplay(S.invert ^ blink);
    d.clearDisplay(); d.setTextColor(WHITE);
    d.drawRoundRect(0, 0, 128, 64, 5, WHITE);
    ctext(l1, 14, 2); ctext(l2, 36, 1); ctext("press any button", 50, 1);
    d.display();
    netTick();
    delay(40);
  }
  d.invertDisplay(S.invert);
  syncBtns();
  needDraw = true; lastAct = millis();
}

// ================= ЗАСТАВКА: МАНГА-ГЛАЗ И ПРОЦЕДУРНЫЙ ГЛИТЧ =================
#define EYE_FRAME_COUNT 1
#define EYE_FRAME_BYTES 1024
#define EYE_FRAME_RLE_BYTES 938
static const uint16_t eyeFrameOffsets[2] PROGMEM = { 0, 938 };
static const uint8_t eyeFrameDeltaRle[938] PROGMEM = {
  0x1C, 0x00, 0x01, 0x0C, 0x05, 0x00, 0x02, 0x01, 0x09, 0x00, 0x01, 0xE0, 0x01, 0xF0, 0x01, 0xF8,
  0x01, 0x78, 0x01, 0x3C, 0x01, 0x7C, 0x01, 0x7E, 0x02, 0x3F, 0x02, 0xBF, 0x01, 0x9F, 0x01, 0xDF,
  0x01, 0x5F, 0x01, 0x9F, 0x01, 0xDF, 0x02, 0xEF, 0x01, 0x6F, 0x01, 0x1F, 0x01, 0x6F, 0x01, 0x74,
  0x01, 0x20, 0x01, 0x06, 0x01, 0x08, 0x01, 0x33, 0x01, 0x12, 0x01, 0x00, 0x01, 0x10, 0x04, 0x00,
  0x01, 0x0A, 0x01, 0x08, 0x01, 0x00, 0x01, 0x20, 0x4B, 0x00, 0x01, 0x80, 0x05, 0x00, 0x01, 0x08,
  0x01, 0x3C, 0x01, 0x1C, 0x01, 0x0E, 0x01, 0x06, 0x01, 0x82, 0x01, 0x40, 0x01, 0xA0, 0x01, 0x80,
  0x02, 0x00, 0x01, 0x14, 0x01, 0x00, 0x01, 0x08, 0x01, 0x0C, 0x01, 0x0E, 0x01, 0x06, 0x01, 0x00,
  0x01, 0x07, 0x02, 0x03, 0x02, 0x01, 0x01, 0x80, 0x01, 0x01, 0x01, 0x80, 0x01, 0x00, 0x01, 0x80,
  0x01, 0x40, 0x01, 0x00, 0x01, 0x40, 0x01, 0x80, 0x01, 0x00, 0x01, 0xC0, 0x06, 0x00, 0x01, 0x10,
  0x01, 0x00, 0x01, 0xE0, 0x01, 0x90, 0x03, 0x00, 0x01, 0x60, 0x01, 0xE0, 0x01, 0xA0, 0x01, 0xC0,
  0x01, 0x80, 0x02, 0x00, 0x01, 0x80, 0x44, 0x00, 0x01, 0x3E, 0x01, 0xF8, 0x01, 0xC0, 0x04, 0x00,
  0x01, 0x1A, 0x01, 0x69, 0x01, 0x29, 0x01, 0x04, 0x05, 0x00, 0x01, 0xC0, 0x05, 0x00, 0x01, 0x20,
  0x01, 0x00, 0x01, 0x60, 0x01, 0x0A, 0x01, 0xD4, 0x01, 0x21, 0x01, 0x00, 0x01, 0x90, 0x01, 0x00,
  0x01, 0x08, 0x02, 0x00, 0x01, 0x04, 0x01, 0x80, 0x01, 0x22, 0x01, 0xC0, 0x01, 0xEA, 0x01, 0xE5,
  0x01, 0xC8, 0x01, 0xA1, 0x01, 0x04, 0x01, 0x00, 0x02, 0x1C, 0x01, 0x00, 0x01, 0x80, 0x02, 0xFF,
  0x01, 0xFE, 0x01, 0xFA, 0x01, 0xF0, 0x01, 0xE0, 0x01, 0x83, 0x01, 0x07, 0x01, 0x9F, 0x01, 0x3F,
  0x01, 0xFE, 0x01, 0xFC, 0x01, 0xF1, 0x08, 0x00, 0x01, 0x08, 0x01, 0x10, 0x01, 0x80, 0x13, 0x00,
  0x01, 0x18, 0x01, 0x60, 0x01, 0x80, 0x23, 0x00, 0x01, 0x43, 0x01, 0x1F, 0x01, 0x7F, 0x01, 0xBC,
  0x01, 0xC0, 0x04, 0x00, 0x01, 0x80, 0x01, 0xE0, 0x02, 0xF8, 0x01, 0xFE, 0x03, 0xFF, 0x01, 0xF8,
  0x01, 0xF0, 0x01, 0xE0, 0x01, 0xC0, 0x01, 0x80, 0x01, 0x00, 0x01, 0x01, 0x01, 0x04, 0x01, 0x2E,
  0x01, 0x3F, 0x01, 0x79, 0x01, 0x7E, 0x01, 0xFA, 0x01, 0xFC, 0x01, 0xF9, 0x01, 0xFE, 0x01, 0xE8,
  0x01, 0xFE, 0x01, 0x75, 0x01, 0x7A, 0x01, 0x3D, 0x01, 0x3F, 0x01, 0x1F, 0x01, 0x0F, 0x01, 0x87,
  0x01, 0x80, 0x01, 0xC0, 0x01, 0xF0, 0x01, 0xFC, 0x07, 0xFF, 0x01, 0x7F, 0x01, 0x3F, 0x01, 0x1C,
  0x01, 0x0B, 0x01, 0x04, 0x01, 0x01, 0x03, 0x00, 0x01, 0x10, 0x01, 0xD8, 0x01, 0xF8, 0x01, 0x64,
  0x01, 0x88, 0x01, 0x84, 0x01, 0x48, 0x01, 0x30, 0x01, 0x60, 0x01, 0x83, 0x01, 0x06, 0x01, 0x08,
  0x04, 0x00, 0x01, 0xC0, 0x0D, 0x00, 0x01, 0x01, 0x01, 0x04, 0x01, 0x20, 0x01, 0x80, 0x1F, 0x00,
  0x01, 0x03, 0x01, 0x0C, 0x01, 0x21, 0x01, 0x00, 0x01, 0x03, 0x01, 0x00, 0x01, 0x10, 0x01, 0xF0,
  0x01, 0xE0, 0x01, 0x40, 0x01, 0x01, 0x01, 0x86, 0x01, 0x0F, 0x04, 0x8F, 0x02, 0x9F, 0x02, 0x1F,
  0x03, 0x3F, 0x02, 0x3E, 0x01, 0x3C, 0x01, 0x7C, 0x01, 0x78, 0x01, 0x7C, 0x07, 0x78, 0x02, 0x7C,
  0x01, 0x3C, 0x01, 0x3E, 0x03, 0x3F, 0x03, 0x1F, 0x02, 0x0F, 0x01, 0x07, 0x01, 0x03, 0x01, 0x01,
  0x01, 0x85, 0x01, 0xC2, 0x02, 0x80, 0x01, 0xE0, 0x01, 0xF0, 0x01, 0xF8, 0x01, 0x79, 0x01, 0x38,
  0x01, 0x90, 0x01, 0xC6, 0x01, 0x67, 0x02, 0xF8, 0x01, 0xF6, 0x01, 0xEF, 0x01, 0xDF, 0x01, 0xBE,
  0x01, 0x7C, 0x01, 0xF8, 0x01, 0xF1, 0x01, 0xC3, 0x01, 0x84, 0x04, 0x00, 0x01, 0xE0, 0x01, 0xC0,
  0x01, 0x82, 0x01, 0x04, 0x01, 0x08, 0x0C, 0x00, 0x01, 0x01, 0x01, 0x0C, 0x13, 0x00, 0x01, 0x60,
  0x01, 0xC0, 0x01, 0x80, 0x0A, 0x00, 0x01, 0x18, 0x01, 0x30, 0x01, 0x40, 0x01, 0x00, 0x01, 0x40,
  0x01, 0x81, 0x01, 0x13, 0x01, 0x27, 0x01, 0x2F, 0x01, 0x3F, 0x01, 0x7E, 0x01, 0x7C, 0x01, 0xF3,
  0x01, 0xEF, 0x01, 0x9F, 0x03, 0xFF, 0x01, 0x7E, 0x02, 0xFF, 0x01, 0x7F, 0x01, 0xE0, 0x01, 0x06,
  0x01, 0x02, 0x02, 0x04, 0x01, 0x00, 0x01, 0xE0, 0x01, 0x60, 0x01, 0x68, 0x01, 0x60, 0x01, 0x70,
  0x01, 0x38, 0x02, 0x3C, 0x01, 0x30, 0x01, 0xF8, 0x02, 0xFA, 0x01, 0xFE, 0x01, 0xF8, 0x01, 0xFA,
  0x01, 0x7E, 0x01, 0x3C, 0x01, 0x7C, 0x03, 0xFF, 0x01, 0xFE, 0x03, 0xFF, 0x01, 0xF3, 0x01, 0xFB,
  0x01, 0xFD, 0x01, 0xFE, 0x02, 0xBF, 0x02, 0xFF, 0x01, 0xFE, 0x0A, 0xFF, 0x01, 0x0F, 0x02, 0x00,
  0x01, 0xF0, 0x01, 0x60, 0x01, 0x85, 0x01, 0x3F, 0x01, 0xEF, 0x01, 0xDF, 0x01, 0xFE, 0x01, 0x7C,
  0x01, 0x00, 0x01, 0x10, 0x0B, 0x00, 0x01, 0x40, 0x01, 0x80, 0x13, 0x00, 0x01, 0x03, 0x01, 0x07,
  0x01, 0x6C, 0x01, 0xD8, 0x01, 0xB0, 0x01, 0x60, 0x01, 0xE0, 0x01, 0xC0, 0x01, 0x80, 0x07, 0x00,
  0x01, 0x01, 0x01, 0x02, 0x01, 0x0C, 0x01, 0x11, 0x01, 0x03, 0x01, 0x0F, 0x01, 0x3E, 0x01, 0x7E,
  0x01, 0xFE, 0x03, 0xFD, 0x01, 0xFF, 0x01, 0xC0, 0x01, 0x00, 0x01, 0x03, 0x01, 0x02, 0x01, 0xC1,
  0x01, 0xC5, 0x01, 0xE0, 0x01, 0xC0, 0x04, 0x00, 0x01, 0x30, 0x01, 0x9C, 0x01, 0xF0, 0x01, 0x78,
  0x01, 0x7C, 0x01, 0x7E, 0x03, 0x3F, 0x02, 0xEF, 0x01, 0xFF, 0x01, 0xE1, 0x01, 0xC0, 0x01, 0x88,
  0x01, 0xC2, 0x01, 0xE0, 0x01, 0xF3, 0x05, 0xFF, 0x01, 0x0F, 0x11, 0xFF, 0x01, 0x1F, 0x01, 0x00,
  0x01, 0xF0, 0x02, 0xFF, 0x01, 0xFE, 0x01, 0xF8, 0x01, 0xE3, 0x01, 0xDE, 0x01, 0x7F, 0x01, 0x77,
  0x08, 0x00, 0x01, 0x38, 0x03, 0x00, 0x01, 0x60, 0x01, 0x3F, 0x01, 0x4C, 0x01, 0x90, 0x01, 0x04,
  0x01, 0x18, 0x01, 0x62, 0x01, 0xC4, 0x01, 0xA8, 0x01, 0x58, 0x01, 0xB0, 0x01, 0x60, 0x01, 0xC0,
  0x01, 0x80, 0x04, 0x00, 0x01, 0x01, 0x02, 0x00, 0x01, 0x40, 0x01, 0xC0, 0x01, 0x80, 0x03, 0x00,
  0x01, 0x09, 0x01, 0x07, 0x01, 0x0E, 0x01, 0x1F, 0x01, 0x3F, 0x01, 0xFF, 0x02, 0x7E, 0x01, 0xF6,
  0x01, 0xFC, 0x01, 0xF8, 0x01, 0xF0, 0x01, 0xE2, 0x01, 0xC2, 0x01, 0x84, 0x01, 0x1C, 0x01, 0x38,
  0x01, 0x70, 0x01, 0xE1, 0x02, 0xE0, 0x01, 0xE1, 0x02, 0xC7, 0x02, 0x8F, 0x02, 0x4F, 0x05, 0xDF,
  0x01, 0xC0, 0x03, 0x00, 0x01, 0x08, 0x01, 0x7D, 0x01, 0x7E, 0x01, 0x3E, 0x01, 0x7B, 0x01, 0xFC,
  0x02, 0xFE, 0x06, 0xFF, 0x01, 0x7F, 0x08, 0xFF, 0x01, 0xF6, 0x0E, 0xFF, 0x01, 0xFE, 0x01, 0x1F,
  0x01, 0xC0, 0x01, 0xF8, 0x08, 0xFF, 0x01, 0x03, 0x0F, 0x00,
};
static void applyEyeFrameDelta(uint8_t frame, uint8_t *buffer) {
  uint16_t pos = pgm_read_word(&eyeFrameOffsets[frame]);
  const uint16_t end = pgm_read_word(&eyeFrameOffsets[frame + 1]);
  uint16_t out = 0;
  while (pos < end && out < EYE_FRAME_BYTES) {
    uint8_t run = pgm_read_byte(&eyeFrameDeltaRle[pos++]);
    uint8_t value = pgm_read_byte(&eyeFrameDeltaRle[pos++]);
    while (run-- && out < EYE_FRAME_BYTES) buffer[out++] ^= value;
  }
}

#define SPLASH_FRAME_MS 50
#define SPLASH_REVEAL_FRAMES 32
#define SPLASH_GLITCH_START_FRAME 32
#define SPLASH_TRANSITION_START_FRAME 56
#define SPLASH_TRANSITION_FRAMES 12
#define SPLASH_TITLE_START_MS ((SPLASH_TRANSITION_START_FRAME + SPLASH_TRANSITION_FRAMES) * SPLASH_FRAME_MS)
#define SPLASH_TITLE_HOLD_MS 700

static uint16_t splashRandom(uint16_t &state) {
  state = (uint16_t)(state * 109u + 89u);
  return state;
}

static bool splashGetPixel(const uint8_t *buffer, uint8_t x, uint8_t y) {
  uint16_t index = (uint16_t)x + (uint16_t)(y >> 3) * 128u;
  return (buffer[index] & (uint8_t)(1u << (y & 7))) != 0;
}

static void splashSetPixel(uint8_t *buffer, uint8_t x, uint8_t y, bool on) {
  if (x >= 128 || y >= 64) return;
  uint16_t index = (uint16_t)x + (uint16_t)(y >> 3) * 128u;
  uint8_t mask = (uint8_t)(1u << (y & 7));
  if (on) buffer[index] |= mask;
  else buffer[index] &= (uint8_t)~mask;
}

static uint16_t splashPixelHash(uint8_t x, uint8_t y, uint8_t frame) {
  uint16_t value = (uint16_t)(x * 73u + y * 151u + (uint16_t)x * y * 17u +
                              0x0B35u + (uint16_t)frame * 313u);
  value ^= value >> 7;
  value = (uint16_t)(value * 109u + 89u);
  value ^= value >> 5;
  return value;
}

static void splashNoiseRibbon(uint8_t *buffer, uint8_t frame) {
  uint16_t state = (uint16_t)(0x37A9u + (uint16_t)frame * 197u);
  uint8_t pulse = (uint8_t)(frame % 12u);
  uint8_t width = (uint8_t)(28u + (pulse <= 6u ? pulse : 12u - pulse) * 4u);
  uint16_t span = (uint16_t)(128u - width);
  uint16_t travel = (uint16_t)frame * 5u % (span * 2u);
  uint8_t x = (uint8_t)(travel <= span ? travel : span * 2u - travel);
  uint8_t y = (uint8_t)((uint16_t)frame * 2u % 62u);

  // A three-pixel static ribbon sweeps diagonally across the fixed drawing.
  for (uint8_t row = 0; row < 3; ++row) {
    for (uint8_t dx = 0; dx < width; ++dx) {
      if (((dx + row * 3u + frame) & 3u) == 0) continue;
      splashSetPixel(buffer, (uint8_t)(x + dx), (uint8_t)(y + row),
                     (splashRandom(state) & 1u) != 0);
    }
  }
  // Loose specks trail the ribbon so the signal feels less like a rigid scanline.
  for (uint8_t i = 0; i < 20; ++i) {
    int px = (int)x + (int)(splashRandom(state) % (width + 32u)) - 16;
    int py = (int)y + (int)(splashRandom(state) % 11u) - 5;
    if (px >= 0 && px < 128 && py >= 0 && py < 64)
      splashSetPixel(buffer, (uint8_t)px, (uint8_t)py,
                     (splashRandom(state) & 1u) != 0);
  }

  // A second, shorter echo flashes in staggered bursts for a livelier signal.
  uint8_t beat = (uint8_t)(frame % 10u);
  if (beat < 3u) {
    uint8_t echoWidth = (uint8_t)(12u + beat * 8u);
    uint16_t echoSpan = (uint16_t)(128u - echoWidth);
    uint16_t echoTravel = (uint16_t)frame * 9u % (echoSpan * 2u);
    uint8_t echoX = (uint8_t)(echoTravel <= echoSpan ? echoTravel : echoSpan * 2u - echoTravel);
    uint8_t echoY = (uint8_t)((uint16_t)frame * 5u + 17u);
    echoY %= 63u;
    for (uint8_t row = 0; row < 2; ++row) {
      for (uint8_t dx = 0; dx < echoWidth; ++dx) {
        if (((dx + frame + row) & 1u) == 0) continue;
        splashSetPixel(buffer, (uint8_t)(echoX + dx),
                       (uint8_t)(echoY + row),
                       (splashRandom(state) & 1u) != 0);
      }
    }
    for (uint8_t i = 0; i < 8; ++i) {
      uint8_t px = (uint8_t)((echoX + splashRandom(state) % (echoWidth + 16u) + 120u) % 128u);
      uint8_t py = (uint8_t)((echoY + splashRandom(state) % 7u + 61u) % 64u);
      splashSetPixel(buffer, px, py, (splashRandom(state) & 1u) != 0);
    }
  }
}

static void renderSplashReveal(uint8_t frame, const uint8_t *still,
                               uint8_t *buffer) {
  const uint8_t lastRevealFrame = SPLASH_REVEAL_FRAMES - 2;
  if (frame > lastRevealFrame) {
    memcpy(buffer, still, EYE_FRAME_BYTES);
    splashNoiseRibbon(buffer, frame);
    return;
  }

  // Ease the still image out of a changing field of sparse one-bit static.
  uint16_t t = (uint16_t)frame * 255u / lastRevealFrame;
  uint16_t reveal = (uint16_t)((uint32_t)t * t * (765u - 2u * t) / 65025u);
  uint8_t noiseLimit = (uint8_t)((255u - reveal) * 46u / 255u);
  memset(buffer, 0, EYE_FRAME_BYTES);
  for (uint8_t y = 0; y < 64; ++y) {
    for (uint8_t x = 0; x < 128; ++x) {
      uint16_t rank = splashPixelHash(x, y, 0);
      if ((uint8_t)rank < reveal) {
        if (splashGetPixel(still, x, y)) splashSetPixel(buffer, x, y, true);
      } else if (noiseLimit) {
        uint16_t noise = splashPixelHash(x, y, (uint8_t)(frame + 1u));
        if ((uint8_t)noise < noiseLimit)
          splashSetPixel(buffer, x, y, (noise & 0x0100u) != 0);
      }
    }
  }
  splashNoiseRibbon(buffer, frame);
}

static void splashTear(uint8_t *buffer, const uint8_t *still, int y, int h,
                       int left, int width, int shift) {
  int right = left + width;
  if (left < 0) left = 0;
  if (right > 128) right = 128;
  if (right <= left) return;
  for (int yy = y; yy < y + h && yy < 64; ++yy) {
    if (yy < 0) continue;
    for (int x = left; x < right; ++x) {
      int sourceX = x - shift;
      if (sourceX < left) sourceX = left;
      if (sourceX >= right) sourceX = right - 1;
      splashSetPixel(buffer, (uint8_t)x, (uint8_t)yy,
                     splashGetPixel(still, (uint8_t)sourceX, (uint8_t)yy));
    }
  }
}

static void splashNoise(uint8_t *buffer, uint16_t &state, uint8_t count,
                        uint8_t yMin, uint8_t yMax) {
  if (yMax <= yMin) return;
  while (count--) {
    uint8_t x = (uint8_t)(splashRandom(state) % 128u);
    uint8_t y = (uint8_t)(yMin + splashRandom(state) % (yMax - yMin));
    splashSetPixel(buffer, x, y, (splashRandom(state) & 1u) != 0);
  }
}

static void splashStaticBand(uint8_t *buffer, uint16_t &state, int y, int h,
                             int left, int width) {
  int right = left + width;
  if (left < 0) left = 0;
  if (right > 128) right = 128;
  if (right <= left) return;
  for (int yy = y; yy < y + h && yy < 64; ++yy) {
    if (yy < 0) continue;
    for (int x = left; x < right; ++x)
      splashSetPixel(buffer, (uint8_t)x, (uint8_t)yy,
                     (splashRandom(state) & 1u) != 0);
  }
}

static void splashInvertBand(uint8_t *buffer, const uint8_t *still,
                             int y, int h, int left, int width) {
  int right = left + width;
  if (left < 0) left = 0;
  if (right > 128) right = 128;
  if (right <= left) return;
  for (int yy = y; yy < y + h && yy < 64; ++yy) {
    if (yy < 0) continue;
    for (int x = left; x < right; ++x)
      splashSetPixel(buffer, (uint8_t)x, (uint8_t)yy,
                     !splashGetPixel(still, (uint8_t)x, (uint8_t)yy));
  }
}

static void splashBlocks(uint8_t *buffer, uint16_t &state, uint8_t count) {
  while (count--) {
    uint8_t x = (uint8_t)(splashRandom(state) % 116u);
    uint8_t y = (uint8_t)(6u + splashRandom(state) % 52u);
    uint8_t width = (uint8_t)(7u + splashRandom(state) % 30u);
    uint8_t height = (uint8_t)(1u + splashRandom(state) % 4u);
    bool on = (splashRandom(state) & 1u) != 0;
    for (uint8_t row = 0; row < height && y + row < 64; ++row)
      for (uint16_t xx = x; xx < 128 && xx < (uint16_t)x + width; ++xx)
        splashSetPixel(buffer, (uint8_t)xx, (uint8_t)(y + row), on);
  }
}

static void splashBars(uint8_t *buffer, uint16_t &state, uint8_t count,
                       uint8_t yMin, uint8_t yMax, uint8_t maxWidth) {
  while (count--) {
    uint8_t x = (uint8_t)(splashRandom(state) % 112u);
    uint8_t y = (uint8_t)(yMin + splashRandom(state) % (yMax - yMin));
    uint8_t width = (uint8_t)(4u + splashRandom(state) % maxWidth);
    bool on = (splashRandom(state) & 1u) != 0;
    for (uint16_t xx = x; xx < 128 && xx < (uint16_t)x + width; ++xx)
      splashSetPixel(buffer, (uint8_t)xx, y, on);
  }
}

static bool splashFrameHasEffect(uint8_t frame) {
  (void)frame;
  return true;
}

static void renderSplashGlitch(uint8_t frame, const uint8_t *still,
                               uint8_t *buffer) {
  uint16_t state = (uint16_t)(0x0A53u + (uint16_t)frame * 173u);
  if (frame >= SPLASH_TRANSITION_START_FRAME) {
    uint8_t step = (uint8_t)(frame - (SPLASH_TRANSITION_START_FRAME - 1));
    if (step >= SPLASH_TRANSITION_FRAMES) {
      memset(buffer, 0, EYE_FRAME_BYTES);
      return;
    }
    // The still image breaks into increasingly dense horizontal signal cuts.
    for (uint8_t i = 0; i < (uint8_t)(step * 2); ++i) {
      uint8_t y = (uint8_t)(splashRandom(state) % 64u);
      uint8_t x = (uint8_t)(splashRandom(state) % 128u);
      uint8_t width = (uint8_t)(34u + splashRandom(state) % 94u);
      uint8_t height = (uint8_t)(1u + (step > 6 ? (splashRandom(state) % 3u) : 0u));
      for (uint8_t row = 0; row < height && y + row < 64; ++row)
        for (uint16_t xx = x; xx < 128 && xx < (uint16_t)x + width; ++xx)
          splashSetPixel(buffer, (uint8_t)xx, (uint8_t)(y + row), false);
    }
    splashNoise(buffer, state, (uint8_t)(step / 2), 4, 60);
    return;
  }

  splashNoiseRibbon(buffer, (uint8_t)(frame + SPLASH_GLITCH_START_FRAME));
  uint8_t phase = frame % 12;
  uint8_t burstY = (uint8_t)(6u + (((frame - phase) * 3u +
                                      (phase > 2 ? phase - 3u : 0u) * 9u) % 48u));
  if (phase == 3) {
    // A wide tear travels down the still illustration for three frames.
    splashTear(buffer, still, burstY, 2, 0, 128,
               (splashRandom(state) & 1u) ? 9 : -9);
    splashInvertBand(buffer, still, burstY + 2, 1, 12, 104);
    splashNoise(buffer, state, 7, (uint8_t)(burstY > 2 ? burstY - 2 : 0),
                (uint8_t)(burstY < 59 ? burstY + 4 : 64));
  } else if (phase == 4) {
    splashTear(buffer, still, burstY, 2, 0, 128,
               (splashRandom(state) & 1u) ? 13 : -13);
    splashTear(buffer, still, burstY + 3, 2, 18, 92,
               (splashRandom(state) & 1u) ? 7 : -7);
    splashStaticBand(buffer, state, burstY + 5, 1, 8, 112);
    splashBlocks(buffer, state, 2);
  } else if (phase == 5) {
    splashStaticBand(buffer, state, burstY, 2, 0, 128);
    splashInvertBand(buffer, still, burstY + 2, 1, 0, 128);
    splashBlocks(buffer, state, 3);
    splashNoise(buffer, state, 12, 4, 60);
  } else if (phase == 8) {
    uint8_t y = (uint8_t)(10u + splashRandom(state) % 42u);
    splashTear(buffer, still, y, 1, 0, 128,
               (splashRandom(state) & 1u) ? 6 : -6);
    splashBars(buffer, state, 3, 8, 58, 34);
  } else if (phase == 9) {
    uint8_t y = (uint8_t)(9u + splashRandom(state) % 44u);
    splashTear(buffer, still, y, 2, 0, 128,
               (splashRandom(state) & 1u) ? 11 : -11);
    splashTear(buffer, still, y + 4, 1, 24, 78,
               (splashRandom(state) & 1u) ? 5 : -5);
    splashInvertBand(buffer, still, y + 2, 1, 0, 128);
    splashNoise(buffer, state, 15, (uint8_t)(y > 3 ? y - 3 : 0),
                (uint8_t)(y < 57 ? y + 7 : 64));
  } else if (phase == 10) {
    splashBlocks(buffer, state, 2);
    splashNoise(buffer, state, 8, 6, 59);
    splashBars(buffer, state, 2, 12, 54, 26);
  }
}

static void drawSplashTitle(uint16_t elapsed, uint8_t titleFrame) {
  static const char top[] = "CYBERDECK";
  static const char bottom[] = "OS 5.0";
  d.clearDisplay();
  d.setTextColor(WHITE);

  uint8_t topCount = (uint8_t)(1u + elapsed / 40u);
  if (topCount > 9) topCount = 9;
  d.setTextSize(2); d.setCursor(10, 16);
  for (uint8_t i = 0; i < topCount; ++i) d.write((uint8_t)top[i]);

  if (elapsed >= 180) {
    uint8_t bottomCount = (uint8_t)(1u + (elapsed - 180u) / 35u);
    if (bottomCount > 6) bottomCount = 6;
    d.setTextSize(1); d.setCursor(50, 38);
    for (uint8_t i = 0; i < bottomCount; ++i) d.write((uint8_t)bottom[i]);
  }

  if (elapsed < 350) {
    uint16_t state = (uint16_t)(0x1D3Bu + (uint16_t)titleFrame * 313u);
    uint8_t bars = (uint8_t)(4u - elapsed / 100u);
    splashBars(d.getBuffer(), state, bars, 14, 50, 28);
  }
}

void splash() {
  if (!S.eye) { d.clearDisplay(); d.display(); return; }
  uint32_t t0 = millis(), lastFrameAt = t0, lastNetAt = t0;
  uint8_t still[EYE_FRAME_BYTES];
  int16_t displayedFrame = -1;
  uint8_t lastTitleFrame = 255;
  bool previousEffect = false;
  memset(d.getBuffer(), 0, EYE_FRAME_BYTES);
  applyEyeFrameDelta(0, d.getBuffer());
  memcpy(still, d.getBuffer(), EYE_FRAME_BYTES);
  for (;;) {
    uint32_t t = millis() - t0;
    if (t >= SPLASH_TITLE_START_MS + SPLASH_TITLE_HOLD_MS) break;
    uint32_t frameElapsed = millis() - lastFrameAt;
    if (t > 0 && frameElapsed < SPLASH_FRAME_MS) delay(SPLASH_FRAME_MS - frameElapsed);
    lastFrameAt = millis();
    t = lastFrameAt - t0;
    readButtons();
    if (pressed(0) || pressed(1) || pressed(2)) break;
    if ((uint32_t)(lastFrameAt - lastNetAt) >= 150) {
      netTick();
      lastNetAt = lastFrameAt;
    }

    if (t >= SPLASH_TITLE_START_MS) {
      uint8_t titleFrame = (uint8_t)((t - SPLASH_TITLE_START_MS) / SPLASH_FRAME_MS);
      if (titleFrame <= 8 && titleFrame != lastTitleFrame) {
        drawSplashTitle((uint16_t)(t - SPLASH_TITLE_START_MS), titleFrame);
        d.display();
        lastTitleFrame = titleFrame;
      }
      continue;
    }

    uint8_t frame = (uint8_t)(t / SPLASH_FRAME_MS);
    if (displayedFrame != frame) {
      if (frame < SPLASH_REVEAL_FRAMES) {
        renderSplashReveal(frame, still, d.getBuffer());
        d.display();
        previousEffect = false;
      } else if (frame < SPLASH_GLITCH_START_FRAME) {
        previousEffect = false;
      } else if (frame < SPLASH_TRANSITION_START_FRAME) {
        uint8_t glitchFrame = (uint8_t)(frame - SPLASH_GLITCH_START_FRAME);
        bool effect = splashFrameHasEffect(glitchFrame);
        if (effect || previousEffect) {
          memcpy(d.getBuffer(), still, EYE_FRAME_BYTES);
          if (effect) renderSplashGlitch(glitchFrame, still, d.getBuffer());
          d.display();
        }
        previousEffect = effect;
      } else {
        memcpy(d.getBuffer(), still, EYE_FRAME_BYTES);
        renderSplashGlitch(frame, still, d.getBuffer());
        d.display();
        previousEffect = false;
      }
      displayedFrame = frame;
    }
  }
  d.clearDisplay(); d.display();
  syncBtns();
}

// ================= ЗАМЕТКИ: ФАЙЛЫ (LittleFS) =================
#define MAXN 200
#define MAX_NOTE 1000000UL
#define MAX_DIRECT_NOTE 20000UL
#define NOTE_UPLOAD_CHUNK 4096
struct NoteMeta { uint16_t id; uint32_t size; String title; };
NoteMeta nm[MAXN + 1];
int nmN = 0;
uint16_t nextNoteId = 1;
bool noteUploadActive = false, noteUploadHadExisting = false;
uint16_t noteUploadId = 0;
String noteUploadToken;
uint32_t noteUploadExpected = 0, noteUploadReceived = 0, noteUploadBodyBytes = 0;
uint32_t noteUploadLastMs = 0;

String notePath(int id) { return String("/n") + id + ".txt"; }
uint32_t fsTotal() { return fsOk ? (uint32_t)LittleFS.totalBytes() : 0; }
uint32_t fsUsed() { return fsOk ? (uint32_t)LittleFS.usedBytes() : 0; }
uint32_t fsFree() { uint32_t total = fsTotal(), used = fsUsed(); return total > used ? total - used : 0; }

String noteBackupPath(int id) { return String("/b") + id + ".tmp"; }
void clearNoteUpload() {
  if (fsOk) LittleFS.remove("/u.tmp");
  noteUploadActive = false; noteUploadHadExisting = false; noteUploadId = 0;
  noteUploadToken = ""; noteUploadExpected = noteUploadReceived = noteUploadBodyBytes = 0;
}
void recoverNoteUploads() {
  if (!fsOk) return;
  LittleFS.remove("/u.tmp");
  std::vector<String> backups;
  File root = LittleFS.open("/");
  if (!root) return;
  File f = root.openNextFile();
  while (f) {
    String name = f.name(); int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    if (!f.isDirectory() && name.startsWith("b") && name.endsWith(".tmp")) backups.push_back(String("/") + name);
    f.close(); f = root.openNextFile();
  }
  root.close();
  for (size_t i = 0; i < backups.size(); i++) {
    int id = backups[i].substring(2, backups[i].length() - 4).toInt();
    if (id <= 0) { LittleFS.remove(backups[i]); continue; }
    String dst = notePath(id);
    if (!LittleFS.exists(dst)) LittleFS.rename(backups[i], dst);
    else LittleFS.remove(backups[i]);
  }
}
void noteUploadStatus(int code, bool ok, const char* err = NULL) {
  String j = String("{\"ok\":") + (ok ? "true" : "false");
  if (err) j += String(",\"err\":\"") + err + "\"";
  j += String(",\"id\":") + noteUploadId + ",\"uploaded\":" + noteUploadReceived;
  uint32_t size = 0; File f = LittleFS.open(notePath(noteUploadId), "r");
  if (f) { size = f.size(); f.close(); }
  j += String(",\"size\":") + size;
  j += String(",\"notes\":") + nmN + ",\"used\":" + fsUsed() + ",\"free\":" + fsFree() + ",\"total\":" + fsTotal() + "}";
  server.send(code, "application/json", j);
}
void handleNoteUpload() {
  if (!checkPin()) return;
  if (!fsOk) { replyErr(500, "no storage"); return; }
  String phase = server.arg("phase"), token = server.arg("token");
  if (phase == "start") {
    if (noteUploadActive) { replyErr(409, "another note upload is active"); return; }
    if (!token.length() || token.length() > 48) { replyErr(400, "bad upload token"); return; }
    String action = server.arg("action"), title = server.arg("title");
    int id = server.arg("id").toInt();
    long expectedArg = server.arg("size").toInt();
    if (expectedArg < 0 || (uint32_t)expectedArg > MAX_NOTE) { replyErr(413, "note limit is 1000000 bytes"); return; }
    uint32_t expected = (uint32_t)expectedArg;
    title.trim(); title.replace('\n', ' '); title.replace('\r', ' ');
    if (action != "replace" && action != "append") { replyErr(400, "bad note action"); return; }
    bool existing = id > 0 && LittleFS.exists(notePath(id));
    if (action == "append" && !existing) { replyErr(404, "note not found"); return; }
    if (action == "replace" && id > 0 && !existing) { replyErr(404, "note not found"); return; }
    if (action == "replace" && id <= 0 && nmN >= MAXN) { replyErr(409, "too many notes (200)"); return; }
    if (action == "replace" && id <= 0) {
      id = nextNoteId;
      while (id > 0 && LittleFS.exists(notePath(id))) id++;
      if (id <= 0 || id >= 65535) { replyErr(507, "no note IDs available"); return; }
    }
    uint32_t priorBody = 0, priorFile = 0;
    if (action == "append") {
      File src = LittleFS.open(notePath(id), "r");
      if (!src) { replyErr(404, "note not found"); return; }
      priorFile = src.size(); src.readStringUntil('\n');
      priorBody = priorFile > src.position() ? priorFile - src.position() : 0;
      src.close();
      if (priorBody + expected > MAX_NOTE) { replyErr(413, "note limit is 1000000 bytes"); return; }
      if (fsFree() < priorFile + expected + 4096) { replyErr(507, "not enough free storage to stage append"); return; }
    } else if (fsFree() < expected + title.length() + 4096) {
      replyErr(507, "storage full"); return;
    }
    clearNoteUpload();
    noteUploadId = (uint16_t)id; noteUploadToken = token; noteUploadExpected = expected;
    noteUploadReceived = 0; noteUploadBodyBytes = priorBody;
    noteUploadHadExisting = existing; noteUploadActive = true; noteUploadLastMs = millis();
    File dst = LittleFS.open("/u.tmp", "w");
    if (!dst) { clearNoteUpload(); replyErr(500, "temporary file failed"); return; }
    bool copied = true;
    if (action == "append") {
      File src = LittleFS.open(notePath(id), "r");
      if (!src) copied = false;
      else {
        uint8_t buf[512]; size_t n;
        while ((n = src.read(buf, sizeof(buf))) > 0) if (dst.write(buf, n) != n) { copied = false; break; }
        src.close();
      }
    } else {
      if (!title.length()) title = String("Note ") + id;
      title = u8sub(title, 0, 60);
      if (dst.print(title) != title.length() || dst.write('\n') != 1) copied = false;
    }
    dst.close();
    if (!copied) { clearNoteUpload(); replyErr(500, "temporary write failed"); return; }
    noteUploadStatus(200, true); return;
  }
  if (!noteUploadActive || token != noteUploadToken || server.arg("id").toInt() != noteUploadId) {
    replyErr(409, "upload session expired"); return;
  }
  noteUploadLastMs = millis();
  if (phase == "abort") { clearNoteUpload(); noteUploadStatus(200, true); return; }
  if (phase == "chunk") {
    String chunk = server.arg("plain");
    if (!chunk.length() || chunk.length() > NOTE_UPLOAD_CHUNK || noteUploadReceived + chunk.length() > noteUploadExpected) {
      clearNoteUpload(); replyErr(413, "invalid upload chunk"); return;
    }
    if (fsFree() < chunk.length() + 256) { clearNoteUpload(); replyErr(507, "storage full"); return; }
    File dst = LittleFS.open("/u.tmp", "a");
    if (!dst || dst.write((const uint8_t*)chunk.c_str(), chunk.length()) != chunk.length()) {
      if (dst) dst.close(); clearNoteUpload(); replyErr(500, "write failed"); return;
    }
    dst.close(); noteUploadReceived += chunk.length(); noteUploadBodyBytes += chunk.length();
    noteUploadStatus(200, true); return;
  }
  if (phase != "finish") { replyErr(400, "bad upload phase"); return; }
  if (noteUploadReceived != noteUploadExpected) { clearNoteUpload(); replyErr(400, "incomplete note upload"); return; }
  String finalPath = notePath(noteUploadId), backup = noteBackupPath(noteUploadId);
  LittleFS.remove(backup);
  bool movedOld = false;
  if (noteUploadHadExisting) {
    movedOld = LittleFS.rename(finalPath, backup);
    if (!movedOld) { clearNoteUpload(); replyErr(500, "could not stage old note"); return; }
  }
  if (!LittleFS.rename("/u.tmp", finalPath)) {
    if (movedOld) LittleFS.rename(backup, finalPath);
    clearNoteUpload(); replyErr(500, "could not save note"); return;
  }
  int savedId = noteUploadId; noteUploadActive = false; noteUploadHadExisting = false;
  noteUploadToken = ""; noteUploadExpected = noteUploadReceived = noteUploadBodyBytes = 0;
  if (movedOld) LittleFS.remove(backup);
  if (savedId >= nextNoteId) nextNoteId = savedId + 1;
  updateNoteMeta((uint16_t)savedId); notesDirty = true;
  noteUploadId = (uint16_t)savedId;
  noteUploadStatus(200, true);
  noteUploadId = 0;
  if (app == A_NOTES && ntMode == 0) needDraw = true;
}
void noteUploadTimeoutTick() {
  if (noteUploadActive && millis() - noteUploadLastMs > 300000UL) clearNoteUpload();
}

void scanNotes() {
  nmN = 0; nextNoteId = 1;
  if (!fsOk) return;
  File root = LittleFS.open("/");
  if (!root) return;
  File f = root.openNextFile();
  while (f) {
    String nme = f.name();
    int sl = nme.lastIndexOf('/'); if (sl >= 0) nme = nme.substring(sl + 1);
    int id = 0;
    if (!f.isDirectory() && sscanf(nme.c_str(), "n%d.txt", &id) == 1 && id > 0) {
      if (id >= nextNoteId) nextNoteId = id + 1;
      if (nmN < MAXN) {
        NoteMeta m; m.id = id; m.size = f.size();
        String t = f.readStringUntil('\n');
        m.title = u8sub(t, 0, 60);
        int p = nmN;
        while (p > 0 && nm[p - 1].id < m.id) { nm[p] = nm[p - 1]; p--; }
        nm[p] = m; nmN++;
      }
    }
    f.close();
    f = root.openNextFile();
  }
  root.close();
}

// Keep the in-memory index current without rescanning every file after each import.
void updateNoteMeta(uint16_t id) {
  String path = notePath(id);
  File f = LittleFS.open(path, "r");
  if (!f) return;
  NoteMeta m; m.id = id; m.size = f.size(); m.title = u8sub(f.readStringUntil('\n'), 0, 60);
  f.close();
  int p = 0;
  while (p < nmN && nm[p].id > id) p++;
  if (p < nmN && nm[p].id == id) { nm[p] = m; return; }
  if (nmN >= MAXN) return;
  for (int i = nmN; i > p; i--) nm[i] = nm[i - 1];
  nm[p] = m; nmN++;
}

// ================= ТАЙМЕРЫ =================
uint32_t swBase = 0, swStartMs = 0, swLaps[20], swLastDraw = 0;
int swLapN = 0, swLapView = 0;
uint32_t swNow() { return swBase + (swRun ? millis() - swStartMs : 0); }
void fmtSW(char* b, size_t n, uint32_t ms) {
  unsigned cs = (ms / 10) % 100, s = (ms / 1000) % 60, m = (ms / 60000) % 60, h = ms / 3600000;
  if (h > 0) snprintf(b, n, "%u:%02u:%02u", h, m, s);
  else snprintf(b, n, "%02u:%02u.%02u", m, s, cs);
}
void stopwatchLoop() {
  if (pressed(2)) {
    if (swRun) { swBase = swNow(); swRun = false; }
    else { swStartMs = millis(); swRun = true; }
  }
  if (pressed(0)) {
    if (swRun) { if (swLapN < 20) swLaps[swLapN++] = swNow(); }
    else { swBase = 0; swLapN = 0; swLapView = 0; }
  }
  if (pressed(1) && swLapN > 2) swLapView = (swLapView + 1) % (swLapN - 1);
  if (millis() - swLastDraw < (swRun ? 40 : 250)) return;
  swLastDraw = millis();
  d.clearDisplay();
  drawBar("STOPWATCH");
  char tb[16]; fmtSW(tb, sizeof(tb), swNow());
  d.setTextSize(2);
  d.setCursor((128 - strlen(tb) * 12) / 2, 14);
  d.print(tb);
  d.setTextSize(1);
  for (int j = 0; j < 2; j++) {
    int k = swLapN - 1 - swLapView - j;
    if (k < 0) break;
    uint32_t split = swLaps[k] - (k > 0 ? swLaps[k - 1] : 0);
    char t1[16], t2[16];
    fmtSW(t1, sizeof(t1), swLaps[k]);
    unsigned ss = (split / 1000) % 60, cs = (split / 10) % 100, mm = split / 60000;
    if (mm > 0) snprintf(t2, sizeof(t2), "%u:%02u.%02u", mm, ss, cs);
    else snprintf(t2, sizeof(t2), "%u.%02u", ss, cs);
    d.setCursor(4, 34 + j * 10); d.printf("%02d  %s  +%s", k + 1, t1, t2);
  }
  hints(swRun ? "A:LAP" : "A:RESET", swRun ? "OK:STOP" : "OK:START", swLapN > 2 ? "B:LAPS" : "");
  d.display();
}

int cdMin = 5, cdSec = 0, cdField = 0;
uint32_t cdTotalMs = 0, cdEndMs = 0, cdRemMs = 0, cdLastDraw = 0;
uint32_t cdRemaining() {
  if (cdState == 1) return (cdEndMs > millis()) ? cdEndMs - millis() : 0;
  if (cdState == 2) return cdRemMs;
  return 0;
}
void cdStart(uint32_t totalSec) {
  cdTotalMs = totalSec * 1000UL;
  cdEndMs = millis() + cdTotalMs;
  cdState = 1;
}
void countdownLoop() {
  if (cdState == 0) {
    if (cdField < 2) {
      int dlt = 0;
      if (rep(0)) dlt = -1;
      if (rep(1)) dlt = 1;
      if (dlt) {
        if (cdField == 0) cdMin = (cdMin + dlt + 100) % 100;
        else cdSec = (cdSec + dlt + 60) % 60;
        needDraw = true;
      }
    } else if (pressed(0)) { cdField = 1; needDraw = true; }
    if (clicked()) {
      if (cdField < 2) cdField++;
      else if (cdMin > 0 || cdSec > 0) {
        prefs.putUShort("cdm", cdMin); prefs.putUShort("cds", cdSec);
        cdStart(cdMin * 60UL + cdSec);
        cdField = 0;
      } else cdField = 0;
      needDraw = true;
    }
    if (needDraw) {
      d.clearDisplay(); drawBar("TIMER");
      char tb[8]; snprintf(tb, sizeof(tb), "%02d:%02d", cdMin, cdSec);
      d.setTextSize(3); d.setCursor(19, 17); d.print(tb); d.setTextSize(1);
      if (cdField == 0) d.fillRect(19, 41, 36, 2, WHITE);
      if (cdField == 1) d.fillRect(73, 41, 36, 2, WHITE);
      pill(64, 49, 52, "START", cdField == 2);
      d.setCursor(0, 53); d.print("A-");
      d.setCursor(116, 53); d.print("B+");
      d.display(); needDraw = false;
    }
    return;
  }
  if (clicked()) {
    if (cdState == 1) { cdRemMs = cdRemaining(); cdState = 2; }
    else { cdEndMs = millis() + cdRemMs; cdState = 1; }
  }
  if (pressed(0)) {
    if (cdState == 1) cdEndMs += 60000UL; else cdRemMs += 60000UL;
    cdTotalMs += 60000UL;
  }
  if (pressed(1)) { cdState = 0; cdField = 0; needDraw = true; return; }
  if (millis() - cdLastDraw < 200) return;
  cdLastDraw = millis();
  uint32_t rem = cdRemaining();
  uint32_t secs = (rem + 999) / 1000;
  d.clearDisplay(); drawBar(cdState == 1 ? "TIMER" : "PAUSED");
  char tb[10];
  if (secs >= 3600) snprintf(tb, sizeof(tb), "%u:%02u:%02u", (unsigned)(secs / 3600), (unsigned)((secs / 60) % 60), (unsigned)(secs % 60));
  else snprintf(tb, sizeof(tb), "%02u:%02u", (unsigned)(secs / 60), (unsigned)(secs % 60));
  int sz = (strlen(tb) > 5) ? 2 : 3;
  if (!(cdState == 2 && ((millis() / 500) % 2))) { d.setTextSize(sz); d.setCursor((128 - strlen(tb) * 6 * sz) / 2, sz == 3 ? 17 : 20); d.print(tb); d.setTextSize(1); }
  d.drawRoundRect(4, 44, 120, 7, 3, WHITE);
  int fill = cdTotalMs ? (int)((uint64_t)(cdTotalMs - min(rem, cdTotalMs)) * 116 / cdTotalMs) : 0;
  if (fill > 0) d.fillRect(6, 46, fill, 3, WHITE);
  hints("A:+1M", cdState == 1 ? "OK:PAUSE" : "OK:GO", "B:STOP");
  d.display();
}

// ================= КАЛЕНДАРЬ (минимализм) =================
const char* const MONTHS[12] = {"JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
int calY = 2026, calM = 0, calDir = 0;
uint32_t calT0 = 0;
int daysIn(int y, int m) {
  static const uint8_t t[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
  return t[m];
}
void calReset() {
  struct tm ti;
  if (getTm(ti)) { calY = ti.tm_year + 1900; calM = ti.tm_mon; }
}
void tinyNum(int v, int cx, int y, uint16_t col) {
  char b[4]; snprintf(b, sizeof(b), "%d", v);
  int n = strlen(b), w = n * 4 - 1, x = cx - w / 2;
  for (int i = 0; i < n; i++) tinyDraw(b[i] - '0', x + i * 4, y, col);
}
void calendarLoop() {
  if (pressed(0)) { calM--; if (calM < 0) { calM = 11; calY--; } calDir = -1; calT0 = millis(); needDraw = true; }
  if (pressed(1)) { calM++; if (calM > 11) { calM = 0; calY++; } calDir = 1; calT0 = millis(); needDraw = true; }
  if (clicked()) { calReset(); calDir = 0; needDraw = true; }
  bool anim = calDir != 0 && millis() - calT0 < 200;
  if (calDir != 0 && !anim) { calDir = 0; needDraw = true; }
  static uint32_t last = 0;
  if (!anim && !needDraw && millis() - last < 30000) return;
  last = millis(); needDraw = false;
  float p = anim ? (millis() - calT0) / 200.0f : 1.0f;
  float e = 1 - (1 - p) * (1 - p);
  int xo = anim ? (int)(calDir * (1 - e) * 40) : 0;
  struct tm now; bool ok = getTm(now);
  d.clearDisplay(); d.setTextSize(1); d.setTextColor(WHITE);
  String t = String(MONTHS[calM]) + " " + calY;
  d.setCursor((128 - t.length() * 6) / 2, 1); d.print(t);
  d.drawLine(6, 3, 3, 5, WHITE); d.drawLine(3, 5, 6, 7, WHITE);
  d.drawLine(121, 3, 124, 5, WHITE); d.drawLine(124, 5, 121, 7, WHITE);
  dotted(10);
  const char wd[7] = {'m', 't', 'w', 't', 'f', 's', 's'};
  for (int c = 0; c < 7; c++) tinyDraw(tinyIdx(wd[c]), 16 + c * 16 - 1 + xo, 14, WHITE);
  struct tm f; memset(&f, 0, sizeof(f));
  f.tm_year = calY - 1900; f.tm_mon = calM; f.tm_mday = 1; f.tm_hour = 12;
  mktime(&f);
  int first = (f.tm_wday + 6) % 7, n = daysIn(calY, calM);
  for (int day = 1; day <= n; day++) {
    int idx = first + day - 1, row = idx / 7, col = idx % 7;
    int cx = 16 + col * 16 + xo, y = 22 + row * 7;
    bool today = ok && now.tm_year + 1900 == calY && now.tm_mon == calM && now.tm_mday == day;
    if (today) d.fillRoundRect(cx - 7, y - 2, 14, 9, 2, WHITE);
    tinyNum(day, cx, y, today ? BLACK : WHITE);
  }
  d.display();
}

// ================= ФОНОВЫЕ ПРОВЕРКИ =================
void saveEpoch() { time_t t = time(nullptr); if (t > 1700000000L) prefs.putULong64("epoch", (uint64_t)t); }
void timersBackground() {
  if (cdState == 1 && millis() >= cdEndMs) {
    cdState = 0; cdField = 0;
    char l[12]; snprintf(l, sizeof(l), "%02d:%02d", (int)(cdTotalMs / 60000), (int)((cdTotalMs / 1000) % 60));
    alarmModal("TIME'S UP", l, 15000);
  }
  static uint32_t lastChk = 0;
  if (millis() - lastChk > 1000) {
    lastChk = millis();
    struct tm ti;
    if (getTm(ti)) {
      bool nn = (ti.tm_hour >= 23 || ti.tm_hour < 7);
      if (nn != nightNow) { nightNow = nn; applyContrast(); }
    }
    if (netInit && ((!epochSaved && millis() - netUpAt > 45000) || (epochSaved && millis() - lastEpoch > 1800000UL))) {
      saveEpoch(); epochSaved = true; lastEpoch = millis();
    }
  }
}

// ================= МЕНЮ TIME =================
const char* const TM_L[] = {"TIMER", "STOPWATCH", "CALENDAR"};
char tmV[3][12];
const char* tmVal[3];
int tmSel = 0;
void timeMenuLoop() {
  tmSel = nav(tmSel, 3);
  static uint32_t lastT = 0;
  if (millis() - lastT > 1000) { lastT = millis(); needDraw = true; }
  if (needDraw) {
    if (cdState == 1) { uint32_t s = (cdRemaining() + 999) / 1000; snprintf(tmV[0], 12, "%02u:%02u", (unsigned)(s / 60), (unsigned)(s % 60)); }
    else strcpy(tmV[0], cdState == 2 ? "PAUSE" : "");
    strcpy(tmV[1], swRun ? "RUN" : "");
    strcpy(tmV[2], "");
    for (int i = 0; i < 3; i++) tmVal[i] = tmV[i];
    drawList("TIME", TM_L, tmVal, 3, tmSel);
    needDraw = false;
  }
  if (clicked()) {
    if (tmSel == 0) app = A_TIMER;
    else if (tmSel == 1) app = A_STOPW;
    else { app = A_CAL; calReset(); }
    needDraw = true;
  }
}

// ================= СОБЫТИЕ (обратный отсчёт на главном) =================
int daysTo(int y, int m, int dd, const struct tm& now) {
  struct tm a; memset(&a, 0, sizeof(a));
  a.tm_year = now.tm_year; a.tm_mon = now.tm_mon; a.tm_mday = now.tm_mday; a.tm_hour = 12;
  struct tm b; memset(&b, 0, sizeof(b));
  b.tm_year = y - 1900; b.tm_mon = m - 1; b.tm_mday = dd; b.tm_hour = 12;
  time_t ta = mktime(&a), tb = mktime(&b);
  return (int)lround(difftime(tb, ta) / 86400.0);
}
String homeInfo(const struct tm& ti) {
  if (evY) {
    int n = daysTo(evY, evM, evD, ti);
    if (n >= 0) { String nm2 = u8sub(evName, 0, 12); return n == 0 ? nm2 + " TODAY" : nm2 + " " + n + "D"; }
  }
  char b[16]; snprintf(b, sizeof(b), "WEEK %d", (ti.tm_yday + 7 - ((ti.tm_wday + 6) % 7)) / 7);
  return String(b);
}

// ================= ГЛАВНЫЙ ЭКРАН =================
int lastSecDrawn = -1;
void drawHand(int cx, int cy, float ang, int len) {
  d.drawLine(cx, cy, cx + sin(ang) * len, cy - cos(ang) * len, WHITE);
}
void drawHome(bool ok, const struct tm& ti) {
  d.clearDisplay(); d.setTextColor(WHITE); d.setTextSize(1);
  drawStatus();
  if (!ok) { drawSpinner(64, 30, 10); ctext("syncing time", 52); d.display(); return; }
  char dt[20]; strftime(dt, sizeof(dt), "%a %d %b", &ti);
  for (char* p = dt; *p; p++) *p = toupper(*p);
  String info = homeInfo(ti);
  char tb[12];
  if (S.face == 0) {
    d.setCursor(0, 0); d.print(dt);
    fmtClock(tb, sizeof(tb), ti, false);
    int w = strlen(tb) * 18, extra = (S.sec || S.f12) ? 22 : 0, x0 = (128 - (w + extra)) / 2;
    d.setTextSize(3); d.setCursor(x0, 21); d.print(tb); d.setTextSize(1);
    if (S.f12) { d.setCursor(x0 + w + 4, 21); d.print(ti.tm_hour >= 12 ? "PM" : "AM"); }
    if (S.sec) { d.setCursor(x0 + w + 4, 35); d.printf(":%02d", ti.tm_sec); }
    cprint(info, 54);
  } else if (S.face == 1) {
    int cx = 32, cy = 33, r = 29;
    d.drawCircle(cx, cy, r, WHITE);
    for (int h = 0; h < 12; h += 3) {
      float a = h * 0.5236;
      d.drawLine(cx + sin(a) * (r - 5), cy - cos(a) * (r - 5), cx + sin(a) * (r - 2), cy - cos(a) * (r - 2), WHITE);
    }
    float ah = ((ti.tm_hour % 12) + ti.tm_min / 60.0) * 0.5236;
    float am = (ti.tm_min + ti.tm_sec / 60.0) * 0.10472;
    drawHand(cx, cy, ah, 14); drawHand(cx, cy, am, 22);
    if (S.sec) drawHand(cx, cy, ti.tm_sec * 0.10472, 25);
    d.fillCircle(cx, cy, 2, WHITE);
    fmtClock(tb, sizeof(tb), ti, false);
    d.setTextSize(2); d.setCursor(70, 18); d.print(tb); d.setTextSize(1);
    d.setCursor(70, 38); d.print(dt);
    d.setCursor(70, 50); printU(u8sub(info, 0, 9));
  } else {
    fmtClock(tb, sizeof(tb), ti, false);
    int w = strlen(tb) * 24;
    d.setTextSize(4); d.setCursor((128 - w) / 2, 16); d.print(tb); d.setTextSize(1);
    d.drawFastHLine(0, 56, ti.tm_sec * 127 / 59, WHITE);
  }
  d.display();
}
void homeLoop() {
  if (pressed(0)) { S.face = (S.face + 2) % 3; saveSettings(); needDraw = true; }
  if (pressed(1)) { S.face = (S.face + 1) % 3; saveSettings(); needDraw = true; }
  if (clicked()) { app = A_MENU; needDraw = true; return; }
  struct tm ti; bool ok = getTm(ti);
  static uint32_t lastSpin = 0;
  if (!ok) { if (millis() - lastSpin > 90) { lastSpin = millis(); drawHome(false, ti); } return; }
  if (!needDraw && ti.tm_sec == lastSecDrawn) return;   // перерисовка только раз в секунду
  lastSecDrawn = ti.tm_sec; needDraw = false;
  drawHome(true, ti);
}

// ================= МЕНЮ ПРИЛОЖЕНИЙ (карусель) =================
#define LN 6
const char* const LAUNCH_NAME[LN] = {"TIME", "NOTES", "GAMES", "SETTINGS", "CAM", "AI"};
const uint8_t LAUNCH_APP[LN] = {A_TIME, A_NOTES, A_GAMES, A_SET, A_CAM, A_AI};
int lSel = 0, lDir = 0;
uint32_t lT0 = 0, lLast = 0;


void drawIcon(int id, int cx, int cy) {
  switch (id) {
    case 0:   // часы
      d.drawCircle(cx, cy, 12, WHITE);
      d.drawPixel(cx, cy - 10, WHITE); d.drawPixel(cx, cy + 10, WHITE);
      d.drawPixel(cx - 10, cy, WHITE); d.drawPixel(cx + 10, cy, WHITE);
      d.drawLine(cx, cy, cx, cy - 8, WHITE); d.drawLine(cx, cy, cx + 5, cy + 3, WHITE);
      d.fillCircle(cx, cy, 1, WHITE);
      break;
    case 1: { // заметка
      int x0 = cx - 8, y0 = cy - 11, w = 17, h = 23, f = 6;
      d.drawLine(x0, y0, x0 + w - f, y0, WHITE); d.drawLine(x0 + w - f, y0, x0 + w, y0 + f, WHITE);
      d.drawLine(x0 + w, y0 + f, x0 + w, y0 + h, WHITE); d.drawLine(x0 + w, y0 + h, x0, y0 + h, WHITE);
      d.drawLine(x0, y0 + h, x0, y0, WHITE);
      d.drawLine(x0 + w - f, y0, x0 + w - f, y0 + f, WHITE); d.drawLine(x0 + w - f, y0 + f, x0 + w, y0 + f, WHITE);
      d.drawFastHLine(x0 + 3, y0 + 11, 11, WHITE); d.drawFastHLine(x0 + 3, y0 + 15, 11, WHITE); d.drawFastHLine(x0 + 3, y0 + 19, 7, WHITE);
      break; }
    case 2:   // геймпад
      d.drawRoundRect(cx - 13, cy - 8, 27, 17, 7, WHITE);
      d.fillRect(cx - 9, cy - 1, 7, 3, WHITE); d.fillRect(cx - 7, cy - 3, 3, 7, WHITE);
      d.fillCircle(cx + 5, cy - 2, 2, WHITE); d.fillCircle(cx + 9, cy + 2, 2, WHITE);
      break;
    case 4:   // камера
      d.drawRoundRect(cx - 13, cy - 7, 27, 18, 3, WHITE);
      d.drawRect(cx - 5, cy - 10, 10, 3, WHITE);
      d.drawCircle(cx, cy + 2, 6, WHITE); d.fillCircle(cx, cy + 2, 2, WHITE);
      d.drawPixel(cx + 9, cy - 4, WHITE);
      break;
    case 5: { // искра ИИ: большая четырёхлучевая звезда и две маленькие
      static const int8_t sp[8][2] = {{0,-12},{3,-3},{12,0},{3,3},{0,12},{-3,3},{-12,0},{-3,-3}};
      for (int i = 0; i < 8; i++) { int j = (i + 1) & 7; d.drawLine(cx - 3 + sp[i][0], cy + 1 + sp[i][1], cx - 3 + sp[j][0], cy + 1 + sp[j][1], WHITE); }
      d.drawFastHLine(cx + 8, cy - 9, 5, WHITE); d.drawFastVLine(cx + 10, cy - 11, 5, WHITE);
      d.drawFastHLine(cx + 9, cy + 9, 3, WHITE); d.drawFastVLine(cx + 10, cy + 8, 3, WHITE);
      break; }
    case 3: { // шестерня в том же тонком контурном стиле
      static const int8_t gearPts[32][2] = {
        {-2,-8}, {-2,-11}, { 2,-11}, { 2,-8},
        { 4,-7}, { 6,-9},  { 9,-6},  { 7,-4},
        { 8,-2}, {11,-2},  {11, 2},  { 8, 2},
        { 7, 4}, { 9, 6},  { 6, 9},  { 4, 7},
        { 2, 8}, { 2,11},  {-2,11},  {-2, 8},
        {-4, 7}, {-6, 9},  {-9, 6},  {-7, 4},
        {-8, 2}, {-11,2},  {-11,-2}, {-8,-2},
        {-7,-4}, {-9,-6},  {-6,-9},  {-4,-7}
      };
      for (uint8_t i = 0; i < 32; ++i) {
        uint8_t j = (uint8_t)((i + 1u) & 31u);
        d.drawLine(cx + gearPts[i][0], cy + gearPts[i][1],
                   cx + gearPts[j][0], cy + gearPts[j][1], WHITE);
      }
      d.drawCircle(cx, cy, 3, WHITE);
      break; }
  }
}
void menuLoop() {
  if (rep(0)) { lSel = (lSel + LN - 1) % LN; lDir = -1; lT0 = millis(); needDraw = true; }
  if (rep(1)) { lSel = (lSel + 1) % LN; lDir = 1; lT0 = millis(); needDraw = true; }
  if (clicked()) {
    app = LAUNCH_APP[lSel];
    if (app == A_TIME) tmSel = 0;
    if (app == A_NOTES) { ntSel = 0; ntMode = 0; if (notesDirty) { scanNotes(); notesDirty = false; } }
    if (app == A_CAM) camEnter();
    if (app == A_AI) aiEnter();
    needDraw = true;
    return;
  }
  bool anim = lDir != 0 && millis() - lT0 < 220;
  if (!anim && !needDraw && millis() - lLast < 1000) return;
  lLast = millis(); needDraw = false;
  float p = anim ? (millis() - lT0) / 220.0f : 1.0f;
  float e = 1 - (1 - p) * (1 - p);
  int off = anim ? (int)(lDir * (1 - e) * 90) : 0;
  d.clearDisplay(); d.setTextColor(WHITE); d.setTextSize(1);
  struct tm ti;
  if (getTm(ti)) { char tb[12]; fmtClock(tb, sizeof(tb), ti, false); d.setCursor(0, 0); d.print(tb); }
  drawStatus();
  drawIcon(lSel, 64 + off, 24);
  if (lSel == 0 && bgTimerActive()) d.fillCircle(64 + off + 12, 12, 3, WHITE);
  const char* nmx = LAUNCH_NAME[lSel];
  int n = strlen(nmx), w = n * 8 - 2;
  for (int i = 0; i < n; i++) { d.setCursor(64 + off - w / 2 + i * 8, 44); d.write(nmx[i]); }
  for (int i = 0; i < LN; i++) {
    int x = 64 - (LN - 1) * 4 + i * 8;
    if (i == lSel) d.fillCircle(x, 59, 2, WHITE); else d.drawPixel(x, 59, WHITE);
  }
  d.drawLine(8, 20, 4, 24, WHITE); d.drawLine(4, 24, 8, 28, WHITE);
  d.drawLine(119, 20, 123, 24, WHITE); d.drawLine(123, 24, 119, 28, WHITE);
  d.display();
}

// ================= NOTES: СПИСОК И ПРОСМОТР =================
struct Ln { uint16_t s, e; };
std::vector<Ln> vLn;
String vBody, vTitle;
int vScroll = 0;
#define WRAPPX 124

// Convert Markdown pipe tables to labeled entries for the 128x64 OLED.
// The browser preview still renders the source as a full table.
std::vector<String> tableCells(String line) {
  line.trim();
  if (line.startsWith("|")) line.remove(0, 1);
  if (line.endsWith("|")) line.remove(line.length() - 1);
  std::vector<String> cells;
  int from = 0;
  while (from <= (int)line.length()) {
    int sep = line.indexOf('|', from);
    String cell = sep < 0 ? line.substring(from) : line.substring(from, sep);
    cell.trim(); cells.push_back(cell);
    if (sep < 0) break;
    from = sep + 1;
  }
  return cells;
}
bool isTableDivider(const String& line) {
  std::vector<String> cells = tableCells(line);
  if (cells.size() < 2) return false;
  for (String cell : cells) {
    int dashes = 0;
    for (unsigned i = 0; i < cell.length(); i++) {
      if (cell[i] == '-') dashes++;
      else if (cell[i] != ':' && cell[i] != ' ') return false;
    }
    if (dashes < 3) return false;
  }
  return true;
}
String formatTablesForDisplay(const String& src) {
  String out; out.reserve(src.length() + 64);
  int pos = 0, n = src.length();
  while (pos < n) {
    int end = src.indexOf('\n', pos); if (end < 0) end = n;
    String line = src.substring(pos, end);
    int nextStart = end < n ? end + 1 : n;
    int nextEnd = nextStart < n ? src.indexOf('\n', nextStart) : -1;
    if (nextEnd < 0) nextEnd = n;
    String divider = nextStart < n ? src.substring(nextStart, nextEnd) : String("");
    if (line.indexOf('|') >= 0 && isTableDivider(divider)) {
      std::vector<String> heads = tableCells(line);
      pos = nextEnd < n ? nextEnd + 1 : n;
      while (pos < n) {
        end = src.indexOf('\n', pos); if (end < 0) end = n;
        String row = src.substring(pos, end); String trimmed = row; trimmed.trim();
        if (trimmed.indexOf('|') < 0 || !trimmed.startsWith("|")) break;
        std::vector<String> values = tableCells(row);
        for (unsigned c = 0; c < heads.size() && c < values.size(); c++) {
          if (heads[c].length()) out += heads[c] + ": ";
          out += values[c]; out += '\n';
        }
        out += '\n';
        pos = end < n ? end + 1 : n;
      }
      continue;
    }
    out += line;
    if (end < n) out += '\n';
    pos = nextStart;
  }
  return out;
}

void wrapBody() {
  vLn.clear(); vLn.reserve(256);
  const char* p = vBody.c_str(); int n = vBody.length();
  int i = 0, ls = 0, w = 0, mode = 0, sp = -1, spEnd = 0;
  while (i < n && vLn.size() < 3000) {
    int st = i; uint32_t cp = nextCp(p, n, i);
    if (cp == '\n') { vLn.push_back({(uint16_t)ls, (uint16_t)st}); ls = i; w = 0; mode = 0; sp = -1; continue; }
    if (cp == 0xE000) mode = 1; else if (cp == 0xE001) mode = 2; else if (cp == 0xE002) mode = 0;
    int a = cpWidth(cp, mode);
    if (w + a > WRAPPX && w > 0) {
      if (sp >= 0) { vLn.push_back({(uint16_t)ls, (uint16_t)sp}); ls = spEnd; i = spEnd; }
      else { vLn.push_back({(uint16_t)ls, (uint16_t)st}); ls = st; i = st; }
      w = 0; mode = 0; sp = -1; continue;
    }
    if (cp == ' ') { sp = st; spEnd = i; }
    w += a;
  }
  vLn.push_back({(uint16_t)ls, (uint16_t)n});
}
void openNote(int idx) {
  File f = LittleFS.open(notePath(nm[idx].id), "r");
  if (!f) return;
  String t = f.readStringUntil('\n');
  String raw; raw.reserve(60000);
  uint8_t buf[512];
  while (f.available() && raw.length() < 60000) {
    size_t want = min((size_t)sizeof(buf), (size_t)(60000 - raw.length()));
    size_t got = f.read(buf, want);
    if (!got) break;
    raw.concat((const char*)buf, got);
  }
  bool truncated = f.available();
  f.close();
  if (truncated) {
    int i = (int)raw.length() - 1;
    while (i >= 0 && (((uint8_t)raw[i] & 0xC0) == 0x80)) i--;
    if (i >= 0) {
      uint8_t lead = (uint8_t)raw[i];
      int need = (lead & 0xF8) == 0xF0 ? 4 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xE0) == 0xC0 ? 2 : 1;
      if ((int)raw.length() - i < need) raw.remove(i);
    }
  }
  vTitle = conv(oneLine(u8sub(t, 0, 60)), 0);
  vBody = conv(formatTablesForDisplay(raw), 0);
  if (vBody.length() > 60000) vBody = vBody.substring(0, 60000);
  if (truncated) vBody += "\n\n[Preview: first 60 KB]";
  wrapBody(); vScroll = 0; ntMode = 1; needDraw = true;
}
void fmtSize(char* b, uint32_t s) { if (s < 1000) snprintf(b, 8, "%uB", (unsigned)s); else snprintf(b, 8, "%.1fK", s / 1000.0f); }
void drawNotesList() {
  d.clearDisplay(); drawBar("NOTES");
  int total = nmN + 1, top = constrain(ntSel - 1, 0, max(0, total - 4)), rw = total > 4 ? 124 : 128;
  for (int i = 0; i < 4 && top + i < total; i++) {
    int k = top + i, y = 13 + i * 12;
    bool s = (k == ntSel); uint16_t col = s ? BLACK : WHITE;
    if (s) d.fillRoundRect(0, y, rw, 11, 3, WHITE);
    d.setCursor(6, y + 2);
    if (k == nmN) printU(String("+ ADD FROM PHONE"), col);
    else {
      char sz[8]; fmtSize(sz, nm[k].size);
      int szw = strlen(sz) * 6;
      printU(fitStr(oneLine(conv(nm[k].title, 0)), rw - 14 - szw), col);
      d.setCursor(rw - 6 - szw, y + 2); d.setTextColor(col); d.print(sz);
    }
  }
  d.setTextColor(WHITE); drawScroll(top, total, 4, 13, 47);
  d.display();
}
void drawNoteView() {
  d.clearDisplay(); d.setTextSize(1); d.setTextColor(WHITE);
  char hb[12]; snprintf(hb, sizeof(hb), "%d/%d", vScroll + 1, (int)vLn.size());
  int hl = strlen(hb);
  d.setCursor(0, 0); printU(fitStr(vTitle, 124 - hl * 6 - 6));
  d.setCursor(128 - hl * 6, 0); d.print(hb);
  dotted(10);
  const char* p = vBody.c_str();
  for (int i = 0; i < 5 && vScroll + i < (int)vLn.size(); i++) {
    Ln l = vLn[vScroll + i];
    drawRun(p + l.s, l.e - l.s, 0, 14 + i * 10, WHITE);
  }
  d.setTextColor(WHITE);
  drawScroll(vScroll, vLn.size(), 5, 13, 50);
  d.display();
}
void notesLoop() {
  if (notesDirty && ntMode == 0) { scanNotes(); notesDirty = false; needDraw = true; if (ntSel > nmN) ntSel = nmN; }
  if (ntMode == 0) {
    ntSel = nav(ntSel, nmN + 1);
    if (needDraw) { drawNotesList(); needDraw = false; }
    if (clicked()) {
      if (ntSel == nmN) { retApp = A_NOTES; app = A_PHONE; }
      else openNote(ntSel);
      needDraw = true;
    }
  } else {
    int total = vLn.size();
    for (int b = 0; b < 2; b++) {
      if (rep(b)) {
        int step = (millis() - since[b] > 1500) ? 5 : 1;
        int ns = vScroll + (b ? step : -step);
        ns = constrain(ns, 0, max(0, total - 5));
        if (ns != vScroll) { vScroll = ns; needDraw = true; }
      }
    }
    if (needDraw) { drawNoteView(); needDraw = false; }
    if (clicked()) { ntMode = 0; needDraw = true; }
  }
}

// ================= PHONE LINK / SYSTEM =================
int phPage = 0;
void phoneLinkLoop() {
  if (pressed(0) || pressed(1)) { phPage = !phPage; needDraw = true; }
  static uint32_t last = 0;
  if (millis() - last < 1000 && !needDraw) return;
  last = millis(); needDraw = false;
  d.clearDisplay(); drawBar(phPage ? "SYSTEM" : "PHONE");
  if (!phPage) {
    ctext("open in browser", 15);
    cprint(ipStr(), 27);
    if (mdnsOk && WiFi.status() == WL_CONNECTED) ctext((String(MDNS_NAME) + ".local").c_str(), 38);
    else if (apMode) ctext((String("wifi ") + AP_SSID).c_str(), 38);
    else if (!wifiOn) ctext("WIFI IS OFF", 38);
    String p = strlen(WEB_PIN) ? String("PIN ") + WEB_PIN : String("no pin");
    ctext(p.c_str(), 50);
  } else {
    uint32_t s = millis() / 1000;
    d.setCursor(4, 14);
    if (WiFi.status() == WL_CONNECTED) d.print(WiFi.SSID().substring(0, 20));
    else d.print(apMode ? "own access point" : (wifiOn ? "connecting..." : "wifi off"));
    d.setCursor(4, 24); d.print(ipStr());
    if (WiFi.status() == WL_CONNECTED) { d.setCursor(4, 34); d.printf("%d dBm  CH %d", WiFi.RSSI(), WiFi.channel()); }
    d.setCursor(4, 44); d.printf("RAM %uK  UP %uh%02um", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(s / 3600), (unsigned)((s % 3600) / 60));
    d.setCursor(4, 54); d.printf("NOTES %d  FREE %uK", nmN, (unsigned)(fsFree() / 1024));
  }
  for (int i = 0; i < 2; i++) d.fillCircle(61 + i * 6, 62, i == phPage ? 1 : 0, WHITE);
  d.display();
}

// ================= НАСТРОЙКИ =================
const Opt* optList = NULL;
int optN = 0, optSel = 0, setSel = 0;
bool optEdit = false, setConfirm = false;
const char* optTitle = "";
const char* optLab[8];
const char* optVal[8];
char optBuf[8][16];

void optChanged() { applyHw(); applyNet(); setTzEnv(); saveSettings(); needDraw = true; }
void optsLoop() {
  if (optEdit) {
    const Opt& o = optList[optSel];
    if (rep(0)) { *o.v = (*o.v + o.n - 1) % o.n; optChanged(); }
    if (rep(1)) { *o.v = (*o.v + 1) % o.n; optChanged(); }
    if (clicked()) { optEdit = false; needDraw = true; }
  } else {
    optSel = nav(optSel, optN);
    if (clicked()) {
      const Opt& o = optList[optSel];
      if (o.n == 2) { *o.v = !*o.v; optChanged(); }
      else { optEdit = true; needDraw = true; }
    }
  }
  if (needDraw) {
    for (int i = 0; i < optN; i++) {
      optLab[i] = optList[i].name;
      const char* t = optList[i].txt[*optList[i].v];
      if (optEdit && i == optSel) snprintf(optBuf[i], 16, "<%s>", t); else snprintf(optBuf[i], 16, "%s", t);
      optVal[i] = optBuf[i];
    }
    drawList(optTitle, optLab, optVal, optN, optSel);
    needDraw = false;
  }
}
#include "esp_idf_version.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
// ================= ПИТАНИЕ: программный рубильник =================
// Глубокий сон ESP32-C3: ток самого чипа порядка единиц мкА (Wi-Fi, экран, шины выключаются).
// Будят кнопки A, B, OK: GPIO 0..2 — как раз те пины C3, которые умеют будить из глубокого сна.
// Чтобы не включиться от случайного нажатия в кармане, после пробуждения кнопку нужно ДЕРЖАТЬ ~1 секунду.
// API пробуждения из глубокого сна зависит от версии ESP-IDF (ядро arduino-esp32): в IDF 6.0 (ядро 4.x)
// старая esp_deep_sleep_enable_gpio_wakeup() удалена и заменена на ..._on_hp_periph_powerdown().
#if ESP_IDF_VERSION_MAJOR >= 6
  #define DEEP_GPIO_WAKE(mask) esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown((mask), ESP_GPIO_WAKEUP_GPIO_LOW)
  #define WOKE_BY_GPIO() ((esp_sleep_get_wakeup_causes() & (1u << ESP_SLEEP_WAKEUP_GPIO)) != 0)
#else
  #define DEEP_GPIO_WAKE(mask) esp_deep_sleep_enable_gpio_wakeup((mask), ESP_GPIO_WAKEUP_GPIO_LOW)
  #define WOKE_BY_GPIO() (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO)
#endif

static void waitButtonsReleased() {
  uint32_t t0 = millis();
  while ((!digitalRead(BTN_A) || !digitalRead(BTN_B) || !digitalRead(BTN_OK)) && millis() - t0 < 5000) delay(10);   // иначе проснёмся сразу
}
// удерживают ли кнопку ~1 с (дребезг до 80 мс отпусканием не считается)
static bool heldOneSecond() {
  uint32_t t0 = millis(); int rel = 0;
  while (millis() - t0 < 1000) {
    if (digitalRead(BTN_A) && digitalRead(BTN_B) && digitalRead(BTN_OK)) rel += 10; else rel = 0;
    if (rel >= 80) return false;
    delay(10);
  }
  return true;
}

void deepSleepNow() {
  waitButtonsReleased();
  const uint8_t pins[3] = {BTN_A, BTN_B, BTN_OK};
  uint64_t mask = 0;
  for (int i = 0; i < 3; i++) { pinMode(pins[i], INPUT_PULLUP); mask |= 1ULL << pins[i]; }
  DEEP_GPIO_WAKE(mask);
  for (int i = 0; i < 3; i++) gpio_hold_en((gpio_num_t)pins[i]);    // подтяжки кнопок сохраняются во сне
  gpio_deep_sleep_hold_en();
  esp_deep_sleep_start();
}
void powerOff() {
  saveSettings(); saveEpoch();
  d.clearDisplay(); d.setTextColor(WHITE); d.setTextSize(1);
  ctext("POWER OFF", 16, 2); ctext("hold any button", 42); ctext("to turn on", 52);
  d.display(); delay(1100);
  d.ssd1306_command(SSD1306_DISPLAYOFF);                         // экран и его зарядовая помпа — полностью выключить
  d.ssd1306_command(SSD1306_CHARGEPUMP); d.ssd1306_command(0x10);
  WiFi.disconnect(true, false); WiFi.mode(WIFI_OFF);
  Wire.end();
  deepSleepNow();
}

const char* setLab[6] = {"DISPLAY", "CLOCK", "SYSTEM", "PHONE LINK", "RESET", "POWER OFF"};
void settingsLoop() {
  int old = setSel;
  setSel = nav(setSel, 6);
  if (old != setSel) setConfirm = false;
  if (needDraw) {
    setLab[4] = (setConfirm && setSel == 4) ? "SURE? PRESS OK" : "RESET";
    setLab[5] = (setConfirm && setSel == 5) ? "SURE? PRESS OK" : "POWER OFF";
    drawList("SETTINGS", setLab, NULL, 6, setSel);
    needDraw = false;
  }
  if (clicked()) {
    optSel = 0; optEdit = false;
    switch (setSel) {
      case 0: optList = OPT_DISPLAY; optN = NOPT(OPT_DISPLAY); optTitle = "DISPLAY"; app = A_OPTS; break;
      case 1: optList = OPT_CLOCK;   optN = NOPT(OPT_CLOCK);   optTitle = "CLOCK";   app = A_OPTS; break;
      case 2: optList = OPT_SYSTEM;  optN = NOPT(OPT_SYSTEM);  optTitle = "SYSTEM";  app = A_OPTS; break;
      case 3: retApp = A_SET; phPage = 0; app = A_PHONE; break;
      case 4:
        if (!setConfirm) setConfirm = true;
        else { defaultSettings(); saveSettings(); optChanged(); setConfirm = false; }
        break;
      case 5:
        if (!setConfirm) setConfirm = true;
        else powerOff();
        break;
    }
    needDraw = true;
  }
}

// ================= ВЕБ-ПУЛЬТ =================
const char PAGE[] PROGMEM =
"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>CYBERDECK</title><style>\n"
":root{--bg:#080d12;--cd:#101921;--ac:#00e5a8;--tx:#d8e6ee;--mu:#6f8796}\n"
"*{box-sizing:border-box}body{margin:0 auto;max-width:600px;padding:14px;background:var(--bg);color:var(--tx);font:16px system-ui,sans-serif}\n"
"h1{font-size:18px;letter-spacing:5px;color:var(--ac);margin:6px 0 14px}\n"
".c{background:var(--cd);border:1px solid #1e2c37;border-radius:14px;padding:14px;margin-bottom:12px}\n"
"h2{font-size:11px;letter-spacing:2px;color:var(--mu);margin:0 0 10px;text-transform:uppercase}\n"
"textarea,input[type=text],input[type=password],input[type=number],input[type=date],input[type=file],select{width:100%;background:#0a1117;color:var(--tx);border:1px solid #243541;border-radius:10px;padding:10px;font:inherit;margin-bottom:6px}\n"
"textarea{min-height:70px;resize:vertical}#nb{min-height:240px;font-family:ui-monospace,Menlo,monospace;font-size:15px}\n"
"#preview{display:none;margin:10px 0;padding:16px;background:#0a1117;border:1px solid #243541;border-radius:10px;line-height:1.65;overflow:auto;overflow-wrap:anywhere}#preview h1,#preview h2,#preview h3{letter-spacing:0;color:var(--ac);text-transform:none;margin:1em 0 .45em}#preview h1{font-size:1.35em}#preview h2{font-size:1.2em}#preview h3{font-size:1.05em}#preview table{border-collapse:collapse;width:max-content;min-width:100%;max-width:none;table-layout:auto;margin:12px 0}#preview th,#preview td{border:1px solid #37505e;padding:7px 9px;text-align:left;vertical-align:top;min-width:90px;max-width:360px;white-space:normal;overflow-wrap:anywhere}#preview th{background:#14242d;color:var(--ac)}#preview blockquote{margin:10px 0;padding:6px 12px;border-left:3px solid var(--ac);color:#b9cbd5}#preview pre{white-space:pre-wrap;background:#101921;padding:10px;border-radius:8px}\n"
"button{background:var(--ac);color:#03130d;border:0;border-radius:10px;padding:10px 14px;font-weight:700;font-size:15px;margin:4px 8px 0 0}\n"
"button.g{background:#1b2a35;color:var(--tx)}button.s{background:#1b2a35;color:var(--tx);padding:7px 9px;margin:2px;font-size:17px;font-weight:400;min-width:36px}\n"
"#sy{max-height:150px;overflow:auto;margin-bottom:6px}.gl{font-size:10px;color:var(--mu);letter-spacing:1px;margin:6px 0 0}\n"
"#st,#fs,#hp,#ip,#cnt,#qf{font-size:12px;color:var(--mu)}#hp{line-height:1.6;margin-top:8px}#ip{min-height:18px;margin-top:6px}\n"
".mem{margin:10px 0 2px;padding:10px;background:#0a1117;border:1px solid #243541;border-radius:10px}.memhead{display:flex;justify-content:space-between;font-size:12px;margin-bottom:7px;color:var(--tx)}.meter{height:8px;background:#1b2a35;border-radius:8px;overflow:hidden}.meter>div{height:100%;width:0;background:var(--ac);border-radius:8px;transition:width .3s ease,background .3s ease}#fs{margin-top:6px}\n"
"#drop{border:1px dashed #37505e;border-radius:10px;padding:14px;text-align:center;color:var(--mu);margin:6px 0}#drop.on{border-color:var(--ac);color:var(--ac);background:#0c211c}\n"
".bulklist{max-height:190px;overflow:auto;margin:8px 0}.bulkrow{display:flex;align-items:center;gap:8px;padding:5px 2px;border-bottom:1px solid #1e2c37}.bulkrow input{width:auto;margin:0}.bulkrow span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.bulk summary{color:var(--ac);cursor:pointer;margin:8px 0}\n"
"#tt{position:fixed;left:50%;bottom:20px;transform:translateX(-50%);background:var(--ac);color:#03130d;padding:10px 18px;border-radius:20px;font-weight:700;display:none}\n"
"label{color:var(--mu);font-size:14px}input[type=range]{width:100%}\n"
"</style></head><body><h1>&#9889; CYBERDECK</h1>\n"
"<div class=\"c\"><h2>PIN</h2><input type=\"password\" id=\"pin\" placeholder=\"PIN\"><div id=\"st\">connecting...</div></div>\n"
"<div class=\"c\"><h2>Notes (files)</h2>\n"
"<input type=\"text\" id=\"nf\" placeholder=\"Search notes\" oninput=\"renderNotes()\">\n"
"<select id=\"nl\" onchange=\"openN()\"></select>\n"
"<input type=\"text\" id=\"nt\" placeholder=\"Title\">\n"
"<div id=\"sy\"></div>\n"
"<textarea id=\"nb\" oninput=\"updateCount()\" placeholder=\"Text. Kyrgyz, Turkish, formulas: x^2, \\int_0^\\pi \\sin x\\,dx, \\frac{a}{b}, \\sqrt{x}, \\alpha ...\"></textarea><div id=\"cnt\">0 characters · 0 words · 0 bytes</div>\n"
"<button class=\"g\" onclick=\"togglePreview()\">Show formatted answer</button><div id=\"preview\" lang=\"ru\"></div>\n"
"<button onclick=\"saveN('replace')\">Save</button><button class=\"g\" onclick=\"newN()\">New</button><button class=\"g\" onclick=\"duplicateN()\">Duplicate</button><button class=\"g\" onclick=\"delN()\">Delete</button>\n"
"<div class=\"mem\"><div class=\"memhead\"><span>Device storage</span><span id=\"mp\">—</span></div><div class=\"meter\" role=\"progressbar\" aria-label=\"LittleFS storage usage\" aria-valuemin=\"0\" aria-valuemax=\"100\" aria-valuenow=\"0\"><div id=\"mb\"></div></div><div id=\"fs\">Reading memory status...</div></div>\n"
"<h2 style=\"margin-top:14px\">Quick add to this note</h2>\n"
"<textarea id=\"na\" placeholder=\"Text to append to the end\"></textarea>\n"
"<button onclick=\"addN()\">Append</button>\n"
"<h2 style=\"margin-top:14px\">Batch import / backup</h2>\n"
"<input type=\"file\" id=\"im\" multiple onchange=\"queueFiles(this.files);this.value=''\" accept=\".txt,.md,.csv,.json,.jsonl,.ndjson,.log,.text,text/plain,text/markdown,text/csv,application/json\">\n"
"<label for=\"folder\">Add a folder</label>\n"
"<input type=\"file\" id=\"folder\" webkitdirectory directory multiple onchange=\"queueFiles(this.files)\">\n"
"<div id=\"drop\" ondragover=\"event.preventDefault();this.classList.add('on')\" ondragleave=\"this.classList.remove('on')\" ondrop=\"dropFiles(event)\">Drop files here or choose a folder</div><div id=\"qf\">0 files queued</div>\n"
"<button onclick=\"importFiles()\">Import queued</button><button class=\"g\" onclick=\"exportAll()\">Export all JSON</button>\n"
"<details class=\"bulk\"><summary>Bulk manage selected notes (<span id=\"sc\">0</span>)</summary><div class=\"bulklist\" id=\"bulklist\"></div><button class=\"g\" onclick=\"selectVisible(true)\">Select visible</button><button class=\"g\" onclick=\"selectVisible(false)\">Clear selection</button><button class=\"g\" onclick=\"exportSelected()\">Export selected</button><button class=\"g\" onclick=\"deleteSelected()\">Delete selected</button></details>\n"
"<div id=\"ip\"></div>\n"
"<div id=\"hp\">x^2 &rarr; x&sup2; &nbsp; x_{i} &rarr; x&#7522; &nbsp; \\frac{a}{b} &rarr; a/b &nbsp; \\sqrt[3]{x} &nbsp; \\vec{F} \\dot{x} \\bar{x}<br>\\int \\sum \\prod \\partial \\nabla \\infty \\pi \\alpha \\Omega \\hbar \\pm \\approx \\neq \\leq \\geq<br>Literals: \\_ \\^ \\$ &nbsp; New line: Enter or \\\\<br>Up to 200 notes, 1000000 bytes per note. Text imports up to 3.5 MB are split into notes; large uploads are sent in 4 KB blocks. JSONL accepts one JSON object per line with title and body/text/content. Total storage depends on free space.</div></div>\n"
"<div class=\"c\"><h2>Timer</h2>\n"
"<button class=\"g\" onclick=\"tm(5)\">5 min</button><button class=\"g\" onclick=\"tm(10)\">10</button><button class=\"g\" onclick=\"tm(25)\">25</button><button class=\"g\" onclick=\"tm(45)\">45</button>\n"
"<input type=\"number\" id=\"cm\" placeholder=\"minutes\" style=\"margin-top:10px\"><button onclick=\"tm($('cm').value)\">Start</button></div>\n"
"<div class=\"c\"><h2>Countdown on home screen</h2><input type=\"text\" id=\"en\" placeholder=\"Event name\"><input type=\"date\" id=\"ed\"><button onclick=\"ev()\">Save</button><button class=\"g\" onclick=\"evc()\">Clear</button></div>\n"
"<div class=\"c\"><h2>Display</h2><label>Brightness</label><input type=\"range\" min=\"0\" max=\"4\" value=\"3\" id=\"br\" onchange=\"st('bright',this.value)\">\n"
"<label><input type=\"checkbox\" id=\"iv\" onchange=\"st('invert',this.checked?1:0)\"> Invert colors</label></div>\n"
"<div id=\"tt\"></div><script>\n"
"const $=i=>document.getElementById(i);$('pin').value=localStorage.getItem('pin')||'';\n"
"function T(t){const e=$('tt');e.textContent=t;e.style.display='block';setTimeout(()=>e.style.display='none',2200)}\n"
"function Q(o){o=o||{};o.pin=$('pin').value;localStorage.setItem('pin',o.pin);return new URLSearchParams(o).toString()}\n"
"async function J(u,o){try{const r=await fetch(u,o);return await r.json()}catch(e){return{ok:false,err:'no connection'}}}\n"
"function P(u,o){return J(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:Q(o)})}\n"
"function G(u,o){return J(u+'?'+Q(o))}\n"
"function esc(s){return s.replace(/[&<>]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;'}[c]))}\n"
"function inlineMd(s){return esc(s).replace(/`([^`]+)`/g,'<code>$1</code>').replace(/\\*\\*([^*]+)\\*\\*/g,'<strong>$1</strong>').replace(/\\*([^*]+)\\*/g,'<em>$1</em>')}\n"
"function mdCells(s){return s.trim().replace(/^\\|/,'').replace(/\\|$/,'').split('|').map(x=>x.trim())}\n"
"function renderMarkdown(src){const a=src.replace(/\\r/g,'').split('\\n'),out=[];let i=0;while(i<a.length){let s=a[i];if(!s.trim()){i++;continue}if(/^```/.test(s)){let code=[];i++;while(i<a.length&&!/^```/.test(a[i]))code.push(a[i++]);i++;out.push('<pre><code>'+esc(code.join('\\n'))+'</code></pre>');continue}if(/^\\s*\\|/.test(s)&&i+1<a.length&&/^\\s*\\|?\\s*:?-{3,}/.test(a[i+1])){const h=mdCells(s);i+=2;let rows=[];while(i<a.length&&/^\\s*\\|/.test(a[i]))rows.push(mdCells(a[i++]));out.push('<table><thead><tr>'+h.map(x=>'<th>'+inlineMd(x)+'</th>').join('')+'</tr></thead><tbody>'+rows.map(r=>'<tr>'+h.map((_,k)=>'<td>'+inlineMd(r[k]||'')+'</td>').join('')+'</tr>').join('')+'</tbody></table>');continue}let m=s.match(/^(#{1,6})\\s+(.*)$/);if(m){let n=m[1].length;out.push('<h'+n+'>'+inlineMd(m[2])+'</h'+n+'>');i++;continue}if(/^\\s*[-*+]\\s+/.test(s)||/^\\s*\\d+\\.\\s+/.test(s)){let ordered=/^\\s*\\d+\\.\\s+/.test(s),tag=ordered?'ol':'ul',items=[];while(i<a.length&&(/^\\s*[-*+]\\s+/.test(a[i])||/^\\s*\\d+\\.\\s+/.test(a[i]))){items.push('<li>'+inlineMd(a[i++].replace(/^\\s*(?:[-*+]\\s+|\\d+\\.\\s+)/,''))+'</li>')}out.push('<'+tag+'>'+items.join('')+'</'+tag+'>');continue}if(/^>\\s?/.test(s)){let q=[];while(i<a.length&&/^>/.test(a[i]))q.push(inlineMd(a[i++].replace(/^>\\s?/,'')));out.push('<blockquote>'+q.join('<br>')+'</blockquote>');continue}let p=[];while(i<a.length&&a[i].trim()&&!/^#{1,6}\\s|^```|^\\s*[-*+]\\s+|^\\s*\\d+\\.\\s+|^>/.test(a[i])&&!(/^\\s*\\|/.test(a[i])&&i+1<a.length&&/^\\s*\\|?\\s*:?-{3,}/.test(a[i+1])))p.push(inlineMd(a[i++]));out.push('<p>'+p.join('<br>')+'</p>')}return out.join('')}\n"
"let previewMathReady=false;function loadMathJax(){if(previewMathReady)return Promise.resolve();previewMathReady=true;window.MathJax={tex:{inlineMath:[['\\\\(','\\\\)'],['$','$']],displayMath:[['\\\\[','\\\\]']]},options:{skipHtmlTags:['script','noscript','style','textarea','pre','code']}};return new Promise(resolve=>{const s=document.createElement('script');s.src='https://cdn.jsdelivr.net/npm/mathjax@3/es5/tex-mml-chtml.js';s.onload=resolve;s.onerror=()=>{previewMathReady=false;resolve()};document.head.appendChild(s)})}\n"
"async function togglePreview(){const p=$('preview'),show=getComputedStyle(p).display==='none';if(!show){p.style.display='none';return}p.innerHTML=renderMarkdown($('nb').value);p.style.display='block';await loadMathJax();if(window.MathJax&&MathJax.typesetPromise)try{await MathJax.typesetPromise([p])}catch(e){}}\n"
"let cur=0,tgt=$('nb'),noteItems=[],importBusy=false,pendingFiles=[],selectedIds=new Set();$('nb').onfocus=()=>tgt=$('nb');$('na').onfocus=()=>tgt=$('na');\n"
"const SYM=[['MATH','\\u222B \\u2202 \\u2207 \\u2211 \\u220F \\u221A \\u221E \\u00B1 \\u00D7 \\u00F7 \\u00B7 \\u2248 \\u2260 \\u2261 \\u2264 \\u2265 \\u00B0 \\u2032 \\u2192 \\u2190 \\u2191 \\u2193 \\u2208 \\u2282 \\u2283 \\u222A \\u2229 \\u2200 \\u2203 \\u2205 \\u2227 \\u2228 \\u2220 \\u22A5 \\u2225 \\u210F \\u00B2 \\u00B3 \\u207F'],\n"
"['GREEK','\\u03B1 \\u03B2 \\u03B3 \\u03B4 \\u03B5 \\u03B6 \\u03B7 \\u03B8 \\u03B9 \\u03BA \\u03BB \\u03BC \\u03BD \\u03BE \\u03C0 \\u03C1 \\u03C3 \\u03C4 \\u03C5 \\u03C6 \\u03C7 \\u03C8 \\u03C9 \\u0393 \\u0394 \\u0398 \\u039B \\u039E \\u03A0 \\u03A3 \\u03A6 \\u03A8 \\u03A9'],\n"
"['KY / TR','\\u04A3 \\u04A2 \\u04E9 \\u04E8 \\u04AF \\u04AE \\u00E7 \\u00C7 \\u011F \\u011E \\u0131 \\u0130 \\u00F6 \\u00D6 \\u015F \\u015E \\u00FC \\u00DC']];\n"
"const TPL=[['x^{}',3,1],['x_{}',3,1],['\\\\frac{}{}',6,3],['\\\\sqrt{}',6,1],['\\u222B_{}^{}',3,0],['\\\\vec{}',5,1],['\\\\dot{}',5,1]];\n"
"(function(){let h='';for(const g of SYM){h+='<div class=\"gl\">'+g[0]+'</div>';for(const c of g[1].split(' '))h+='<button class=\"s\" onpointerdown=\"event.preventDefault()\" onclick=\"ins(\\''+c+'\\',0)\">'+c+'</button>'}\n"
"h+='<div class=\"gl\">TEMPLATES</div>';TPL.forEach((t,i)=>h+='<button class=\"s\" style=\"font-size:14px\" onpointerdown=\"event.preventDefault()\" onclick=\"tp('+i+')\">'+t[0]+'</button>');$('sy').innerHTML=h})();\n"
"function ins(s,back){const a=tgt,p=a.selectionStart;a.value=a.value.slice(0,p)+s+a.value.slice(a.selectionEnd);a.selectionStart=a.selectionEnd=p+s.length-back;a.focus()}\n"
"function tp(i){const t=TPL[i];ins(t[0],t[0].length-t[1])}\n"
"function visibleNotes(){const q=$('nf').value.trim().toLocaleLowerCase();return noteItems.filter(n=>!q||(n.t||'').toLocaleLowerCase().includes(q))}\n"
"function renderNotes(){let a=visibleNotes();if(cur&&!a.some(n=>n.id===cur)){const c=noteItems.find(n=>n.id===cur);if(c)a.unshift(c)}\n"
"$('nl').innerHTML='<option value=\"0\">+ new note</option>'+a.map(n=>'<option value=\"'+n.id+'\">'+esc(n.t||'(untitled)')+' \\u00B7 '+n.s+' B</option>').join('');$('nl').value=String(cur);$('bulklist').innerHTML=a.map(n=>'<label class=\"bulkrow\"><input type=\"checkbox\" '+(selectedIds.has(n.id)?'checked':'')+' onchange=\"toggleSelected('+n.id+',this.checked)\"><span>'+esc(n.t||'(untitled)')+' · '+n.s+' B</span></label>').join('')||'<div class=\"gl\">No matching notes</div>';updateSelectedCount()}\n"
"function toggleSelected(id,on){if(on)selectedIds.add(id);else selectedIds.delete(id);updateSelectedCount()}function updateSelectedCount(){$('sc').textContent=selectedIds.size}\n"
"function selectVisible(on){for(const n of visibleNotes()){if(on)selectedIds.add(n.id);else selectedIds.delete(n.id)}renderNotes()}\n"
"function updateCount(){const s=$('nb').value,words=s.trim()?s.trim().split(/\\s+/).length:0;$('cnt').textContent=s.length+' characters · '+words+' words · '+new TextEncoder().encode(s).length+' bytes'}\n"
"function fmtBytes(n){if(n<1024)return n+' B';const u=['KB','MB','GB'];let v=n/1024,i=0;while(v>=1024&&i<u.length-1){v/=1024;i++}return v.toFixed(v<10?1:0)+' '+u[i]}\n"
"function updateMemory(r){const total=Math.max(0,Number(r.total)||0),free=Math.max(0,Math.min(total,Number(r.free)||0)),used=Math.max(0,Math.min(total,Number.isFinite(Number(r.used))?Number(r.used):total-free)),pct=total?Math.round(used*100/total):0,b=$('mb'),bar=b.parentElement; b.style.width=pct+'%';b.style.background=pct>=90?'#ff5868':pct>=75?'#ffc04d':'var(--ac)';bar.setAttribute('aria-valuenow',pct);$('mp').textContent=total?pct+'%':'—';const count=typeof r.notes==='number'?r.notes:noteItems.length;$('fs').textContent=total?fmtBytes(used)+' used · '+fmtBytes(free)+' free of '+fmtBytes(total)+' · '+count+'/200 notes':'Storage unavailable'}\n"
"async function refresh(){const r=await G('/api/notes');if(!r.ok){$('nl').innerHTML='';updateMemory({});return}noteItems=r.notes||[];const live=new Set(noteItems.map(n=>n.id));for(const id of selectedIds)if(!live.has(id))selectedIds.delete(id);renderNotes();updateMemory(r)}\n"
"async function openN(){cur=+$('nl').value;if(!cur){$('nt').value='';$('nb').value='';return}\n"
"try{const r=await fetch('/api/note?'+Q({id:cur}));const t=await r.text();const k=t.indexOf('\\n');$('nt').value=k<0?t:t.slice(0,k);$('nb').value=k<0?'':t.slice(k+1);updateCount()}catch(e){T('error')}}\n"
"function newN(){cur=0;$('nl').value=0;$('nt').value='';$('nb').value='';updateCount();$('nb').focus()}\n"
"async function duplicateN(){if(!cur&&!$('nt').value.trim()&&!$('nb').value.trim()){T('Nothing to duplicate');return}const title=( $('nt').value.trim()||'Note')+' copy',r=await postImported(title,$('nb').value);if(r.ok){cur=r.id;await refresh();$('nl').value=String(cur);T('Duplicate created')}else T(r.err||'error')}\n"
"async function uploadNote(action,id,title,body){const bytes=new TextEncoder().encode(body);if(bytes.length>1000000)return{ok:false,err:'note limit is 1000000 bytes'};const token=Date.now().toString(36)+'-'+Math.random().toString(36).slice(2);let uid=id||0,begun=false;async function req(phase,extra,chunk){const q=Object.assign({phase:phase,id:uid,token:token},extra||{});const r=await fetch('/api/noteupload?'+Q(q),{method:'POST',headers:{'Content-Type':'text/plain;charset=utf-8'},body:chunk});return await r.json()}try{let r=await req('start',{action:action,title:title,size:bytes.length});if(!r.ok)return r;begun=true;uid=r.id;updateMemory(r);let start=0;while(start<bytes.length){let end=Math.min(start+4096,bytes.length);while(end<bytes.length&&(bytes[end]&192)===128)end--;if(end===start)end=Math.min(start+4096,bytes.length);r=await req('chunk',{},bytes.slice(start,end));if(!r.ok)throw Error(r.err||'upload failed');start=end;updateMemory(r);$('ip').textContent='Uploading '+fmtBytes(start)+' / '+fmtBytes(bytes.length)}r=await req('finish');if(!r.ok)throw Error(r.err||'save failed');updateMemory(r);return r}catch(e){if(begun)try{await req('abort')}catch(x){}return{ok:false,err:e.message||'upload failed'}}}\n"
"async function send(m,body){const t=$('nt').value.trim();const r=await uploadNote(m,cur,t,body);if(r.ok){cur=r.id;await refresh();T('Saved \\u2713 '+r.size+' B');return true}T(r.err||'error');return false}\n"
"async function postImported(title,body){return await uploadNote('replace',0,title,body)}\n"
"function fileTitle(f){return importTitle(f.webkitRelativePath||f.name)}function importTitle(s){return s.replace(/\\//g,' - ').replace(/\\.[^.]+$/,'').replace(/[_-]+/g,' ').trim().slice(0,60)||'Imported note'}\n"
"function queueFiles(list){const keys=new Set(pendingFiles.map(f=>(f.webkitRelativePath||f.name)+'|'+f.size+'|'+f.lastModified));for(const f of Array.from(list||[])){const k=(f.webkitRelativePath||f.name)+'|'+f.size+'|'+f.lastModified;if(!keys.has(k)){pendingFiles.push(f);keys.add(k)}}const bytes=pendingFiles.reduce((a,f)=>a+f.size,0);$('qf').textContent=pendingFiles.length+' files queued · '+(bytes<1048576?Math.round(bytes/1024)+' KB':(bytes/1048576).toFixed(1)+' MB')}\n"
"function dropFiles(e){e.preventDefault();$('drop').classList.remove('on');queueFiles(e.dataTransfer.files)}\n"
"function noteRecord(n,k){if(!n||typeof n!=='object')return null;const body=typeof n.body==='string'?n.body:(typeof n.text==='string'?n.text:(typeof n.content==='string'?n.content:null));if(body===null)return null;return{title:String(n.title||('Note '+k)),body:body}}\n"
"function splitUtf8(s){const max=1000000,out=[];let start=0,i=0,bytes=0,lastBreak=-1;while(i<s.length){const cp=s.codePointAt(i),step=cp>65535?2:1,n=cp<=127?1:cp<=2047?2:cp<=65535?3:4;if(bytes+n>max){let end=lastBreak>start?lastBreak:i;if(end<=start)end=i;out.push(s.slice(start,end));start=end;i=end;bytes=0;lastBreak=-1;continue}bytes+=n;i+=step;if(cp===10)lastBreak=i}if(start<s.length||!out.length)out.push(s.slice(start));return out}\n"
"function partTitle(title,k,total){if(total===1)return title;const s=' ('+(k+1)+'/'+total+')',a=Array.from(title);return a.slice(0,Math.max(0,60-Array.from(s).length)).join('')+s}\n"
"async function importFiles(){if(importBusy)return;const files=pendingFiles.slice();if(!files.length){T('Choose files or a folder first');return}importBusy=true;$('im').disabled=true;$('folder').disabled=true;let saved=0,failed=0,skipped=0,fi=0,stopReason='';const errors=[];\n"
"function error(msg){failed++;if(errors.length<8)errors.push(msg)}\n"
"async function one(title,body,label){const parts=splitUtf8(body);for(let k=0;k<parts.length&&!stopReason;k++){const r=await postImported(partTitle(title,k,parts.length),parts[k]);if(r.ok){saved++;updateMemory(r)}else{failed++;const why=r.err||'import failed';if(errors.length<8)errors.push(label+' part '+(k+1)+'/'+parts.length+': '+why);stopReason=why}$('ip').textContent='Importing '+(fi+1)+'/'+files.length+' · part '+(k+1)+'/'+parts.length+' · saved '+saved}}\n"
"async function jsonLine(line,label){if(!line.trim())return;let n;try{n=JSON.parse(line)}catch(e){error(label+': invalid JSON line');return}const item=noteRecord(n,1);if(!item){error(label+': missing text');return}await one(item.title,item.body,label)}\n"
"async function jsonLines(f){let lineNo=0;if(!f.stream){for(const line of (await f.text()).split(/\\r?\\n/)){lineNo++;await jsonLine(line,f.name+' #'+lineNo);if(stopReason)break}return}const reader=f.stream().getReader(),decoder=new TextDecoder();let buf='',dropping=false;while(!stopReason){const part=await reader.read();buf+=decoder.decode(part.value,{stream:!part.done});let p;while((p=buf.indexOf('\\n'))>=0&&!stopReason){const line=buf.slice(0,p);buf=buf.slice(p+1);lineNo++;if(dropping){dropping=false;continue}if(line.length>3500000){error(f.name+' #'+lineNo+': JSONL record too large');continue}await jsonLine(line,f.name+' #'+lineNo)}if(buf.length>3500000){if(!dropping)error(f.name+': JSONL record too large');dropping=true;buf=''}if(part.done)break}if(buf.trim()&&!dropping&&!stopReason){lineNo++;await jsonLine(buf,f.name+' #'+lineNo)}}\n"
"try{for(;fi<files.length&&!stopReason;fi++){const f=files[fi],name=f.webkitRelativePath||f.name;$('ip').textContent='Reading '+(fi+1)+'/'+files.length+' · saved '+saved;if(f.size>3500000){skipped++;if(errors.length<8)errors.push(name+': source exceeds 3.5 MB');continue}if(/\\.(jsonl|ndjson)$/i.test(f.name)){await jsonLines(f);continue}if(/\\.json$/i.test(f.name)){let data;try{data=JSON.parse(await f.text())}catch(e){error(name+': invalid JSON');continue}const arr=Array.isArray(data)?data:(Array.isArray(data.notes)?data.notes:[data]);for(let k=0;k<arr.length&&!stopReason;k++){const item=noteRecord(arr[k],k+1);if(!item){error(name+' #'+(k+1)+': missing text');continue}await one(item.title,item.body,name+' #'+(k+1))}}else{await one(fileTitle(f),await f.text(),name)}}}catch(e){error('Import stopped: '+e.message)}finally{importBusy=false;$('im').disabled=false;$('folder').disabled=false;pendingFiles=[];$('qf').textContent='0 files queued';$('im').value='';$('folder').value='';await refresh()}\n"
"const summary='Imported '+saved+' · failed '+failed+' · skipped '+skipped+(stopReason?' · stopped: '+stopReason:'');$('ip').textContent=summary+(errors.length?' · '+errors.join(' | '):'');T(summary)}\n"
"async function exportIds(ids,name){if(importBusy)return;if(!ids.length){T('Select notes first');return}importBusy=true;$('im').disabled=true;$('folder').disabled=true;try{const out=[];for(let i=0;i<ids.length;i++){const n=noteItems.find(x=>x.id===ids[i]);if(!n)continue;const resp=await fetch('/api/note?'+Q({id:n.id}));if(!resp.ok)throw Error('Could not read '+(n.t||n.id));const raw=await resp.text(),k=raw.indexOf('\\n');out.push({title:k<0?raw:raw.slice(0,k),body:k<0?'':raw.slice(k+1)});$('ip').textContent='Preparing backup '+(i+1)+'/'+ids.length}const blob=new Blob([JSON.stringify({format:'CyberdeckOS notes',version:1,notes:out})],{type:'application/json;charset=utf-8'}),a=document.createElement('a');a.href=URL.createObjectURL(blob);a.download=name+'-'+new Date().toISOString().slice(0,10)+'.json';document.body.appendChild(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(a.href),1000);$('ip').textContent='Backup ready · '+out.length+' notes';T('Exported '+out.length+' notes')}catch(e){$('ip').textContent='Export failed: '+e.message;T('Export failed')}finally{importBusy=false;$('im').disabled=false;$('folder').disabled=false}}\n"
"async function exportAll(){await exportIds(noteItems.map(n=>n.id),'cyberdeck-notes')}async function exportSelected(){await exportIds([...selectedIds],'cyberdeck-selected-notes')}\n"
"async function deleteSelected(){const ids=[...selectedIds];if(importBusy)return;if(!ids.length){T('Select notes first');return}if(!confirm('Delete '+ids.length+' selected notes?'))return;importBusy=true;try{const r=await P('/api/notesdel',{ids:ids.join(',')});if(!r.ok)throw Error(r.err||'delete failed');selectedIds.clear();if(ids.includes(cur)){cur=0;$('nt').value='';$('nb').value='';updateCount()}await refresh();T('Deleted '+r.deleted+' notes')}catch(e){T(e.message)}finally{importBusy=false}}\n"
"async function saveN(){await send('replace',$('nb').value)}\n"
"async function addN(){const b=$('na').value;if(!b.trim())return;if(await send('append',b)){$('na').value='';openN()}}\n"
"async function delN(){if(!cur||!confirm('Delete this note?'))return;const r=await P('/api/notedel',{id:cur});if(r.ok){cur=0;$('nt').value='';$('nb').value='';refresh();T('Deleted')}else T(r.err||'error')}\n"
"async function ev(){const r=await P('/api/event',{name:$('en').value.trim(),date:$('ed').value});T(r.ok?'Saved \\u2713':(r.err||'error'))}\n"
"async function evc(){const r=await P('/api/event',{name:'',date:''});T(r.ok?'Cleared':(r.err||'error'))}\n"
"async function tm(m){m=parseInt(m);if(!m)return;const r=await P('/api/timer',{min:m});T(r.ok?'Timer '+m+' min':(r.err||'error'))}\n"
"async function st(k,v){await P('/api/set',{k:k,v:v})}\n"
"async function poll(){const s=await G('/api/state');$('st').textContent=s.ok?('online \\u00B7 '+s.time+' \\u00B7 notes '+s.notes):'offline / wrong PIN'}\n"
"poll();refresh();setInterval(poll,10000);\n"
"</script></body></html>";

bool checkPin() {
  if (strlen(WEB_PIN) == 0) return true;
  if (server.arg("pin") == WEB_PIN) return true;
  server.send(401, "application/json", "{\"ok\":false,\"err\":\"wrong PIN\"}");
  return false;
}
void replyOk() { server.send(200, "application/json", "{\"ok\":true}"); }
void replyErr(int code, const char* m) { server.send(code, "application/json", String("{\"ok\":false,\"err\":\"") + m + "\"}"); }
String jsonEsc(const String& s) {
  String o; o.reserve(s.length() + 8);
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if ((uint8_t)c < 32) o += ' ';
    else o += c;
  }
  return o;
}

void handleRoot() { server.send_P(200, "text/html", PAGE); }
void handleNotes() {
  if (!checkPin()) return;
  String j; j.reserve(96 + nmN * 96);
  j = String("{\"ok\":true,\"free\":") + fsFree() + ",\"used\":" + fsUsed() + ",\"total\":" + fsTotal() + ",\"notes\":[";
  for (int i = 0; i < nmN; i++) {
    if (i) j += ',';
    j += String("{\"id\":") + nm[i].id + ",\"t\":\"" + jsonEsc(nm[i].title) + "\",\"s\":" + nm[i].size + "}";
  }
  j += "]}";
  server.send(200, "application/json; charset=utf-8", j);
}
void handleNoteGet() {
  if (!checkPin()) return;
  String p = notePath(server.arg("id").toInt());
  if (!fsOk || !LittleFS.exists(p)) { replyErr(404, "not found"); return; }
  File f = LittleFS.open(p, "r");
  server.streamFile(f, "text/plain; charset=utf-8");
  f.close();
}
void handleNoteSave() {
  if (!checkPin()) return;
  if (noteUploadActive) { replyErr(409, "note upload in progress"); return; }
  if (!fsOk) { replyErr(500, "no storage"); return; }
  int id = server.arg("id").toInt();
  String mode = server.arg("mode"), title = server.arg("title");
  title.trim(); title.replace('\n', ' '); title.replace('\r', ' ');
  String body = server.arg("plain");
  body.replace("\r", "");
  if (body.length() > MAX_DIRECT_NOTE) { replyErr(413, "use chunked upload for notes over 20000 B"); return; }
  if (fsFree() < body.length() + 4096) { replyErr(507, "storage full"); return; }
  String p = id > 0 ? notePath(id) : String("");
  bool exists = id > 0 && LittleFS.exists(p);
  if (!exists) {
    if (nmN >= MAXN) { replyErr(409, "too many notes (200)"); return; }
    id = nextNoteId++; p = notePath(id); mode = "replace";
    if (!title.length()) { title = u8sub(body, 0, 24); title.replace('\n', ' '); title.trim(); }
    if (!title.length()) title = String("Note ") + id;
  }
  title = u8sub(title, 0, 60);
  uint32_t total = 0;
  if (mode == "append") {
    File a = LittleFS.open(p, "r"); uint32_t oldBody = 0;
    if (a) { uint32_t old = a.size(); a.readStringUntil('\n'); oldBody = old > a.position() ? old - a.position() : 0; a.close(); }
    if (oldBody + body.length() > MAX_NOTE) { replyErr(413, "note limit is 1000000 bytes"); return; }
    File f = LittleFS.open(p, "a");
    if (!f) { replyErr(500, "write failed"); return; }
    f.print("\n"); f.print(body); total = f.size(); f.close();
  } else {
    File f = LittleFS.open(p, "w");
    if (!f) { replyErr(500, "write failed"); return; }
    f.print(title); f.print("\n"); f.print(body); total = f.size(); f.close();
  }
  updateNoteMeta((uint16_t)id); notesDirty = true;
  server.send(200, "application/json", String("{\"ok\":true,\"id\":") + id + ",\"size\":" + total + ",\"notes\":" + nmN + ",\"used\":" + fsUsed() + ",\"free\":" + fsFree() + ",\"total\":" + fsTotal() + "}");
  if (app == A_NOTES && ntMode == 0) needDraw = true;
}
void handleNoteDel() {
  if (!checkPin()) return;
  if (noteUploadActive) { replyErr(409, "note upload in progress"); return; }
  int id = server.arg("id").toInt();
  if (id > 0 && fsOk) LittleFS.remove(notePath(id));
  scanNotes(); notesDirty = false; needDraw = true;
  if (app == A_NOTES) { ntMode = 0; ntSel = 0; }
  replyOk();
}
void handleNotesDel() {
  if (!checkPin()) return;
  if (noteUploadActive) { replyErr(409, "note upload in progress"); return; }
  if (!fsOk) { replyErr(500, "no storage"); return; }
  String ids = server.arg("ids");
  if (!ids.length() || ids.length() > 1600) { replyErr(400, "bad note list"); return; }
  int removed = 0, pos = 0, seen = 0;
  while (pos < (int)ids.length() && seen < MAXN) {
    int comma = ids.indexOf(',', pos);
    int end = comma < 0 ? ids.length() : comma;
    int id = ids.substring(pos, end).toInt();
    if (id > 0 && id <= 65535 && LittleFS.remove(notePath(id))) removed++;
    pos = end + 1; seen++;
  }
  scanNotes(); notesDirty = false; needDraw = true;
  if (app == A_NOTES) { ntMode = 0; ntSel = 0; }
  server.send(200, "application/json", String("{\"ok\":true,\"deleted\":") + removed + "}");
}
void handleEvent() {
  if (!checkPin()) return;
  String n = server.arg("name"); n.trim();
  String dd = server.arg("date");
  int y = 0, m = 0, day = 0;
  if (!n.length() || sscanf(dd.c_str(), "%d-%d-%d", &y, &m, &day) != 3 || y < 2000 || m < 1 || m > 12 || day < 1 || day > 31) {
    evName = ""; evY = 0;
    prefs.putString("evn", ""); prefs.putShort("evy", 0);
  } else {
    evName = u8sub(n, 0, 20); evY = y; evM = m; evD = day;
    prefs.putString("evn", evName); prefs.putShort("evy", y); prefs.putShort("evm", m); prefs.putShort("evd", day);
  }
  lastSecDrawn = -1;
  replyOk();
}
void handleTimer() {
  if (!checkPin()) return;
  int m = server.arg("min").toInt();
  if (m < 1 || m > 600) { replyErr(400, "1-600 min"); return; }
  cdMin = m % 100; cdSec = 0;
  cdStart(m * 60UL);
  remoteTimer = true;
  replyOk();
}
void handleSet() {
  if (!checkPin()) return;
  String k = server.arg("k"); int v = server.arg("v").toInt();
  if (k == "bright") S.bright = constrain(v, 0, 4);
  else if (k == "invert") S.invert = (v != 0);
  else { replyErr(400, "bad key"); return; }
  applyHw(); saveSettings(); needDraw = true;
  replyOk();
}
void handleState() {
  if (!checkPin()) return;
  struct tm ti; char tb[12] = "--:--:--";
  if (getTm(ti)) strftime(tb, sizeof(tb), "%H:%M:%S", &ti);
  server.send(200, "application/json", String("{\"ok\":true,\"time\":\"") + tb + "\",\"notes\":" + nmN + ",\"free\":" + fsFree() + "}");
}
void startRoutes() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/notes", HTTP_GET, handleNotes);
  server.on("/api/note", HTTP_GET, handleNoteGet);
  server.on("/api/note", HTTP_POST, handleNoteSave);
  server.on("/api/noteupload", HTTP_POST, handleNoteUpload);
  server.on("/api/notedel", HTTP_POST, handleNoteDel);
  server.on("/api/notesdel", HTTP_POST, handleNotesDel);
  server.on("/api/event", HTTP_POST, handleEvent);
  server.on("/api/timer", HTTP_POST, handleTimer);
  server.on("/api/set", HTTP_POST, handleSet);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/ai", HTTP_ANY, handleAiIn);          // ответ ИИ от телефона / этапы / ошибки
  server.on("/api/aiinfo", HTTP_GET, handleAiInfo);    // какой режим AI выбран на дисплее
  server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
}
void handleIncoming() {
  if (remoteTimer) {
    remoteTimer = false; wakeDisp();
    if (!isGame(app)) { app = A_TIMER; needDraw = true; }
  }
  if (aiInFlag || aiInErrFlag) aiIncomingApply();
}
// ================= ИГРЫ =================
void saveHigh(const char* key, int v) { prefs.putInt(key, v); }

// ================= GAME: NEON RAID =================
struct RaidEnemy { int16_t x,y; int8_t vx; uint8_t hp,type; bool active; uint32_t fireAt,moveAt; };
struct RaidBolt { int16_t x,y; int8_t vx,vy; bool active; };
struct RaidFx { int8_t x,y,vx,vy; uint8_t life; bool active; };
RaidEnemy raidEnemies[5];
RaidBolt raidShots[5], raidHostile[7];
RaidFx raidFx[10];
int raidShipX=64, raidScore=0, raidLives=3, raidWave=1, raidHigh=0;
int16_t raidShipPosQ4=64*16, raidShipVelQ4=0;
int raidBossX=64, raidBossHp=0, raidBossMax=0;
uint8_t raidSpawned=0, raidSpawnGoal=0;
bool raidBoss=false, raidDead=false;
int8_t raidBossDir=1;
uint32_t raidTickAt=0, raidFireAt=0, raidSpawnAt=0, raidBossFireAt=0;
uint32_t raidShieldUntil=0, raidEmpUntil=0, raidEmpReadyAt=0, raidWaveClearAt=0;

bool raidFuture(uint32_t deadline,uint32_t now) { return (int32_t)(deadline-now)>0; }
void raidBurst(int x,int y) {
  for(int n=0;n<4;n++) for(int i=0;i<10;i++) if(!raidFx[i].active) {
    raidFx[i]={(int8_t)x,(int8_t)y,(int8_t)((int)(rnd()%5)-2),
      (int8_t)((int)(rnd()%5)-2),(uint8_t)(5+rnd()%6),true}; break;
  }
}
void raidBeginWave(uint32_t now) {
  raidSpawned=0; raidSpawnGoal=5+min(5,(raidWave-1)/2); raidWaveClearAt=0;
  if(raidWave%5==0) {
    raidBoss=true; raidBossMax=raidBossHp=20+raidWave*3; raidBossX=64; raidBossDir=1; raidBossFireAt=now+500;
  } else { raidBoss=false; raidSpawnAt=now+250; }
}
void raidInit() {
  memset(raidEnemies,0,sizeof(raidEnemies)); memset(raidShots,0,sizeof(raidShots));
  memset(raidHostile,0,sizeof(raidHostile)); memset(raidFx,0,sizeof(raidFx));
  raidShipX=64; raidShipPosQ4=64*16; raidShipVelQ4=0;
  raidScore=0; raidLives=3; raidWave=1; raidDead=false;
  raidShieldUntil=millis()+1200; raidEmpUntil=0; raidEmpReadyAt=0;
  raidTickAt=raidFireAt=millis(); raidBeginWave(millis());
}
void raidAddPlayerBolt(int x,int y,int vy) {
  for(int i=0;i<5;i++) if(!raidShots[i].active) { raidShots[i]={(int16_t)x,(int16_t)y,0,(int8_t)vy,true}; return; }
}
void raidAddHostileBolt(int x,int y,int vx,int vy) {
  for(int i=0;i<7;i++) if(!raidHostile[i].active) { raidHostile[i]={(int16_t)x,(int16_t)y,(int8_t)vx,(int8_t)vy,true}; return; }
}
void raidFirePlayer(uint32_t now) {
  raidAddPlayerBolt(raidShipX-2,47,-3); raidAddPlayerBolt(raidShipX+2,47,-3); raidFireAt=now;
}
void raidScoreHit(int points) {
  int oldScore=raidScore; raidScore+=points;
  if(raidScore>raidHigh) raidHigh=raidScore;
  if(raidScore/250>oldScore/250 && raidLives<5) raidLives++;
}
void raidDamage() {
  uint32_t now=millis(); if(raidFuture(raidShieldUntil,now)) return;
  if(raidLives>0) raidLives--;
  raidShieldUntil=now+1250; raidBurst(raidShipX,51);
  if(raidLives<=0) {
    raidDead=true;
    if(raidScore>raidHigh) raidHigh=raidScore;
    prefs.putInt("hr",raidHigh);
  }
}
void raidDraw() {
  d.clearDisplay(); d.setTextSize(1); d.setTextColor(WHITE);
  d.setCursor(0,0); d.printf("S%04d W%02d",raidScore,raidWave);
  d.setCursor(91,0); d.printf("H%d",(int)raidLives); d.drawFastHLine(0,9,128,WHITE);
  uint32_t now=millis();
  d.setCursor(63,0); d.print("E");
  d.drawRect(72,1,14,7,WHITE);
  int empFill=12;
  if(raidFuture(raidEmpReadyAt,now)) {
    uint32_t remain=raidEmpReadyAt-now;
    empFill=12-(int)((remain*12UL+7499UL)/7500UL);
  }
  if(empFill>0) d.fillRect(73,2,empFill,5,WHITE);
  static const uint8_t sx[18]={3,12,22,33,45,56,68,79,90,101,112,124,17,41,74,96,108,61};
  static const uint8_t sy[18]={15,25,34,18,29,39,14,23,35,17,30,41,44,49,45,52,13,54};
  for(int i=0;i<18;i++) {
    int y=11+((sy[i]+(millis()/(45+i*3))*(1+i%2))%43);
    if(((millis()/130+i*5)&3)!=0) d.drawPixel(sx[i],y,WHITE);
  }
  for(int i=0;i<5;i++) if(raidEnemies[i].active) {
    RaidEnemy& e=raidEnemies[i]; int x=e.x,y=e.y;
    if(e.type==0) {
      d.drawLine(x,y-4,x+4,y,WHITE); d.drawLine(x+4,y,x,y+3,WHITE);
      d.drawLine(x,y+3,x-4,y,WHITE); d.drawLine(x-4,y,x,y-4,WHITE);
      d.drawPixel(x-1,y-1,WHITE); d.drawPixel(x+1,y-1,WHITE);
    } else if(e.type==1) {
      d.drawRect(x-4,y-3,9,7,WHITE); d.drawFastHLine(x-7,y,3,WHITE);
      d.drawFastHLine(x+5,y,3,WHITE); d.drawPixel(x,y,WHITE);
    } else {
      d.drawLine(x-5,y-2,x,y+2,WHITE); d.drawLine(x,y+2,x+5,y-2,WHITE);
      d.drawLine(x+5,y-2,x,y-4,WHITE); d.drawLine(x,y-4,x-5,y-2,WHITE);
    }
    if(e.hp>1) d.drawPixel(x,y-6,WHITE);
  }
  if(raidBoss) {
    int x=raidBossX,y=18;
    d.drawRoundRect(x-17,y-5,35,12,3,WHITE);
    d.drawLine(x-15,y+4,x-10,y+8,WHITE); d.drawLine(x+15,y+4,x+10,y+8,WHITE);
    d.drawFastVLine(x-8,y-4,5,WHITE); d.drawFastVLine(x+8,y-4,5,WHITE); d.fillCircle(x,y,2,WHITE);
    d.drawRect(34,31,60,4,WHITE); int fill=(raidBossHp*58)/max(1,raidBossMax);
    if(fill>0) d.fillRect(35,32,fill,2,WHITE);
  }
  for(int i=0;i<5;i++) if(raidShots[i].active) d.drawFastVLine(raidShots[i].x,raidShots[i].y,4,WHITE);
  for(int i=0;i<7;i++) if(raidHostile[i].active) {
    int x=raidHostile[i].x,y=raidHostile[i].y;
    d.drawLine(x,y-2,x+2,y,WHITE); d.drawLine(x+2,y,x,y+2,WHITE);
    d.drawLine(x,y+2,x-2,y,WHITE); d.drawLine(x-2,y,x,y-2,WHITE);
    d.drawPixel(x,y,WHITE); d.drawPixel(x,y+3,WHITE);
    if(((millis()/80+i)&1)==0) d.drawPixel(x,y+4,WHITE);
  }
  for(int i=0;i<10;i++) if(raidFx[i].active) {
    d.drawPixel(raidFx[i].x,raidFx[i].y,WHITE);
    if(raidFx[i].life>4) d.drawPixel(raidFx[i].x-raidFx[i].vx,raidFx[i].y-raidFx[i].vy,WHITE);
  }
  bool visible=!raidFuture(raidShieldUntil,millis())||((millis()/75)&1);
  if(visible) {
    int x=raidShipX,y=52;
    d.drawLine(x,y-5,x-5,y+3,WHITE); d.drawLine(x-5,y+3,x,y+1,WHITE);
    d.drawLine(x,y+1,x+5,y+3,WHITE); d.drawLine(x+5,y+3,x,y-5,WHITE);
    d.drawPixel(x,y-2,WHITE);
    if((millis()/60)&1) d.drawFastVLine(x-1,56,3,WHITE);
    d.drawPixel(x-7,y+2,WHITE); d.drawPixel(x+7,y+2,WHITE);
  }
  if(raidFuture(raidEmpUntil,millis())) d.drawCircle(raidShipX,52,5+((millis()/35)%16),WHITE);
  if(raidDead) overScreen(raidScore,raidHigh); else d.display();
}
void raidLoop() {
  uint32_t now=millis();
  if(raidDead) { if(pressed(2)) { raidInit(); raidDraw(); } return; }
  if(pressed(2)&&!raidFuture(raidEmpReadyAt,now)) {
    memset(raidHostile,0,sizeof(raidHostile));
    for(int i=0;i<5;i++) if(raidEnemies[i].active) {
      raidBurst(raidEnemies[i].x,raidEnemies[i].y); raidEnemies[i].active=false; raidScoreHit(5);
    }
    if(raidBoss) {
      raidBossHp-=2;
      if(raidBossHp<=0) { raidBoss=false; raidSpawned=raidSpawnGoal; raidScoreHit(100); raidBurst(raidBossX,18); }
    }
    raidEmpUntil=now+300; raidEmpReadyAt=now+7500;
  }
  if(now-raidTickAt<32) return;
  raidTickAt=now;
  if(held(0)!=held(1)) {
    raidShipVelQ4+=(held(0)?-6:6);
    raidShipVelQ4=constrain(raidShipVelQ4,-36,36);
  } else {
    raidShipVelQ4=(raidShipVelQ4*3)/4;
    if(abs(raidShipVelQ4)<2) raidShipVelQ4=0;
  }
  raidShipPosQ4+=raidShipVelQ4;
  if(raidShipPosQ4<7*16) { raidShipPosQ4=7*16; raidShipVelQ4=0; }
  if(raidShipPosQ4>121*16) { raidShipPosQ4=121*16; raidShipVelQ4=0; }
  raidShipX=(raidShipPosQ4+8)>>4;
  if(now-raidFireAt>=190) raidFirePlayer(now);
  if(raidBoss) {
    raidBossX+=raidBossDir; if(raidBossX<=27||raidBossX>=101) raidBossDir=-raidBossDir;
    if((int32_t)(now-raidBossFireAt)>=0) {
      int8_t aim=raidShipX>raidBossX+5?1:raidShipX<raidBossX-5?-1:0;
      raidAddHostileBolt(raidBossX-7,25,-1,2);
      raidAddHostileBolt(raidBossX,25,aim,3);
      raidAddHostileBolt(raidBossX+7,25,1,2);
      int interval=650-(raidWave/5)*30-(int)S.diff*35;
      if(interval<420) interval=420;
      raidBossFireAt=now+(uint32_t)interval;
    }
  } else if(raidSpawned<raidSpawnGoal&&(int32_t)(now-raidSpawnAt)>=0) {
    for(int i=0;i<5;i++) if(!raidEnemies[i].active) {
      uint8_t type=rnd()%3; int speed=1+min(2,(raidWave-1)/2);
      if(S.diff==0&&speed>1) speed--;
      else if(S.diff==2&&raidWave>1) speed=min(4,speed+1);
      raidEnemies[i]={(int16_t)(8+rnd()%112),13,(int8_t)((rnd()&1)?speed:-speed),
        (uint8_t)(type==1?2:1),type,true,now+600+rnd()%800,now+120+rnd()%180};
      raidSpawned++; raidSpawnAt=now+max(300,760-raidWave*35-(int)S.diff*30); break;
    }
  }
  for(int i=0;i<5;i++) if(raidEnemies[i].active) {
    RaidEnemy& e=raidEnemies[i]; e.x+=e.vx;
    if(e.x<6||e.x>122) { e.vx=-e.vx; e.y+=2; }
    if(e.type==2 && (int32_t)(now-e.moveAt)>=0) { if(e.y<42) e.y++; e.moveAt=now+220; }
    else if((now/(280+i*20))&1) e.x+=e.vx>0?1:-1;
    if((int32_t)(now-e.fireAt)>=0) {
      if(e.type==2&&raidWave>=3) {
        raidAddHostileBolt(e.x-2,e.y+3,-1,2);
        raidAddHostileBolt(e.x+2,e.y+3,1,2);
      } else {
        int dx=raidShipX-e.x;
        int8_t aim=dx>12?1:dx<-12?-1:0;
        raidAddHostileBolt(e.x,e.y+3,aim,2);
      }
      e.fireAt=now+max(360,880-raidWave*42-(int)S.diff*55);
    }
    if(abs(e.x-raidShipX)<6&&e.y>45&&e.y<57) { e.active=false; raidDamage(); }
    if(e.y>58) e.active=false;
  }
  for(int i=0;i<5;i++) if(raidShots[i].active) {
    raidShots[i].y+=raidShots[i].vy; if(raidShots[i].y<11) raidShots[i].active=false;
    if(raidBoss&&abs(raidShots[i].x-raidBossX)<17&&raidShots[i].y<27&&raidShots[i].y>11) {
      raidShots[i].active=false; raidBossHp--; raidBurst(raidShots[i].x,raidShots[i].y);
      if(raidBossHp<=0) { raidBoss=false; raidSpawned=raidSpawnGoal; raidScoreHit(100); raidBurst(raidBossX,18); }
    }
    for(int j=0;j<5;j++) if(raidShots[i].active&&raidEnemies[j].active&&
        abs(raidShots[i].x-raidEnemies[j].x)<5&&abs(raidShots[i].y-raidEnemies[j].y)<5) {
      raidShots[i].active=false; if(raidEnemies[j].hp) raidEnemies[j].hp--;
      if(!raidEnemies[j].hp) {
        raidBurst(raidEnemies[j].x,raidEnemies[j].y); raidEnemies[j].active=false;
        raidScoreHit(10+raidEnemies[j].type*5);
      }
    }
  }
  for(int i=0;i<7;i++) if(raidHostile[i].active) {
    raidHostile[i].x+=raidHostile[i].vx;
    raidHostile[i].y+=raidHostile[i].vy;
    if(raidHostile[i].x<2||raidHostile[i].x>125||raidHostile[i].y>59) raidHostile[i].active=false;
    else if(abs(raidHostile[i].x-raidShipX)<5&&raidHostile[i].y>=48) {
      raidHostile[i].active=false; raidDamage();
    }
  }
  for(int i=0;i<10;i++) if(raidFx[i].active) {
    raidFx[i].x+=raidFx[i].vx; raidFx[i].y+=raidFx[i].vy;
    if(raidFx[i].life) raidFx[i].life--; else raidFx[i].active=false;
  }
  bool enemiesLeft=false; for(int i=0;i<5;i++) if(raidEnemies[i].active) enemiesLeft=true;
  if(!raidBoss&&raidSpawned>=raidSpawnGoal&&!enemiesLeft) {
    if(!raidWaveClearAt) raidWaveClearAt=now+650;
    else if(!raidFuture(raidWaveClearAt,now)) { raidWave++; raidBeginWave(now); }
  }
  raidDraw();
}
struct Pipe { float x; int gy; bool passed; };
Pipe fp[3];
float fy, fvy;
int fScore, fHigh = 0, fOff = 0;
bool fDead = false, fStarted = false;
uint32_t fLast = 0, fDeadAt = 0;
int fGap() { static const int g[3] = {30, 25, 21}; return g[S.diff]; }
int fRandGap() { return 8 + (int)(rnd() % (49 - fGap())); }
void flapInit() {
  fy = 28; fvy = 0; fScore = 0; fDead = false; fStarted = false; fOff = 0;
  for (int i = 0; i < 3; i++) { fp[i].x = 140 + i * 52; fp[i].gy = fRandGap(); fp[i].passed = false; }
  fLast = millis();
}
void flapDraw() {
  d.clearDisplay(); d.setTextColor(WHITE); d.setTextSize(1);
  int g = fGap();
  for (int i = 0; i < 3; i++) {
    int x = (int)fp[i].x, gy = fp[i].gy;
    d.fillRect(x + 1, 0, 10, gy - 3, WHITE); d.drawFastVLine(x + 3, 0, gy - 3, BLACK);
    d.fillRect(x, gy - 4, 12, 4, WHITE); d.drawPixel(x + 2, gy - 3, BLACK);
    d.fillRect(x + 1, gy + g + 3, 10, 61 - (gy + g + 3), WHITE); d.drawFastVLine(x + 3, gy + g + 3, 61 - (gy + g + 3), BLACK);
    d.fillRect(x, gy + g, 12, 4, WHITE); d.drawPixel(x + 2, gy + g + 1, BLACK);
  }
  d.drawFastHLine(0, 61, 128, WHITE);
  for (int x = 0; x < 128; x++) if (((x + fOff) & 7) < 3) d.drawPixel(x, 63, WHITE);
  int by = (int)fy;
  d.fillRoundRect(23, by - 1, 10, 8, 2, BLACK);
  d.fillRoundRect(24, by, 8, 6, 2, WHITE);
  d.drawPixel(29, by + 1, BLACK); d.drawPixel(32, by + 3, WHITE); d.drawPixel(33, by + 3, WHITE);
  if (fvy < 0) { d.drawPixel(25, by + 2, BLACK); d.drawPixel(26, by + 2, BLACK); } else { d.drawPixel(25, by + 4, BLACK); d.drawPixel(26, by + 4, BLACK); }
  d.fillRect(54, 0, 20, 16, BLACK);
  char b[8]; snprintf(b, sizeof(b), "%d", fScore);
  d.setTextSize(2); d.setCursor(64 - strlen(b) * 6, 1); d.print(b); d.setTextSize(1);
  if (!fStarted) { d.fillRect(30, 40, 68, 10, BLACK); ctext("TAP TO FLY", 42); }
  if (fDead) overScreen(fScore, fHigh); else d.display();
}
void flappyLoop() {
  bool tap = pressed(0) || pressed(1) || pressed(2);
  if (fDead) { if (pressed(2) && millis() - fDeadAt > 500) { flapInit(); flapDraw(); } return; }
  if (tap) { fStarted = true; fvy = -2.5f; }
  if (millis() - fLast < 30) return;
  fLast = millis();
  if (!fStarted) { fy = 28 + sinf(millis() * 0.008f) * 3; flapDraw(); return; }
  fvy += 0.26f; if (fvy > 3.5f) fvy = 3.5f;
  fy += fvy;
  if (fy < 0) { fy = 0; fvy = 0; }
  float spd = 1.4f + 0.3f * S.diff + min(fScore, 25) * 0.02f;
  fOff = (fOff + (int)(spd + 0.5f)) & 7;
  int g = fGap();
  for (int i = 0; i < 3; i++) {
    fp[i].x -= spd;
    if (!fp[i].passed && fp[i].x + 12 < 24) { fp[i].passed = true; fScore++; if (fScore > fHigh) fHigh = fScore; }
    if (fp[i].x < -14) { fp[i].x += 156; fp[i].gy = fRandGap(); fp[i].passed = false; }
    if (fp[i].x < 32 && fp[i].x + 12 > 24) { if (fy < fp[i].gy || fy + 6 > fp[i].gy + g) fDead = true; }
  }
  if (fy + 6 >= 61) fDead = true;
  if (fDead) { fDeadAt = millis(); saveHigh("hf", fHigh); }
  flapDraw();
}

// ---------- PING PONG ----------
#define PH 12
float pbx, pby, pbvx, pbvy, ply, aiy, aiBias;
int pLives, pScore, pHigh = 0;
bool pDead = false;
uint32_t pLast = 0, pServeAt = 0;
void pongServe() {
  pbx = 64; pby = 36;
  float sp = 1.7f + 0.2f * S.diff;
  pbvx = sp; pbvy = ((int)(rnd() % 100) - 50) / 50.0f * 1.2f;
  pServeAt = millis() + 700; aiBias = 0;
}
void pongInit() { pScore = 0; pLives = 3; pDead = false; ply = 28; aiy = 28; pongServe(); pLast = millis(); }
void pongDraw() {
  d.clearDisplay(); d.setTextSize(1); d.setTextColor(WHITE);
  d.setCursor(0, 0); d.printf("SC:%d", pScore);
  for (int i = 0; i < pLives; i++) d.fillCircle(106 + i * 8, 4, 2, WHITE);
  d.drawFastHLine(0, 9, 128, WHITE);
  for (int y = 11; y < 64; y += 4) d.drawPixel(64, y, WHITE);
  d.fillRect(4, (int)ply, 3, PH, WHITE);
  d.fillRect(121, (int)aiy, 3, PH, WHITE);
  d.fillRect((int)pbx - 1, (int)pby - 1, 3, 3, WHITE);
  if (pDead) overScreen(pScore, pHigh); else d.display();
}
void pongLoop() {
  if (pDead) { if (pressed(2)) { pongInit(); pongDraw(); } return; }
  if (millis() - pLast < 25) return;
  pLast = millis();
  if (held(0)) ply -= 2.8f;
  if (held(1)) ply += 2.8f;
  ply = constrain(ply, 10, 64 - PH);
  static const float aiSp[3] = {1.3f, 1.8f, 2.4f};
  float tgt = (pbvx > 0 && pbx > 40) ? pby - PH / 2 + aiBias : 37 - PH / 2;
  float df = tgt - aiy, mx = aiSp[S.diff];
  if (df > mx) df = mx; else if (df < -mx) df = -mx;
  aiy = constrain(aiy + df, 10, 64 - PH);
  if (millis() > pServeAt) {
    pbx += pbvx; pby += pbvy;
    if (pby < 11) { pby = 11; pbvy = -pbvy; }
    if (pby > 62) { pby = 62; pbvy = -pbvy; }
    if (pbvx < 0 && pbx <= 8 && pbx >= 3 && pby + 1 >= ply && pby - 1 <= ply + PH) {
      pbx = 8; pbvx = min(-pbvx * 1.06f, 4.2f);
      pbvy += ((pby - (ply + PH / 2)) / (PH / 2)) * 1.5f;
      pbvy = constrain(pbvy, -3.0f, 3.0f);
      aiBias = ((int)(rnd() % 100) - 50) / 50.0f * (3 - S.diff) * 3.0f;
    }
    if (pbvx > 0 && pbx >= 119 && pbx <= 124 && pby + 1 >= aiy && pby - 1 <= aiy + PH) {
      pbx = 119; pbvx = -pbvx * 1.04f;
      pbvy += ((pby - (aiy + PH / 2)) / (PH / 2)) * 1.5f;
      pbvy = constrain(pbvy, -3.0f, 3.0f);
    }
    if (pbx < 0) {
      pLives--;
      if (pLives <= 0) { pDead = true; if (pScore > pHigh) pHigh = pScore; saveHigh("hp", pHigh); }
      else pongServe();
    } else if (pbx > 127) {
      pScore++; if (pScore > pHigh) pHigh = pScore; pongServe();
    }
  }
  pongDraw();
}

// ---------- BREAKOUT ----------
#define BPW 22
bool br[4][8];
float bx, by, bvx, bvy;
int pX, bLives, bScore, bLevel, bLeft, bHigh = 0;
bool bLaunched, bDead, bLaunchReq = false;
uint32_t bLast;

void brkResetBall() {
  bLaunched = false; bx = pX + BPW / 2; by = 56;
  bvx = 1.0; bvy = -(1.4 + 0.25 * S.diff + 0.2 * (bLevel - 1));
}
void brkBricks() {
  for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++) br[r][c] = true;
  bLeft = 32;
}
void brkInit() {
  bScore = 0; bLives = 3; bLevel = 1; bDead = false; pX = 53; bLaunchReq = false;
  brkBricks(); brkResetBall(); bLast = millis();
}
void brkDraw() {
  d.clearDisplay(); d.setTextSize(1); d.setTextColor(WHITE);
  d.setCursor(0, 0); d.printf("SC:%d", bScore);
  d.setCursor(50, 0); d.printf("LV:%d", bLevel);
  d.setCursor(92, 0); d.printf("HP:%d", bLives);
  for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++)
    if (br[r][c]) d.fillRect(c * 16 + 1, 12 + r * 6, 14, 4, WHITE);
  d.fillRect(pX, 61, BPW, 3, WHITE);
  d.fillRect((int)bx, (int)by, 2, 2, WHITE);
  if (!bLaunched && !bDead) { d.setCursor(30, 40); d.print("OK = LAUNCH"); }
  if (bDead) overScreen(bScore, bHigh); else d.display();
}
void brkLoop() {
  if (pressed(2)) bLaunchReq = true;
  if (bDead) { if (bLaunchReq) { brkInit(); brkDraw(); } return; }
  if (millis() - bLast < 25) return;
  bLast = millis();
  if (held(0)) pX -= 3;
  if (held(1)) pX += 3;
  pX = constrain(pX, 0, 128 - BPW);
  if (!bLaunched) {
    bx = pX + BPW / 2; by = 56;
    if (bLaunchReq) bLaunched = true;
    bLaunchReq = false;
    brkDraw(); return;
  }
  bLaunchReq = false;
  bx += bvx; by += bvy;
  if (bx < 0) { bx = 0; bvx = -bvx; }
  if (bx > 126) { bx = 126; bvx = -bvx; }
  if (by < 10) { by = 10; bvy = -bvy; }
  if (bvy > 0 && by >= 58 && by <= 61 && bx >= pX - 2 && bx <= pX + BPW + 2) {
    bvy = -fabs(bvy);
    bvx = ((bx - (pX + BPW / 2.0)) / (BPW / 2.0)) * 2.0;
  }
  if (by >= 12 && by < 36) {
    int r = (int)((by - 12) / 6), c = (int)(bx / 16);
    if (r >= 0 && r < 4 && c >= 0 && c < 8 && br[r][c]) {
      br[r][c] = false; bvy = -bvy; bScore += 10; bLeft--;
      if (bScore > bHigh) bHigh = bScore;
      if (bLeft == 0) { bLevel++; brkBricks(); brkResetBall(); }
    }
  }
  if (by > 64) {
    bLives--;
    if (bLives <= 0) { bDead = true; saveHigh("hb", bHigh); } else brkResetBall();
  }
  brkDraw();
}

// ---------- меню игр ----------
const char* const GAME_L[] = {"NEON RAID", "FLAPPY BIRD", "PONG", "BREAKOUT", "DIFFICULTY"};
#define GAME_N 5
char gBuf[GAME_N][12];
const char* gVal[GAME_N];
int gameSel = 0;
void gamesMenuLoop() {
  gameSel = nav(gameSel, GAME_N);
  if (needDraw) {
    snprintf(gBuf[0], 12, "%d", raidHigh); snprintf(gBuf[1], 12, "%d", fHigh);
    snprintf(gBuf[2], 12, "%d", pHigh); snprintf(gBuf[3], 12, "%d", bHigh);
    snprintf(gBuf[4], 12, "%s", T_DIFF[S.diff]);
    for (int i = 0; i < GAME_N; i++) gVal[i] = gBuf[i];
    drawList("GAMES", GAME_L, gVal, GAME_N, gameSel);
    needDraw = false;
  }
  if (clicked()) {
    switch (gameSel) {
      case 0: app = A_RAID; raidInit(); raidDraw(); break;
      case 1: app = A_FLAPPY; flapInit(); flapDraw(); break;
      case 2: app = A_PONG; pongInit(); pongDraw(); break;
      case 3: app = A_BREAK; brkInit(); brkDraw(); break;
      case 4: S.diff = (S.diff + 1) % 3; saveSettings(); needDraw = true; break;
    }
  }
}
// ================= CAM: видео с ESP32-CAM на OLED + съёмка =================
// Видео идёт ПОТОКОМ: одно соединение с http://<cam>:82/oledstream, камера сама шлёт
// кадры (0xA5, fps камеры, мс обработки + 1024 байта в формате страниц SSD1306), как только готов следующий.
// Кадр копируется прямо в буфер экрана и выгружается по I2C на повышенной скорости.
// Если за время рисования накопилось несколько кадров — берётся самый свежий.
//
// Кнопки: A = стиль (ATKIN / FLOYD / BAYER / EDGE / THRESH), B = вид (FILL / WIDE / FIT),
//         OK = сделать фото (максимальное качество, смотреть в веб-пульте), удержание OK = назад.
// Первые 8 секунд (и 3 секунды после нажатия A/B) внизу слева показана диагностика: D = кадров/с на экране,
// C = кадров/с, которые снимает камера, P = мс обработки кадра на камере.
// Пока дисплей активен, видео в браузере на паузе (приоритет у дисплея).
const char* CAM_HOST     = "cyberdeck-cam";   // mDNS-имя камеры (http://cyberdeck-cam.local)
const char* CAM_IP_FIXED = "";                // если mDNS не находит: "192.168.1.50"
const uint16_t CAM_PORT  = 82;
const uint32_t CAM_I2C_HZ = 400000;           // как в остальной ОС (надёжно). Если картинка стабильна — можно 800000 или 1000000 (вывод быстрее)

WiFiClient camCli;
IPAddress camIP(0, 0, 0, 0);
uint8_t camBuf[1024];
uint8_t camOledAddr = 0x3C;
bool camActive = false, camHave = false, camStreaming = false, camBusy = false, camBusyShown = false;
uint8_t camStyle = 0, camView = 0, camFails = 0;
bool camViaPhone = false;                     // видео и запросы идут через приложение на телефоне (порты 8780 -> камера:80, 8782 -> камера:82)
const char* camWhy = "";                      // почему не открылся поток (показывается на экране NO SIGNAL)
uint32_t camOpenAt = 0;                       // когда поток открылся
uint8_t aiMode = 0;                          // режим приложения AI: 0 видео, 1 ждём ответ, 2 просмотр (объявлен здесь для camLeave)
uint32_t camNext = 0, camHudUntil = 0, camLastDraw = 0, camMsgUntil = 0, camLastData = 0, camFpsT = 0, camDiagUntil = 0;
int camFpsCnt = 0, camFps = 0;
uint8_t camCamFps = 0, camProcMs = 0;          // присылает камера вместе с каждым кадром
char camHud[16] = "", camM1[18] = "", camM2[22] = "", camM3[22] = "";
const char* const CAM_STYLE[5] = {"ATKIN", "FLOYD", "BAYER", "EDGE", "THRESH"};
const char* const CAM_VIEW[3]  = {"FILL", "WIDE", "FIT"};

// кнопки по прерываниям: короткие нажатия не теряются, пока идёт обмен с камерой
volatile bool camTapA = false, camTapB = false, camTapOK = false;
volatile uint32_t camLastA = 0, camLastB = 0, camDownOK = 0;
void IRAM_ATTR camIsrA() { uint32_t t = millis(); if (t - camLastA > 40) { camLastA = t; camTapA = true; } }
void IRAM_ATTR camIsrB() { uint32_t t = millis(); if (t - camLastB > 40) { camLastB = t; camTapB = true; } }
void IRAM_ATTR camIsrOK() {
  uint32_t t = millis();
  if (!digitalRead(BTN_OK)) camDownOK = t;
  else if (t - camDownOK > 25 && t - camDownOK < 600) camTapOK = true;   // короткий клик = фото; долгое = «назад»
}

bool camIpZero() { return camIP[0] == 0 && camIP[1] == 0 && camIP[2] == 0 && camIP[3] == 0; }

// Адрес камеры у приложения Cyberdeck Bridge на телефоне (камера сама сообщает ему адрес): работает там, где mDNS молчит.
// Приложение не запущено — соединение сразу отклоняется, это быстро.
IPAddress phoneCamIp() {
  IPAddress none(0, 0, 0, 0);
  if (WiFi.status() != WL_CONNECTED) return none;
  IPAddress gw = WiFi.gatewayIP();
  if (gw[0] == 0) return none;
  WiFiClient pc;
  if (!pc.connect(gw, 8765, 300)) return none;
  pc.print("GET /cam HTTP/1.1\r\nHost: bridge\r\nConnection: close\r\n\r\n");
  String resp; uint32_t t0 = millis();
  while (millis() - t0 < 400 && (pc.connected() || pc.available())) {
    while (pc.available() && resp.length() < 300) resp += (char)pc.read();
    delay(2);
  }
  pc.stop();
  int p = resp.indexOf("\r\n\r\n");
  if (p < 0 || resp.indexOf(" 200 ") < 0) return none;
  String body = resp.substring(p + 4); body.trim();
  IPAddress ip;
  if (ip.fromString(body)) return ip;
  return none;
}

bool camResolve() {
  if (!camIpZero()) return true;
  if (WiFi.status() != WL_CONNECTED) return false;
  if (strlen(CAM_IP_FIXED)) { camIP.fromString(CAM_IP_FIXED); return !camIpZero(); }
  IPAddress ip = phoneCamIp();
  if (ip[0] == 0 && mdnsOk) ip = MDNS.queryHost(CAM_HOST, 1200);
  if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) return false;
  camIP = ip;
  return true;
}

// После нескольких неудач уточнить адрес камеры (мог смениться), но прежний не выбрасывать: на точке доступа телефона
// поиск по имени ненадёжен, и «забытый» адрес превращал короткий сбой в долгое «NO SIGNAL».
void camRefreshIp() {
  if (strlen(CAM_IP_FIXED) || WiFi.status() != WL_CONNECTED) return;
  IPAddress ip = phoneCamIp();
  if (ip[0] == 0 && mdnsOk) ip = MDNS.queryHost(CAM_HOST, 800);
  if (ip[0] != 0) camIP = ip;
}

int camReadLine(WiFiClient& c, char* b, int n, uint32_t to) {      // -1 = таймаут/обрыв, иначе длина строки
  int i = 0; uint32_t t0 = millis();
  while (millis() - t0 < to) {
    if (!c.available()) { if (!c.connected()) break; delay(1); continue; }
    char ch = c.read();
    if (ch == '\n') { b[i] = 0; return i; }
    if (ch != '\r' && i < n - 1) b[i++] = ch;
  }
  b[i] = 0; return -1;
}

bool camReadExact(WiFiClient& c, uint8_t* out, int n, uint32_t to) {
  int got = 0; uint32_t t0 = millis();
  while (got < n && millis() - t0 < to) {
    int r = c.read(out + got, n - got);
    if (r > 0) got += r; else { if (!c.connected()) break; delay(1); }
  }
  return got == n;
}

void camStop() { camCli.stop(); camStreaming = false; camBusy = false; camBusyShown = false; }

// Соединение с камерой. Сначала способ, который работал в прошлый раз; не вышло — второй способ.
// Через телефон: многие точки доступа запрещают клиентам общаться друг с другом, но телефон достаёт до обоих.
bool camConnect(WiFiClient& c, uint16_t port, uint32_t to) {
  IPAddress gw = WiFi.gatewayIP();
  bool direct = !camViaPhone;
  for (int pass = 0; pass < 2; pass++) {
    c.stop();
    if (direct) { if (c.connect(camIP, port, to)) { camViaPhone = false; return true; } }
    else if (gw[0] != 0) { if (c.connect(gw, 8700 + port, to)) { camViaPhone = true; return true; } }
    direct = !direct;
  }
  c.stop();
  return false;
}

// --- обычный запрос-ответ (съёмка, запросы к панели) ---
bool camSend(WiFiClient& c, uint16_t port, const char* path, bool keep) {
  if (!c.connected()) {
    c.stop();
    if (!camConnect(c, port, 700)) return false;
    c.setNoDelay(true);
  }
  c.printf("GET %s HTTP/1.1\r\nHost: %s\r\nConnection: %s\r\n\r\n", path, CAM_HOST, keep ? "keep-alive" : "close");
  return true;
}
// длина тела, -1 = ошибка, -2 = камера занята, -3 = ответа нет за firstTo мс
int camRecv(WiFiClient& c, uint8_t* out, int cap, uint32_t firstTo) {
  char ln[80];
  int n = camReadLine(c, ln, sizeof(ln), firstTo);
  if (n < 0) { c.stop(); return -3; }
  if (n >= 12 && atoi(ln + 9) == 503) { c.stop(); return -2; }
  if (n < 12 || atoi(ln + 9) != 200) { c.stop(); return -1; }
  int clen = -1;
  while (true) {
    n = camReadLine(c, ln, sizeof(ln), 1000);
    if (n < 0) { c.stop(); return -1; }
    if (n == 0) break;
    if (!strncasecmp(ln, "Content-Length:", 15)) clen = atoi(ln + 15);
  }
  if (clen < 0 || clen > cap) { c.stop(); return -1; }
  if (!camReadExact(c, out, clen, 1500)) { c.stop(); return -1; }
  return clen;
}
int camHttp(const char* path, uint8_t* out, int cap, uint32_t firstTo = 1200, int tries = 2) {
  for (int a = 0; a < tries; a++) {
    if (!camSend(camCli, CAM_PORT, path, true)) return -1;
    int n = camRecv(camCli, out, cap, firstTo);
    if (n == -3) continue;
    return n;
  }
  return -1;
}
// короткий запрос к панели камеры (порт 80) на отдельном соединении; тело в out (с нулём в конце), длина или код ошибки
int aiHttp(const char* path, char* out, int cap, uint32_t firstTo) {
  WiFiClient c;
  if (!camSend(c, 80, path, false)) return -1;
  int n = camRecv(c, (uint8_t*)out, cap - 1, firstTo);
  c.stop();
  if (n >= 0) out[n] = 0;
  return n;
}

// --- видеопоток ---
bool camStreamOpen() {
  if (!camResolve()) return false;
  camCli.stop();
  if (!camConnect(camCli, CAM_PORT, 1000)) { camWhy = "TCP"; return false; }
  camCli.setNoDelay(true);
  camCli.printf("GET /oledstream?d=%d&v=%d&inv=0&rot=%d HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
                camStyle, camView, S.rot ? 1 : 0, CAM_HOST);
  char ln[80];
  int n = camReadLine(camCli, ln, sizeof(ln), 3500);       // камера отвечает, когда освободится предыдущий поток (до 3 с)
  if (n < 12 || atoi(ln + 9) != 200) { camWhy = (n < 0) ? "WAIT" : "HTTP"; camCli.stop(); return false; }
  while ((n = camReadLine(camCli, ln, sizeof(ln), 1000)) > 0) {}
  if (n < 0) { camCli.stop(); return false; }
  camStreaming = true; camLastData = millis(); camOpenAt = millis(); camWhy = "";
  return true;
}

// 1 = получен новый кадр (в camBuf самый свежий), 0 = ничего нового, -1 = обрыв/рассинхрон
int camPoll() {
  int got = 0;
  while (camCli.available() > 0) {
    int c = camCli.peek();
    if (c == 0xB0 || c == 0xB1) { camCli.read(); camBusy = (c == 0xB0); camLastData = millis(); continue; }
    if (c != 0xA5) return -1;
    if (camCli.available() < 1027) break;          // кадр ещё не пришёл целиком (маркер + 2 байта диагностики + 1024)
    camCli.read();
    uint8_t meta[2];
    if (!camReadExact(camCli, meta, 2, 300)) return -1;
    camCamFps = meta[0]; camProcMs = meta[1];
    if (!camReadExact(camCli, camBuf, 1024, 300)) return -1;
    camBusy = false; camLastData = millis(); got = 1;
  }
  if (!got && !camCli.connected() && camCli.available() == 0) return -1;
  return got;
}

void camHudSet(const char* t) { snprintf(camHud, sizeof(camHud), "%s", t); camHudUntil = millis() + 1500; needDraw = true; }
void camMsgSet(const char* a, const char* b, const char* c, uint32_t ms) {
  snprintf(camM1, sizeof(camM1), "%s", a); snprintf(camM2, sizeof(camM2), "%s", b); snprintf(camM3, sizeof(camM3), "%s", c);
  camMsgUntil = millis() + ms;
}

// быстрая выгрузка буфера на SSD1306 на повышенной скорости I2C
void camPush() {
  if (!CAM_I2C_HZ) { d.display(); return; }
  Wire.setClock(CAM_I2C_HZ);
  static const uint8_t cmd[] = {0x00, 0x21, 0x00, 0x7F, 0x22, 0x00, 0x07};   // столбцы 0..127, страницы 0..7
  Wire.beginTransmission(camOledAddr); Wire.write(cmd, sizeof(cmd)); Wire.endTransmission();
  const uint8_t* b = d.getBuffer();
  for (int i = 0; i < 1024; i += 64) {
    Wire.beginTransmission(camOledAddr); Wire.write(0x40); Wire.write(b + i, 64); Wire.endTransmission();
  }
  Wire.setClock(400000);
}

void camBox(int x, int y, const char* t) {
  int w = strlen(t) * 6 + 4;
  d.fillRect(x, y, w, 10, BLACK); d.drawRect(x, y, w, 10, WHITE);
  d.setCursor(x + 2, y + 1); d.print(t);
}

void camRender() {
  if (camHave) memcpy(d.getBuffer(), camBuf, 1024); else d.clearDisplay();   // кадр уже в формате экрана
  d.setTextColor(WHITE); d.setTextSize(1);
  if (camBusy) camBox(0, 0, "BUSY");
  else if (millis() < camHudUntil) camBox(0, 0, camHud);
  if (millis() < camDiagUntil) { char f[24]; snprintf(f, sizeof(f), "D%d C%d P%d", camFps, camCamFps, camProcMs); camBox(0, 54, f); }
  if (millis() < camMsgUntil) {                 // окно с сообщением по центру (съёмка / результат)
    d.fillRoundRect(8, 14, 112, 38, 4, BLACK); d.drawRoundRect(8, 14, 112, 38, 4, WHITE);
    ctext(camM1, 18); ctext(camM2, 29); ctext(camM3, 40);
  }
  camPush();
}

void camMessage(const char* l1, const char* l2) {
  d.clearDisplay(); drawBar("CAM");
  drawSpinner(64, 26, 8);
  ctext(l1, 40); ctext(l2, 52);
  d.display();
}

// Экран «нет сигнала» с диагностикой: адрес камеры и причина (TCP = порт 82 не принимает соединение,
// WAIT = соединение есть, но камера не отвечает, HTTP = камера ответила ошибкой).
void camNoSignal(const char* l1) {
  char l2[26]; snprintf(l2, sizeof(l2), "%s %s%s", camIP.toString().c_str(), camWhy, camViaPhone ? " P" : "");
  camMessage(l1, l2);
}

void camEnter() {
  camHave = false; camFails = 0; camNext = 0; camHudUntil = 0; camMsgUntil = 0; camStreaming = false; camBusy = false;
  camFpsCnt = 0; camFps = 0; camFpsT = millis(); camDiagUntil = millis() + 8000; camCamFps = 0; camProcMs = 0;
  camTapA = camTapB = camTapOK = false;
  Wire.beginTransmission(0x3C); camOledAddr = (Wire.endTransmission() == 0) ? 0x3C : 0x3D;
  attachInterrupt(BTN_A, camIsrA, FALLING);
  attachInterrupt(BTN_B, camIsrB, FALLING);
  attachInterrupt(BTN_OK, camIsrOK, CHANGE);
  if (wifiOn) { WiFi.setSleep(false); WiFi.setTxPower(WIFI_POWER_19_5dBm); }   // без modem-sleep и на полной мощности: меньше потерь и задержек
  if (cpuNow != 160) { setCpuFrequencyMhz(160); cpuNow = 160; }   // на 80 МГц WiFi и вывод медленнее
  camActive = true; needDraw = true;
}

void camLeave() {
  detachInterrupt(BTN_A); detachInterrupt(BTN_B); detachInterrupt(BTN_OK);
  camStop(); aiMode = 0;
  if (wifiOn) { WiFi.setSleep(true); WiFi.setTxPower(PWR_LV[S.pwr]); }   // вернуть настройки ОС
  int want = S.cpu ? 160 : 80;
  if (cpuNow != want) { setCpuFrequencyMhz(want); cpuNow = want; }
  camActive = false;
  syncBtns();
}

// Фото на максимуме. Снимок остаётся в памяти камеры; веб-пульт сам его подхватит.
// Сообщить приложению Cyberdeck Bridge (телефон = точка доступа = шлюз) о новом фото: камера уже держит его
// в памяти, телефон скачает сам. Дольше 0.4 с не ждём; приложение не запущено — молча пропускаем.
// Телефон при этом ничего не опрашивает и не сканирует сеть: пока фото не снято, он молчит.
bool phoneNotify(unsigned id, unsigned sz) {
  phoneOk = false;
  if (WiFi.status() != WL_CONNECTED) return false;
  IPAddress gw = WiFi.gatewayIP();
  if (gw[0] == 0) return false;
  WiFiClient pc;
  if (!pc.connect(gw, 8765, 400)) return false;
  pc.setNoDelay(true);
  pc.print(String("GET /photo?id=") + id + "&sz=" + sz + "&cam=" + camIP.toString() + "&pin=" + WEB_PIN +
           "&ai=" + (app == A_AI ? 1 : 0) + "&p=" + (int)aiPreset + " HTTP/1.1\r\nHost: bridge\r\nConnection: close\r\n\r\n");
  uint32_t t0 = millis();
  while (!pc.available() && pc.connected() && millis() - t0 < 400) delay(5);
  phoneOk = pc.available() > 0;
  pc.stop();
  return phoneOk;
}

bool camShoot() {
  camStop();                                    // закрыть видеопоток, камере нужен весь процессор
  if (WiFi.status() != WL_CONNECTED || !camResolve()) { camMsgSet("NO CAM", "", "", 1500); camRender(); return false; }
  camMsgSet("SHOOTING...", "hold still", "", 40000); camRender();
  uint8_t t[200];
  int n = camHttp("/shoot", t, sizeof(t) - 1, 35000, 1);
  camMsgUntil = 0;
  if (n > 0) {
    t[n] = 0; const char* js = (const char*)t;
    if (strstr(js, "\"ok\":1")) {
      const char* ps = strstr(js, "\"size\":"); const char* pw = strstr(js, "\"w\":"); const char* ph = strstr(js, "\"h\":");
      char l2[22];
      snprintf(l2, sizeof(l2), "%dKB %dx%d", ps ? atoi(ps + 7) / 1024 : 0, pw ? atoi(pw + 4) : 0, ph ? atoi(ph + 4) : 0);
      const char* pid = strstr(js, "\"id\":");
      phoneNotify(pid ? (unsigned)atoi(pid + 5) : 0, ps ? (unsigned)atoi(ps + 7) : 0);
      camMsgSet("PHOTO READY", l2, camIP.toString().c_str(), 5000);   // третья строка: адрес для браузера
      camRender(); camCli.stop(); return true;
    }
  }
  camCli.stop();
  camMsgSet("PHOTO FAILED", "try again", "", 2500);
  camRender();
  return false;
}

// Видео: подключение, приём, отрисовка (общее для приложений CAM и AI)
void camStreamStep() {
  if (WiFi.status() != WL_CONNECTED) {
    camStop();
    if (millis() - camLastDraw > 120) { camLastDraw = millis(); camMessage(wifiOn ? "WAITING WIFI" : "WIFI IS OFF", ""); }
    return;
  }
  if (!camStreaming) {
    if (millis() < camNext) {
      if (!camHave && millis() - camLastDraw > 120) { camLastDraw = millis(); camNoSignal("NO SIGNAL"); }
      return;
    }
    if (camIpZero()) {
      camMessage("LOOKING FOR CAM", "cyberdeck-cam");
      if (!camResolve()) { camNext = millis() + 1000; return; }
    }
    if (!camStreamOpen()) {
      if (++camFails >= 3) { camFails = 0; camHave = false; camRefreshIp(); camNoSignal("NO SIGNAL"); }
      camNext = millis() + 400;
      return;
    }
    camFails = 0;
  }

  int r = camPoll();
  if (r < 0 || (r == 0 && millis() - camLastData > 4000)) {   // обрыв или тишина: переподключиться (4 с: короткие паузы Wi-Fi не считаем обрывом)
    camStop(); camNext = millis() + 200; if (++camFails >= 5) { camFails = 0; camRefreshIp(); }
    return;
  }
  if (r == 1) { camHave = true; camFpsCnt++; camRender(); needDraw = false; }
  else if (camBusy != camBusyShown) { camBusyShown = camBusy; camRender(); }   // камера снимает фото
  else if (aiMode == 0 && !camHave && !camBusy && millis() - camOpenAt > 3000 && millis() - camLastDraw > 500) {
    camLastDraw = millis(); camMessage("NO FRAMES", "camera is silent");   // поток открыт, но кадров нет
  }
  if (millis() - camFpsT >= 1000) { camFps = camFpsCnt; camFpsCnt = 0; camFpsT = millis(); }
}

void camLoop() {
  bool a = camTapA, b = camTapB, ok = camTapOK;
  camTapA = camTapB = camTapOK = false;

  char h[16];
  if (a) { camStyle = (camStyle + 1) % 5; camStop(); snprintf(h, sizeof(h), "%s", CAM_STYLE[camStyle]); camHudSet(h); camDiagUntil = millis() + 3000; }
  if (b) { camView = (camView + 1) % 3;  camStop(); snprintf(h, sizeof(h), "%s", CAM_VIEW[camView]);   camHudSet(h); camDiagUntil = millis() + 3000; }
  if (ok && WiFi.status() == WL_CONNECTED) {
    phoneOk = false;
    camShoot();
    camTapA = camTapB = camTapOK = false;    // нажатия во время съёмки не накапливаем
    camNext = millis() + (phoneOk ? 7000UL : 300UL);   // телефон качает фото: видео не мешаем (возобновится по сигналу телефона, максимум через 7 с)
    return;
  }
  camStreamStep();
}

// ================= AI: снимок -> Gemini -> ответ на экран =================
// Приложение «AI»: живое видео для наведения. A = что спрашивать (DESCRIBE / READ TEXT / DOC INFO /
// TRANSLATE / SOLVE / IDENTIFY / CUSTOM), B = вид кадра, OK = СНЯТЬ И СПРОСИТЬ. Камера сама делает снимок,
// отправляет его ИИ и держит ответ; здесь он приходит на экран (кириллица, формулы, прокрутка кнопками
// A/B) и сохраняется в NOTES. OK на ответе = вернуться к видео, удержание OK = выход.
// Ключ Gemini вводится один раз на веб-странице камеры.
const char* const AI_PRESET[7] = {"DESCRIBE", "READ TEXT", "DOC INFO", "TRANSLATE", "SOLVE", "IDENTIFY", "CUSTOM"};
uint8_t aiPreset = 4;                       // по умолчанию SOLVE: решить задачу с фото
uint32_t aiJob = 0, aiT0 = 0, aiPollNext = 0;
uint8_t aiPollFails = 0;
int aiRemoteS = 1;                           // 1 съёмка, 2 ИИ думает (по данным камеры)
int aiStageG = 1;                            // подстадия по данным камеры: 1 съёмка, 2 соединение, 3 загрузка фото, 4 ожидание модели

void saveAiNote(const String& title, const String& body) {
  if (!fsOk || nmN >= MAXN || fsFree() < (size_t)body.length() + 4096) return;
  uint16_t id = nextNoteId++;
  File f = LittleFS.open(notePath(id), "w");
  if (!f) return;
  f.print(title); f.print('\n'); f.print(body); f.close();
  updateNoteMeta(id); notesDirty = true;
}

void aiEnter() { aiMode = 0; camEnter(); }

void aiShowError(const char* a, const char* b) { camMsgSet("AI ERROR", a, b, 4500); aiMode = 0; camNext = 0; camRender(); }

void aiFetchAnswer() {
  char* buf = (char*)malloc(6400);
  if (!buf) { aiShowError("NO MEMORY", ""); return; }
  int n = aiHttp("/aitext", buf, 6400, 4000);
  if (n <= 0) { free(buf); aiShowError("FETCH FAILED", "try again"); return; }
  String body(buf); free(buf);
  char title[40]; struct tm ti;
  if (getTm(ti)) snprintf(title, sizeof(title), "AI %s %02d.%02d %02d:%02d", AI_PRESET[aiPreset], ti.tm_mday, ti.tm_mon + 1, ti.tm_hour, ti.tm_min);
  else snprintf(title, sizeof(title), "AI %s", AI_PRESET[aiPreset]);
  vTitle = String(title);
  vBody = conv(formatTablesForDisplay(body), 0);       // тот же разбор формул/таблиц, что у заметок
  wrapBody(); vScroll = 0;
  saveAiNote(vTitle, body);
  camStop();                                           // канал и процессор — просмотру ответа
  aiMode = 2; needDraw = true;
}

// OK в приложении AI: камера снимает фото на максимуме (/shoot) и держит его в памяти. Дальше всё делает
// приложение Cyberdeck Bridge на телефоне: берёт именно это фото, спрашивает Gemini и присылает ответ
// на этот дисплей (POST /api/ai). Ключи API больше не нужны.
void aiAsk() {
  if (!camShoot()) return;                              // камера/сеть недоступны: причина уже показана на экране
  aiMode = 1; aiT0 = millis(); aiStageG = 0; aiRemoteS = 1; camNext = 0;
}

void aiPollStep() {}                                    // опрос камеры не нужен: ответ приходит от телефона сам (handleAiIn)

// ---- приём от приложения Cyberdeck Bridge ----
//   POST /api/ai?pin=..&p=N      тело (text/plain, UTF-8) = ответ ИИ; p = номер режима (для заголовка заметки)
//   GET  /api/ai?pin=..&stage=N  этап работы телефона: 5 получил фото, 6 спрашивает Gemini, 7 Gemini думает
//   GET  /api/ai?pin=..&err=TXT  короткая ошибка на телефоне
//   GET  /api/aiinfo?pin=..      {"ok":true,"app":N,"p":режим,"wait":0/1}
void handleAiIn() {
  if (!checkPin()) return;
  if (server.hasArg("stage")) {
    int st = server.arg("stage").toInt();
    if (st >= 5 && st <= 7) aiStageG = st;
    if (st == 5 && !camStreaming) camNext = 0;        // телефон скачал фото — камера свободна, видео можно возобновить
  }
  if (server.hasArg("err")) {
    aiInErr = u8sub(server.arg("err"), 0, 17);
    aiInErrFlag = true;
  }
  if (server.hasArg("plain")) {
    String b = server.arg("plain");
    b.replace("\r", ""); b.trim();
    if (b.length()) {
      if (ESP.getFreeHeap() < 30000) { replyErr(503, "low memory"); return; }
      if (b.length() > 6000) {
        int n = 6000;
        while (n > 0 && (((uint8_t)b[n]) & 0xC0) == 0x80) n--;      // не рвать многобайтный символ
        b = b.substring(0, n);
      }
      aiInBody = b;
      aiInPreset = server.hasArg("p") ? server.arg("p").toInt() : -1;
      aiInFlag = true;
    }
  }
  replyOk();
}

void handleAiInfo() {
  if (!checkPin()) return;
  bool wait = (app == A_AI && aiMode == 1);
  server.send(200, "application/json", String("{\"ok\":true,\"app\":") + app + ",\"p\":" + (int)aiPreset + ",\"wait\":" + (wait ? 1 : 0) + "}");
}

// вызывается из handleIncoming() (основной цикл): показать ответ, сохранить в NOTES
void aiIncomingApply() {
  if (aiInErrFlag) {
    aiInErrFlag = false;
    if (app == A_AI && aiMode == 1) { char em[20]; snprintf(em, sizeof(em), "%s", aiInErr.c_str()); aiShowError(em, "phone app"); }
    aiInErr = "";
  }
  if (!aiInFlag) return;
  aiInFlag = false;
  int p = (aiInPreset >= 0 && aiInPreset < 7) ? aiInPreset : (int)aiPreset;
  char title[40]; struct tm ti;
  if (getTm(ti)) snprintf(title, sizeof(title), "AI %s %02d.%02d %02d:%02d", AI_PRESET[p], ti.tm_mday, ti.tm_mon + 1, ti.tm_hour, ti.tm_min);
  else snprintf(title, sizeof(title), "AI %s", AI_PRESET[p]);
  if (!noteUploadActive) saveAiNote(String(title), aiInBody);   // ответ остаётся в NOTES
  if (isGame(app)) { aiInBody = ""; return; }                   // в игре не прерываем — ответ ждёт в NOTES
  wakeDisp();
  if (!camActive) camEnter();                                   // кнопки через прерывания, как в приложении AI
  camStop();
  vTitle = String(title);
  vBody = conv(formatTablesForDisplay(aiInBody), 0);
  aiInBody = "";
  wrapBody(); vScroll = 0;
  app = A_AI; aiMode = 2; camMsgUntil = 0; needDraw = true;
}

void aiLoop() {
  if (aiMode == 2) {                                   // просмотр ответа: кнопки обычные, как в заметках
    camTapA = camTapB = camTapOK = false;
    int total = (int)vLn.size();
    for (int b = 0; b < 2; b++) if (rep(b)) {
      int step = (millis() - since[b] > 1500) ? 5 : 1;
      int ns = constrain(vScroll + (b ? step : -step), 0, max(0, total - 5));
      if (ns != vScroll) { vScroll = ns; needDraw = true; }
    }
    if (needDraw) { drawNoteView(); needDraw = false; }
    if (clicked()) { aiMode = 0; camNext = 0; needDraw = true; }
    return;
  }
  bool a = camTapA, b = camTapB, ok = camTapOK;
  camTapA = camTapB = camTapOK = false;
  if (aiMode == 0) {
    if (a) { aiPreset = (aiPreset + 1) % 7; camHudSet(AI_PRESET[aiPreset]); }
    if (b) { camView = (camView + 1) % 3; camStop(); camHudSet(CAM_VIEW[camView]); }
    if (ok) { aiAsk(); return; }                       // видео на время ожидания ответа не открываем: камера отдаёт фото телефону
  } else {                                             // ждём ответ: камера занята съёмкой и запросом, видеопоток закрыт
    char t[24]; snprintf(t, sizeof(t), "%us", (unsigned)((millis() - aiT0) / 1000));
    const char* st = aiStageG == 5 ? "PHONE GOT IT" : aiStageG == 6 ? "ASKING GEMINI" : aiStageG == 7 ? "GEMINI THINKS" : "WAIT PHONE...";
    camMsgSet(st, t, AI_PRESET[aiPreset], 600);
    aiPollStep();
    if (aiMode == 1 && millis() - aiT0 > 200000UL) { aiShowError("TIMEOUT", ""); }
    if (aiMode == 1) {                                 // держим последний кадр с таймером, без попыток переподключения
      if (millis() - camLastDraw > 300) { camLastDraw = millis(); camRender(); }
      return;
    }
    if (aiMode == 2) return;
  }
  camStreamStep();
}

// ================= НАВИГАЦИЯ =================
int parentOf(int a) {
  if (isGame(a)) return A_GAMES;
  switch (a) {
    case A_HOME: return A_HOME;
    case A_MENU: return A_HOME;
    case A_STOPW: case A_TIMER: case A_CAL: return A_TIME;
    case A_PHONE: return retApp;
    case A_OPTS: return A_SET;
    default: return A_MENU;
  }
}
bool subBack() {
  if (app == A_NOTES && ntMode != 0) { ntMode = 0; needDraw = true; return true; }
  if (app == A_OPTS && optEdit) { optEdit = false; needDraw = true; return true; }
  return false;
}

// ================= ЗАПУСК =================
void setup() {
  rs ^= (micros() | 1);
  // Пробуждение из программного выключения (глубокий сон): кнопку нужно ДЕРЖАТЬ ~1 с, иначе сразу спим дальше —
  // экран, Wi-Fi и всё остальное даже не включаются (защита от случайных нажатий в кармане).
  if (WOKE_BY_GPIO()) {
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis((gpio_num_t)BTN_A); gpio_hold_dis((gpio_num_t)BTN_B); gpio_hold_dis((gpio_num_t)BTN_OK);
    pinMode(BTN_A, INPUT_PULLUP); pinMode(BTN_B, INPUT_PULLUP); pinMode(BTN_OK, INPUT_PULLUP);
    if (!heldOneSecond()) deepSleepNow();
  }
  pinMode(BTN_A, INPUT_PULLUP);
  pinMode(BTN_B, INPUT_PULLUP);
  pinMode(BTN_OK, INPUT_PULLUP);

  prefs.begin("deck", false);
  loadSettings();
  cpuNow = getCpuFrequencyMhz();
  evName = prefs.getString("evn", ""); evY = prefs.getShort("evy", 0);
  evM = prefs.getShort("evm", 0); evD = prefs.getShort("evd", 0);
  raidHigh = prefs.getInt("hr", 0); fHigh = prefs.getInt("hf", 0);
  pHigh = prefs.getInt("hp", 0); bHigh = prefs.getInt("hb", 0);
  cdMin = prefs.getUShort("cdm", 5); cdSec = prefs.getUShort("cds", 0);

  // быстрый старт часов: восстанавливаем последнее известное время
  // (после глубокого сна системное время уже верное — тогда не затираем его старым)
  uint64_t ep = prefs.getULong64("epoch", 0);
  if (ep > 1700000000ULL && time(nullptr) < 1700000000L) { struct timeval tv; tv.tv_sec = (time_t)ep; tv.tv_usec = 0; settimeofday(&tv, NULL); }
  setTzEnv();

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);
  if (!d.begin(SSD1306_SWITCHCAPVCC, 0x3C)) d.begin(SSD1306_SWITCHCAPVCC, 0x3D);
  d.setTextWrap(false);
  applyHw();

  fsOk = LittleFS.begin(true);
  recoverNoteUploads();
  scanNotes();
  startRoutes();
  if (S.wifi) startWifi();       // подключение идёт в фоне, пока играет заставка

  splash();
  lastAct = millis();
  needDraw = true;
}

void loop() {
  readButtons();
  bool ex = okLong();

  netTick();
  noteUploadTimeoutTick();
  timersBackground();
  handleIncoming();

  // авто-выключение экрана (первое нажатие только будит)
  if (pressed(0) || pressed(1) || pressed(2) || ex) {
    lastAct = millis();
    if (dispOff) { wakeDisp(); needDraw = true; syncBtns(); delay(5); return; }
  }
  bool keepAwake = app == A_STOPW || app == A_TIMER || isGame(app) || app == A_CAM || app == A_AI;
  if (S.sleepI && !dispOff && !keepAwake && millis() - lastAct > SLEEP_MS[S.sleepI]) {
    d.ssd1306_command(SSD1306_DISPLAYOFF); dispOff = true;
    if (cpuNow != 80) { setCpuFrequencyMhz(80); cpuNow = 80; }   // экран погас — процессор на минимум
  }
  // авто-выключение питания (глубокий сон), если ничего не идёт в фоне
  if (poffI && !keepAwake && !bgTimerActive() && millis() - lastAct > POFF_MS[poffI]) powerOff();
  if (dispOff) { delay(250); return; }

  // удержание OK = назад
  if (app != A_HOME && ex) {
    if (!subBack()) { app = parentOf(app); if (app == A_HOME) lastSecDrawn = -1; }
    needDraw = true;
    return;
  }

  switch (app) {
    case A_HOME:    homeLoop(); break;
    case A_MENU:    menuLoop(); break;
    case A_TIME:    timeMenuLoop(); break;
    case A_STOPW:   stopwatchLoop(); break;
    case A_TIMER:   countdownLoop(); break;
    case A_CAL:     calendarLoop(); break;
    case A_NOTES:   notesLoop(); break;
    case A_GAMES:   gamesMenuLoop(); break;
    case A_PHONE:   phoneLinkLoop(); break;
    case A_SET:     settingsLoop(); break;
    case A_OPTS:    optsLoop(); break;
    case A_RAID:  raidLoop(); break;
    case A_FLAPPY:  flappyLoop(); break;
    case A_PONG:    pongLoop(); break;
    case A_BREAK:   brkLoop(); break;
    case A_CAM:     camLoop(); break;
    case A_AI:      aiLoop(); break;
  }
  if (camActive && app != A_CAM && app != A_AI) camLeave();
  // меньше опросов = меньше нагрев; в играх и в CAM/AI опрос чаще
  delay((app == A_CAM || app == A_AI) ? 1 : (isGame(app) ? 12 : 20));
}