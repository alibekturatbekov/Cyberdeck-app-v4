// =====================================================================
//  CYBERDECK CAM  v6.4   (AI-Thinker ESP32-CAM, OV2640 / OV3660 / OV5640)
//  Версия для съёмки ДОКУМЕНТОВ. Вспышки и паузы нет.
//
//  http://cyberdeck-cam.local/          веб-пульт: стрим, съёмка, предпросмотр,
//                                       обработка (Скан / Цвет+ / Ч/Б), JPG и PDF
//  http://<ip>:81/stream                MJPEG-стрим (для <img>, VLC, OBS)
//  http://<ip>/shoot                    снять фото на максимуме и сохранить в камере
//                                       -> JSON {ok,id,size,w,h,q}
//  http://<ip>/photo?id=N               отдать сохранённое фото (можно повторно;
//                                       ?dl=1 — как файл)
//  http://<ip>/capture                  снять и сразу отдать (curl и т.п.)
//  http://<ip>/jpg                      текущий кадр стрима
//  http://<ip>:82/oledstream            постоянный поток кадров для дисплея (0xA5 + 1024 байта)
//  http://<ip>:82/oled                  один кадр 128x64 (отдельный порт — не конфликтует с пультом)
//        ?d=0 Atkinson 1 Floyd 2 Bayer 3 EDGE 4 порог   ?v=0 FILL 1 WIDE 2 FIT   ?inv=1
//        ?d=0 Floyd-Steinberg  ?d=1 Bayer  ?d=2 порог   ?inv=1
//        ?f=1 сразу в формате страниц SSD1306 (байт = 8 пикселей по вертикали),
//        ?rot=1 повернуть на 180° — дисплей копирует кадр прямо в свой буфер
//  http://<ip>/ask?p=N[&q=вопрос][&reuse=1]   снять фото и спросить ИИ (Gemini); p: 0 описать 1 прочитать текст
//        2 документ 3 перевести 4 решить 5 определить 6 CUSTOM; reuse=1 — про последнее фото, без новой съёмки
//  http://<ip>/aistate  /aitext  /ai   состояние и ответ ИИ   /aikey?k=  ключ   /aiq?t=  вопрос CUSTOM
//  http://<ip>/status                   JSON
//  http://<ip>/control?var=..&val=..    framesize quality hmirror vflip pq doc
//                                       brightness contrast saturation
//
//  Формат /oled: построчно, MSB первым, 16 байт/строка, 64 строки, 1 = горит.
//
//  Плата в Arduino IDE: "AI Thinker ESP32-CAM", PSRAM = Enabled, ядро 3.x.
//  Прошивка без MB-программатора: GPIO0 -> GND на время загрузки.
// =====================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ctype.h>
#include <stdarg.h>
#include "esp_system.h"
#include "esp_wifi.h"
#include <strings.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "lwip/sockets.h"
#include "esp_http_server.h"
#include "img_converters.h"

// ================= СЕТЬ (те же, что в CyberdeckOS) =================
const char* WIFI_SSID = "Alibek";
const char* WIFI_PASS = "84018401";
const char* AP_SSID   = "CYBERDECK-CAM";   // резервная точка, если домашний WiFi не найден
const char* AP_PASS   = "cyberdeck";
const char* HOSTNAME  = "cyberdeck-cam";   // http://cyberdeck-cam.local

// ================= ПИНЫ AI-THINKER =================
#define PWDN_GPIO_NUM   32
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM    0
#define SIOD_GPIO_NUM   26
#define SIOC_GPIO_NUM   27
#define Y9_GPIO_NUM     35
#define Y8_GPIO_NUM     34
#define Y7_GPIO_NUM     39
#define Y6_GPIO_NUM     36
#define Y5_GPIO_NUM     21
#define Y4_GPIO_NUM     19
#define Y3_GPIO_NUM     18
#define Y2_GPIO_NUM      5
#define VSYNC_GPIO_NUM  25
#define HREF_GPIO_NUM   23
#define PCLK_GPIO_NUM   22
#define FLASH_PIN        4   // светодиод-вспышка: НЕ используется, держим выключенным

// ================= РАЗРЕШЕНИЯ ДЛЯ СТРИМА =================
struct FsInfo { const char* name; framesize_t fs; };
const FsInfo FS_TAB[] = {
  {"QVGA 320x240", FRAMESIZE_QVGA}, {"VGA 640x480", FRAMESIZE_VGA}, {"SVGA 800x600", FRAMESIZE_SVGA},
  {"XGA 1024x768", FRAMESIZE_XGA},  {"HD 1280x720", FRAMESIZE_HD},  {"SXGA 1280x1024", FRAMESIZE_SXGA},
  {"UXGA 1600x1200", FRAMESIZE_UXGA}
};
#define FS_N (sizeof(FS_TAB) / sizeof(FS_TAB[0]))

// ================= СОСТОЯНИЕ =================
Preferences prefs;
SemaphoreHandle_t camMtx;
httpd_handle_t srvMain = NULL, srvStream = NULL, srvOled = NULL;

int  cfgFs = 1, cfgQ = 10, cfgHm = 0, cfgVf = 0;   // видео по умолчанию VGA 640x480
int  cfgPq = 0;    // качество фото: 0 МАКС, 1 высокое, 2 обычное
int  cfgDoc = 1;   // режим документа (профиль сенсора на время съёмки)
int  cfgGq = 0;    // «выученный» индекс качества фото (0 = q4 ... 4 = q12)
framesize_t maxFs = FRAMESIZE_UXGA;    // максимум сенсора
int maxW = 1600, maxH = 1200;
uint16_t sensorPid = 0;

void loadCfg() {
  prefs.begin("cam3", false);
  cfgFs = prefs.getUChar("fs", 1);  cfgQ = prefs.getUChar("q", 10);
  cfgHm = prefs.getUChar("hm", 0);  cfgVf = prefs.getUChar("vf", 0);
  cfgPq = prefs.getUChar("pq", 0);  cfgDoc = prefs.getUChar("doc", 1);
  cfgGq = prefs.getUChar("gq", 0);
  if (cfgFs >= (int)FS_N) cfgFs = 1;
  if (cfgGq > 4) cfgGq = 0;
  cfgQ = constrain(cfgQ, 4, 63);
  if (cfgPq > 2) cfgPq = 0;
}
void saveCfg() {
  prefs.putUChar("fs", cfgFs); prefs.putUChar("q", cfgQ);
  prefs.putUChar("hm", cfgHm); prefs.putUChar("vf", cfgVf);
  prefs.putUChar("pq", cfgPq); prefs.putUChar("doc", cfgDoc);
  prefs.putUChar("gq", cfgGq);
}

// ================= КАМЕРА =================
static bool camStart(framesize_t fs) {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0; c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM; c.pin_d1 = Y3_GPIO_NUM; c.pin_d2 = Y4_GPIO_NUM; c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM; c.pin_d5 = Y7_GPIO_NUM; c.pin_d6 = Y8_GPIO_NUM; c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM; c.pin_pclk = PCLK_GPIO_NUM; c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM; c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = fs;                   // буферы выделяются под этот (максимальный) размер
  c.jpeg_quality = 10;
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;    // всегда свежий кадр, без накопления задержки
  return esp_camera_init(&c) == ESP_OK;
}

static void tuneSensor(sensor_t* s) {
  s->set_whitebal(s, 1);  s->set_awb_gain(s, 1); s->set_wb_mode(s, 0);
  s->set_exposure_ctrl(s, 1); s->set_aec2(s, 1); s->set_ae_level(s, 0);
  s->set_gain_ctrl(s, 1);
  if (s->set_gainceiling) s->set_gainceiling(s, (gainceiling_t)2);   // 8x: в помещении короче выдержка = больше FPS
  s->set_bpc(s, 1); s->set_wpc(s, 1); s->set_raw_gma(s, 1); s->set_lenc(s, 1); s->set_dcw(s, 1);
  s->set_brightness(s, 0); s->set_contrast(s, 0); s->set_saturation(s, 0);
  s->set_hmirror(s, cfgHm); s->set_vflip(s, cfgVf);
}

static bool camInit() {
  if (!psramFound()) { Serial.println("PSRAM not found! Enable PSRAM in Tools menu."); return false; }
  if (!camStart(FRAMESIZE_UXGA)) return false;
  sensor_t* s = esp_camera_sensor_get();
  sensorPid = s->id.PID;
  // 3 и 5 Мп сенсоры: переинициализация под их максимум, чтобы фото было полным
  framesize_t big = FRAMESIZE_UXGA;
  if (sensorPid == OV5640_PID) big = FRAMESIZE_QSXGA;
  else if (sensorPid == OV3660_PID) big = FRAMESIZE_QXGA;
  if (big != FRAMESIZE_UXGA) {
    esp_camera_deinit();
    if (!camStart(big)) { if (!camStart(FRAMESIZE_UXGA)) return false; else big = FRAMESIZE_UXGA; }
    s = esp_camera_sensor_get();
  }
  maxFs = big;
  if (big == FRAMESIZE_QSXGA) { maxW = 2592; maxH = 1944; }
  else if (big == FRAMESIZE_QXGA) { maxW = 2048; maxH = 1536; }
  else { maxW = 1600; maxH = 1200; }
  tuneSensor(s);
  s->set_framesize(s, FS_TAB[cfgFs].fs);
  s->set_quality(s, cfgQ);
  return true;
}

// ================= ОБЩИЙ КАДР (фоновый захват) =================
// Одна задача забирает кадры с камеры и кладёт последний JPEG в общий буфер.
// Стрим, дисплей и /jpg берут кадр оттуда и НЕ конкурируют за камеру — поэтому
// веб-пульт и дисплей работают одновременно без потери FPS.
struct Frame { uint8_t* buf; size_t cap, len; int w, h; uint32_t seq, t; };
static Frame fr = {NULL, 0, 0, 0, 0, 0, 0};
static SemaphoreHandle_t frMtx;
static volatile uint32_t lastUse = 0;          // когда кто-то последний раз просил кадры
static volatile int streamClients = 0;         // сколько клиентов смотрит веб-стрим
static volatile int displayClients = 0;        // подключён ли дисплей (у него приоритет над веб-видео)
static volatile int photoPend = 0;             // идёт съёмка фото (захват на паузе)
static volatile bool camDown = false;          // камера остановлена на время запроса к ИИ (освобождает внутреннюю RAM под TLS)
static volatile float grabFps = 0;

static bool ensureBuf(uint8_t** b, size_t* cap, size_t need) {
  if (need <= *cap) return true;
  size_t nc = need + need / 4 + 4096;
  uint8_t* nb = (uint8_t*)heap_caps_realloc(*b, nc, MALLOC_CAP_SPIRAM);
  if (!nb) return false;
  *b = nb; *cap = nc;
  return true;
}

static void grabTask(void*) {
  uint32_t t0 = millis(); int n = 0;
  for (;;) {
    if (photoPend || millis() - lastUse > 3000) {          // фото или никто не смотрит — отдыхаем
      vTaskDelay(pdMS_TO_TICKS(photoPend ? 5 : 30)); t0 = millis(); n = 0; continue;
    }
    xSemaphoreTake(camMtx, portMAX_DELAY);
    sensor_t* s = esp_camera_sensor_get();
    // есть веб-стрим — выбранное разрешение, иначе 160x120: для OLED 128x64 этого с запасом,
    // а кадр маленький, быстро декодируется и камера выдаёт больше кадров в секунду
    // Приоритет у дисплея: пока он подключён, веб-видео на паузе — иначе два потока делят один
    // WiFi-канал и одну камеру, и оба тормозят.
    bool webOnly = (streamClients > 0 && displayClients == 0);
    framesize_t want = webOnly ? FS_TAB[cfgFs].fs : FRAMESIZE_QQVGA;
    if ((framesize_t)s->status.framesize != want) s->set_framesize(s, want);
    static int dispMode = -1;                        // для дисплея: усиление до 16x и чуть темнее кадр = короче выдержка = больше кадров/с
    int wantDisp = webOnly ? 0 : 1;
    if (wantDisp != dispMode) {
      if (s->set_gainceiling) s->set_gainceiling(s, (gainceiling_t)(wantDisp ? 3 : 2));
      s->set_ae_level(s, wantDisp ? -1 : 0);
      dispMode = wantDisp;
    }
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb) {
      xSemaphoreTake(frMtx, portMAX_DELAY);
      if (ensureBuf(&fr.buf, &fr.cap, fb->len)) {
        memcpy(fr.buf, fb->buf, fb->len);
        fr.len = fb->len; fr.w = fb->width; fr.h = fb->height; fr.seq++; fr.t = millis();
      }
      xSemaphoreGive(frMtx);
      esp_camera_fb_return(fb); n++;
    }
    xSemaphoreGive(camMtx);
    vTaskDelay(1);                                        // дать шанс фото/настройкам взять замок
    if (!fb) vTaskDelay(pdMS_TO_TICKS(10));
    if (millis() - t0 >= 2000) { grabFps = n * 1000.0f / (millis() - t0); t0 = millis(); n = 0; }
  }
}

// Копия свежего кадра (новее *lastSeq и не старше 600 мс) в приватный буфер вызывающего.
// Если подходящий кадр уже есть — отдаёт сразу, без ожидания. 1 = ок, 0 = кадра нет.
static int grabLatest(uint8_t** dst, size_t* cap, size_t* len, int* w, int* h, uint32_t* lastSeq, uint32_t waitMs) {
  uint32_t t0 = millis();
  lastUse = t0;
  while (millis() - t0 < waitMs) {
    xSemaphoreTake(frMtx, portMAX_DELAY);
    if (fr.seq != *lastSeq && fr.len && millis() - fr.t < 600 && ensureBuf(dst, cap, fr.len)) {
      memcpy(*dst, fr.buf, fr.len); *len = fr.len; *w = fr.w; *h = fr.h; *lastSeq = fr.seq;
      xSemaphoreGive(frMtx);
      return 1;
    }
    xSemaphoreGive(frMtx);
    lastUse = millis();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return 0;
}

// ================= ФОТО =================
// Снимок хранится в PSRAM камеры (последний). Съёмка (/shoot) и передача (/photo)
// разделены: если передача оборвалась, браузер просто запрашивает тот же файл ещё раз.
static uint8_t* photoBuf = NULL;
static size_t   photoCap = 0, photoLen = 0;
static uint32_t photoId = 0;
static int      photoW = 0, photoH = 0, photoQ = 0;

// Полное разрешение сенсора + минимальное сжатие. Режим документа (cfgDoc): на время
// кадра +контраст, +экспозиция (белая бумага не сереет), потолок усиления 4x (меньше
// шума), резкость/шумоподавление там, где сенсор это умеет.
// Качество подбирается автоматически (4 -> 6 -> 8 -> 10 -> 12), если JPEG не влезает
// в буфер; найденное значение запоминается, поэтому следующие снимки быстрые.
static bool takePhoto(int minIdx = 0) {
  static const uint8_t QS[] = {4, 6, 8, 10, 12};
  const int NQ = sizeof(QS);
  int modeIdx = (cfgPq == 0) ? 0 : (cfgPq == 1 ? 2 : 4);
  int startIdx = max(max(modeIdx, (int)cfgGq), minIdx);   // minIdx>0: для ИИ нужен файл поменьше
  int needGood = cfgDoc ? 5 : 3;   // кадров на установку экспозиции/баланса белого после смены разрешения
  bool got = false;
  uint32_t tStart = millis();

  photoPend++;                                    // приостановить фоновый захват
  xSemaphoreTake(camMtx, portMAX_DELAY);
  sensor_t* s = esp_camera_sensor_get();
  if (!s || camDown) { xSemaphoreGive(camMtx); photoPend--; return false; }   // камера остановлена на время запроса к ИИ
  framesize_t keepFs = (framesize_t)s->status.framesize;
  int keepQ = s->status.quality, keepCon = s->status.contrast, keepAe = s->status.ae_level;
  int keepGc = s->status.gainceiling, keepSh = s->status.sharpness, keepDn = s->status.denoise;

  s->set_framesize(s, maxFs);
  if (s->set_gainceiling) s->set_gainceiling(s, (gainceiling_t)1);   // для фото всегда 4x: меньше шума
  s->set_ae_level(s, cfgDoc ? 1 : 0);                                 // не зависим от режима дисплея
  if (cfgDoc) {
    s->set_contrast(s, 1);
    if (s->set_sharpness)   s->set_sharpness(s, 2);
    if (s->set_denoise)     s->set_denoise(s, 1);
  }

  for (int qi = startIdx; qi < NQ && !got && millis() - tStart < 30000; qi++) {
    s->set_quality(s, QS[qi]);
    int good = 0, nulls = 0, bad = 0, nullLimit = (qi == startIdx) ? 2 : 1;
    for (int i = 0; i < 14 && nulls < nullLimit && bad < 4; i++) {
      camera_fb_t* fb = esp_camera_fb_get();
      if (!fb) { nulls++; continue; }               // кадр не пришёл за 2 с = буфер переполнен
      bool right = (fb->width == maxW && fb->height == maxH);
      bool whole = fb->len > 4 && fb->buf[0] == 0xFF && fb->buf[1] == 0xD8 &&
                   fb->buf[fb->len - 2] == 0xFF && fb->buf[fb->len - 1] == 0xD9;
      if (right && !whole) bad++;
      if (right && whole) good++;
      if (right && whole && good >= needGood) {
        if (ensureBuf(&photoBuf, &photoCap, fb->len)) {
          memcpy(photoBuf, fb->buf, fb->len); photoLen = fb->len;
          photoW = fb->width; photoH = fb->height; photoQ = QS[qi]; photoId++;
          got = true;
          if (minIdx == 0 && cfgGq != qi) { cfgGq = qi; saveCfg(); }   // запомнить рабочее качество
        }
        esp_camera_fb_return(fb);
        break;
      }
      esp_camera_fb_return(fb);
    }
  }

  if (s->set_gainceiling) s->set_gainceiling(s, (gainceiling_t)keepGc);
  s->set_ae_level(s, keepAe);
  if (cfgDoc) {
    s->set_contrast(s, keepCon);
    if (s->set_sharpness)   s->set_sharpness(s, keepSh);
    if (s->set_denoise)     s->set_denoise(s, keepDn);
  }
  s->set_quality(s, keepQ);
  s->set_framesize(s, keepFs);
  xSemaphoreGive(camMtx);
  photoPend--;
  return got;
}

// ================= КАДР ДЛЯ OLED 128x64 =================
// Конвейер: JPEG -> уменьшенный RGB -> серый 128x64 -> временной фильтр (меньше мерцания)
// -> автоконтраст со сглаживанием -> локальный контраст (unsharp) -> 1 бит.
// Стили (d): 0 Atkinson (чёткий, по умолчанию), 1 Floyd-Steinberg, 2 Bayer (стабильный),
//            3 EDGE (контуры), 4 порог.
// Вид (v):   0 FILL (обрезка до 2:1), 1 WIDE (весь кадр, сжат по ширине), 2 FIT (весь кадр с полями).
#define OW 128
#define OH 64
#define NPX (OW * OH)
static uint16_t* accSum = NULL;     // рабочие массивы лежат во внутренней RAM (она быстрее PSRAM)
static uint8_t*  accCnt = NULL;
static uint8_t*  grayBuf = NULL;
static uint8_t*  bgBuf = NULL;
static uint8_t*  prevGray = NULL;
static uint8_t*  planeBuf = NULL;   // результат: 0/1 на пиксель
static int16_t*  errBuf = NULL;
static int       planeDx0 = 0, planeDw = OW;   // область кадра внутри экрана (для FIT)
static bool      planeInv = false;
static volatile uint8_t oledProcMs = 0;   // сколько мс камера обрабатывает кадр (для диагностики на дисплее)

static uint8_t* oledJpg = NULL;  // приватная копия JPEG для декодирования
static size_t   oledJpgCap = 0;
static uint8_t* rgbBuf = NULL;   // декодированный (уменьшенный) кадр RGB888
static size_t   rgbCap = 0;

static void* fastAlloc(size_t n) {
  void* p = NULL;
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + 160000)   // внутренняя RAM нужна для TLS (ИИ): занимаем её только при большом запасе
    p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p) p = ps_malloc(n);
  return p;
}
static void oledAlloc() {
  accSum = (uint16_t*)fastAlloc(NPX * 2); accCnt = (uint8_t*)fastAlloc(NPX);
  grayBuf = (uint8_t*)fastAlloc(NPX);     bgBuf = (uint8_t*)fastAlloc(NPX);
  prevGray = (uint8_t*)fastAlloc(NPX);    planeBuf = (uint8_t*)fastAlloc(NPX);
  errBuf = (int16_t*)fastAlloc(NPX * 2);
  if (prevGray) memset(prevGray, 0, NPX);
}

static const uint8_t BAYER4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// размытие «ящиком» (горизонталь + вертикаль), края повторяются
static void boxBlur(const uint8_t* in, uint8_t* out, uint8_t* tmp, int r) {
  const int n = 2 * r + 1;
  for (int y = 0; y < OH; y++) {
    const uint8_t* row = in + y * OW; uint8_t* o = tmp + y * OW; int sum = 0;
    for (int k = -r; k <= r; k++) sum += row[constrain(k, 0, OW - 1)];
    for (int x = 0; x < OW; x++) { o[x] = sum / n; sum += row[min(x + r + 1, OW - 1)] - row[max(x - r, 0)]; }
  }
  for (int x = 0; x < OW; x++) {
    int sum = 0;
    for (int k = -r; k <= r; k++) sum += tmp[constrain(k, 0, OH - 1) * OW + x];
    for (int y = 0; y < OH; y++) { out[y * OW + x] = sum / n; sum += tmp[min(y + r + 1, OH - 1) * OW + x] - tmp[max(y - r, 0) * OW + x]; }
  }
}

// Atkinson: диффундирует 6/8 ошибки — картинка контрастнее и чище, чем Floyd-Steinberg
static void ditherAtkinson(const uint8_t* v) {
  for (int i = 0; i < NPX; i++) errBuf[i] = v[i];
  for (int y = 0; y < OH; y++) for (int x = 0; x < OW; x++) {
    int i = y * OW + x, old = errBuf[i], nw = old < 128 ? 0 : 255, e = (old - nw) >> 3;
    planeBuf[i] = nw ? 1 : 0;
    if (x + 1 < OW) errBuf[i + 1] += e;
    if (x + 2 < OW) errBuf[i + 2] += e;
    if (y + 1 < OH) { if (x > 0) errBuf[i + OW - 1] += e; errBuf[i + OW] += e; if (x + 1 < OW) errBuf[i + OW + 1] += e; }
    if (y + 2 < OH) errBuf[i + 2 * OW] += e;
  }
}
static void ditherFS(const uint8_t* v) {
  for (int i = 0; i < NPX; i++) errBuf[i] = v[i];
  for (int y = 0; y < OH; y++) for (int x = 0; x < OW; x++) {
    int i = y * OW + x, old = errBuf[i], nw = old < 128 ? 0 : 255, e = old - nw;
    planeBuf[i] = nw ? 1 : 0;
    if (x + 1 < OW) errBuf[i + 1] += e * 7 / 16;
    if (y + 1 < OH) {
      if (x > 0) errBuf[i + OW - 1] += e * 3 / 16;
      errBuf[i + OW] += e * 5 / 16;
      if (x + 1 < OW) errBuf[i + OW + 1] += e / 16;
    }
  }
}

// серый кадр 128x64 в grayBuf -> 1 бит в planeBuf (planeDx0/planeDw/planeInv уже заданы)
static void processGray(int style, int view) {
  const int dx0 = planeDx0, dw = planeDw;
  // временной фильтр: у неподвижных мест шум усредняется (картинка не «кипит»), у движущихся — сразу новый кадр
  static int lastView = -1;
  static float noiseS = 3;                  // оценка шума сенсора: средняя |разница| кадров у неподвижных пикселей (в темноте растёт)
  if (view != lastView) { memcpy(prevGray, grayBuf, NPX); lastView = view; }
  else {
    int th1 = 6 + (int)(noiseS * 2), th2 = 16 + (int)(noiseS * 3);
    bool heavy = noiseS > 4;                // шумно: усредняем сильнее
    long sdl = 0; int ndl = 0;
    for (int i = 0; i < NPX; i++) {
      int g = grayBuf[i], p = prevGray[i], dl = g > p ? g - p : p - g;
      if (dl < th2) { sdl += dl; ndl++; }
      if (dl < th1) g = heavy ? (p * 7 + g) >> 3 : (p * 3 + g) >> 2;
      else if (dl < th2) g = (p + g) >> 1;
      grayBuf[i] = g; prevGray[i] = g;
    }
    if (ndl) { noiseS += ((float)sdl / ndl - noiseS) * 0.1f; if (noiseS > 20) noiseS = 20; }
  }

  // автоконтраст (2%..98% только по области кадра), границы сглаживаются между кадрами — без «пульсации» яркости
  uint16_t hist[256] = {0}; int total = 0;
  for (int y = 0; y < OH; y++) for (int x = dx0; x < dx0 + dw; x++) { hist[grayBuf[y * OW + x]]++; total++; }
  int lo = 0, hi = 255, acc = 0;
  for (int i = 0; i < 256; i++) { acc += hist[i]; if (acc >= total / 50) { lo = i; break; } }
  acc = 0;
  for (int i = 255; i >= 0; i--) { acc += hist[i]; if (acc >= total / 50) { hi = i; break; } }
  static float loS = 0, hiS = 255;
  loS += (lo - loS) * 0.3f; hiS += (hi - hiS) * 0.3f;
  int L = (int)loS, Hh = (int)hiS; if (Hh - L < 28) Hh = L + 28;
  for (int i = 0; i < NPX; i++) { int v = ((int)grayBuf[i] - L) * 255 / (Hh - L); grayBuf[i] = v < 0 ? 0 : (v > 255 ? 255 : v); }

  if (style == 3) {                         // EDGE: контуры (Собель), порог — верхние ~18% по силе границы
    memset(planeBuf, 0, NPX);
    uint16_t eh[256] = {0};
    for (int y = 1; y < OH - 1; y++) for (int x = 1; x < OW - 1; x++) {
      const uint8_t* p = grayBuf + y * OW + x;
      int gx = -p[-OW - 1] - 2 * p[-1] - p[OW - 1] + p[-OW + 1] + 2 * p[1] + p[OW + 1];
      int gy = -p[-OW - 1] - 2 * p[-OW] - p[-OW + 1] + p[OW - 1] + 2 * p[OW] + p[OW + 1];
      int m = (abs(gx) + abs(gy)) >> 3; if (m > 255) m = 255;
      bgBuf[y * OW + x] = m; eh[m]++;
    }
    int cnt = 0, thr = 24, want = (OW - 2) * (OH - 2) * 18 / 100;
    for (int i = 255; i >= 0; i--) { cnt += eh[i]; if (cnt >= want) { thr = i; break; } }
    if (thr < 24) thr = 24;
    for (int y = 1; y < OH - 1; y++) for (int x = 1; x < OW - 1; x++) planeBuf[y * OW + x] = bgBuf[y * OW + x] >= thr;
  } else {
    // локальный контраст: unsharp по широкому радиусу — детали проступают при неровном свете, тона сохраняются
    boxBlur(grayBuf, bgBuf, planeBuf, 6);
    const int kq = noiseS > 6 ? 2 : (noiseS > 3.5f ? 4 : 6);   // при шуме резкость слабее, иначе шум превращается в «снег»
    for (int i = 0; i < NPX; i++) {
      int v = grayBuf[i] + ((int)(grayBuf[i] - bgBuf[i]) * kq) / 5;
      bgBuf[i] = v < 0 ? 0 : (v > 255 ? 255 : v);
    }
    if (style == 0)      ditherAtkinson(bgBuf);
    else if (style == 1) ditherFS(bgBuf);
    else for (int y = 0; y < OH; y++) for (int x = 0; x < OW; x++) {
      int thr = (style == 2) ? (BAYER4[y & 3][x & 3] * 16 + 8) : 128;
      planeBuf[y * OW + x] = bgBuf[y * OW + x] > thr;
    }
  }
}

// Строит кадр в planeBuf. 1 = ок.
static bool buildOled(int style, int view, bool inv) {
  if (!accSum || !accCnt || !grayBuf || !bgBuf || !prevGray || !planeBuf || !errBuf) return false;
  size_t jlen = 0; int W = 0, H = 0, div = 1;
  static uint32_t oledSeq = 0;
  if (!grabLatest(&oledJpg, &oledJpgCap, &jlen, &W, &H, &oledSeq, 900)) return false;
  uint32_t tProc = millis();

  esp_jpeg_image_scale_t sc = JPEG_IMAGE_SCALE_0;
  if (W / 8 >= OW && H / 8 >= OH)      { sc = JPEG_IMAGE_SCALE_1_8; div = 8; }
  else if (W / 4 >= OW && H / 4 >= OH) { sc = JPEG_IMAGE_SCALE_1_4; div = 4; }
  else if (W / 2 >= OW && H / 2 >= OH) { sc = JPEG_IMAGE_SCALE_1_2; div = 2; }
  int ow = (W + div - 1) / div, oh = (H + div - 1) / div;
  size_t need = (size_t)(ow + 16) * (oh + 16) * 3;
  if (need > rgbCap) { free(rgbBuf); rgbBuf = (uint8_t*)ps_malloc(need); rgbCap = rgbBuf ? need : 0; }
  esp_err_t r = ESP_FAIL;
  esp_jpeg_image_output_t outimg = {};
  if (rgbBuf) {
    esp_jpeg_image_cfg_t jc = {};
    jc.indata = oledJpg; jc.indata_size = jlen;
    jc.outbuf = rgbBuf;  jc.outbuf_size = rgbCap;
    jc.out_format = JPEG_IMAGE_FORMAT_RGB888;
    jc.out_scale = sc;
    r = esp_jpeg_decode(&jc, &outimg);
  }
  if (r != ESP_OK) return false;
  ow = outimg.width; oh = outimg.height;

  // откуда берём (sx..) и куда кладём (d..) в зависимости от вида
  int sy0 = 0, sh = oh, dx0 = 0, dw = OW;
  if (view == 0)      { sh = ow / 2; if (sh > oh) sh = oh; sy0 = (oh - sh) / 2; }
  else if (view == 2) { dw = OH * ow / oh; if (dw > OW) dw = OW; dx0 = (OW - dw) / 2; }
  planeDx0 = dx0; planeDw = dw; planeInv = inv;

  memset(accSum, 0, NPX * 2); memset(accCnt, 0, NPX);
  for (int y = 0; y < sh; y++) {
    int oy = y * OH / sh;
    const uint8_t* row = rgbBuf + (size_t)(sy0 + y) * ow * 3;
    for (int x = 0; x < ow; x++) {
      const uint8_t* px = row + x * 3;
      int idx = oy * OW + dx0 + x * dw / ow;
      accSum[idx] += (px[0] + 2 * px[1] + px[2]) >> 2;
      accCnt[idx]++;
    }
  }
  for (int i = 0; i < NPX; i++) grayBuf[i] = accCnt[i] ? accSum[i] / accCnt[i] : 0;

  processGray(style, view);
  uint32_t pm = millis() - tProc; oledProcMs = pm > 255 ? 255 : pm;
  return true;
}

// planeBuf -> формат страниц SSD1306 (байт = 8 пикселей по вертикали, бит0 = верхний).
// rot = поворот на 180° (настройка ROTATE на дисплее). Поля вида FIT остаются чёрными.
static void packPages(uint8_t* pg, bool rot) {
  memset(pg, 0, NPX / 8);
  for (int y = 0; y < OH; y++) for (int x = 0; x < OW; x++) {
    bool in = (x >= planeDx0 && x < planeDx0 + planeDw);
    bool on = in && ((planeBuf[y * OW + x] != 0) ^ planeInv);
    if (!on) continue;
    int xx = rot ? OW - 1 - x : x, yy = rot ? OH - 1 - y : y;
    pg[(yy >> 3) * OW + xx] |= 1 << (yy & 7);
  }
}
// planeBuf -> построчно, MSB первым (для /oled без f=1)
static void packRows(uint8_t* out) {
  memset(out, 0, NPX / 8);
  for (int y = 0; y < OH; y++) for (int x = 0; x < OW; x++) {
    bool in = (x >= planeDx0 && x < planeDx0 + planeDw);
    if (in && ((planeBuf[y * OW + x] != 0) ^ planeInv)) out[y * 16 + (x >> 3)] |= 0x80 >> (x & 7);
  }
}

// ================= HTTP =================
static int qInt(httpd_req_t* req, const char* key, int def) {
  char q[96], v[16];
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return def;
  if (httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK) return def;
  return atoi(v);
}
static void cors(httpd_req_t* req) { httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*"); }

static esp_err_t sendPhoto(httpd_req_t* req, bool dl) {
  char cd[96], sz[16], id[16], res[24], qs[8];
  snprintf(cd, sizeof(cd), "%s; filename=\"cyberdeck_%dx%d_%u.jpg\"", dl ? "attachment" : "inline", photoW, photoH, (unsigned)photoId);
  snprintf(sz, sizeof(sz), "%u", (unsigned)photoLen); snprintf(id, sizeof(id), "%u", (unsigned)photoId);
  snprintf(res, sizeof(res), "%dx%d", photoW, photoH); snprintf(qs, sizeof(qs), "%d", photoQ);
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Content-Disposition", cd);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Photo-Size", sz);
  httpd_resp_set_hdr(req, "X-Photo-Id", id);
  httpd_resp_set_hdr(req, "X-Resolution", res);
  httpd_resp_set_hdr(req, "X-JPEG-Quality", qs);
  httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-Photo-Size,X-Photo-Id,X-Resolution,X-JPEG-Quality");
  cors(req);
  return httpd_resp_send(req, (const char*)photoBuf, photoLen);
}

// /shoot — снять и сохранить в камере; ответ маленький JSON (id, размер, разрешение)
static esp_err_t shootHandler(httpd_req_t* req) {
  bool ok = takePhoto();
  char b[160];
  if (ok) snprintf(b, sizeof(b), "{\"ok\":1,\"id\":%u,\"size\":%u,\"w\":%d,\"h\":%d,\"q\":%d}",
                   (unsigned)photoId, (unsigned)photoLen, photoW, photoH, photoQ);
  else    snprintf(b, sizeof(b), "{\"ok\":0}");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  cors(req);
  return httpd_resp_send(req, b, strlen(b));
}

// /photo?id=N — отдать сохранённый снимок (можно запрашивать повторно)
static esp_err_t photoHandler(httpd_req_t* req) {
  int id = qInt(req, "id", 0);
  if (!photoLen || (id && (uint32_t)id != photoId)) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such photo");
  return sendPhoto(req, qInt(req, "dl", 0));
}

// /capture — снять и сразу отдать (для curl и сторонних программ)
static esp_err_t captureHandler(httpd_req_t* req) {
  if (!takePhoto()) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "capture failed");
  return sendPhoto(req, qInt(req, "dl", 0));
}

static void noDelay(httpd_req_t* req) {          // без Nagle: кадр уходит сразу, без пауз ~40 мс
  int one = 1;
  setsockopt(httpd_req_to_sockfd(req), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

static esp_err_t jpgHandler(httpd_req_t* req) {
  static uint8_t* jb = NULL; static size_t jcap = 0;
  size_t n = 0; int w = 0, h = 0; uint32_t ls = 0;
  if (!grabLatest(&jb, &jcap, &n, &w, &h, &ls, 1500)) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no frame");
  httpd_resp_set_type(req, "image/jpeg"); cors(req);
  return httpd_resp_send(req, (const char*)jb, n);
}

static bool sendAll(int fd, const uint8_t* p, size_t n) {
  while (n) { int r = send(fd, p, n, 0); if (r <= 0) return false; p += r; n -= r; }
  return true;
}

// /oled — один кадр запросом (для проверки и совместимости). Пока идёт съёмка — 503.
static esp_err_t oledHandler(httpd_req_t* req) {
  static uint8_t buf[NPX / 8];
  if (photoPend) {
    httpd_resp_set_status(req, "503 Service Unavailable"); httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, "busy", 4);
  }
  noDelay(req);
  if (!buildOled(qInt(req, "d", 0), qInt(req, "v", 0), qInt(req, "inv", 0)))
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no frame");
  if (qInt(req, "f", 0)) packPages(buf, qInt(req, "rot", 0)); else packRows(buf);
  httpd_resp_set_type(req, "application/octet-stream"); cors(req);
  return httpd_resp_send(req, (const char*)buf, sizeof(buf));
}

// /oledstream — постоянный поток кадров для дисплея: один раз HTTP-заголовок, дальше
// сообщения 0xA5, fps камеры, мс обработки + 1024 байта (страницы SSD1306), 0xB0 = камера занята съёмкой,
// 0xB1 = кадра пока нет. Без запроса на каждый кадр — камера шлёт, как только готов следующий.
static esp_err_t oledStreamHandler(httpd_req_t* req) {
  static uint8_t msg[3 + NPX / 8];
  int fd = httpd_req_to_sockfd(req);
  int style = qInt(req, "d", 0), view = qInt(req, "v", 0), inv = qInt(req, "inv", 0), rot = qInt(req, "rot", 0);
  int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  static const char head[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n";
  if (!sendAll(fd, (const uint8_t*)head, sizeof(head) - 1)) return ESP_FAIL;
  displayClients++;
  for (;;) {
    uint8_t mark = 0;
    if (photoPend) { mark = 0xB0; vTaskDelay(pdMS_TO_TICKS(100)); }
    else if (!buildOled(style, view, inv)) mark = 0xB1;
    if (mark) { if (!sendAll(fd, &mark, 1)) break; continue; }
    int cf = (int)(grabFps + 0.5f);
    msg[0] = 0xA5; msg[1] = cf > 255 ? 255 : cf; msg[2] = oledProcMs; packPages(msg + 3, rot);
    if (!sendAll(fd, msg, sizeof(msg))) break;
  }
  displayClients--;
  return ESP_FAIL;                              // закрыть соединение
}

// MJPEG-стрим: каждый кадр (заголовок + JPEG + CRLF) собирается в один буфер и уходит
// одним вызовом при TCP_NODELAY — это главное для FPS.
static esp_err_t streamHandler(httpd_req_t* req) {
  static uint8_t* sb = NULL; static size_t scap = 0;
  httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=frame");
  cors(req); noDelay(req);
  streamClients++;
  uint32_t seen = 0; esp_err_t r = ESP_OK;
  while (r == ESP_OK) {
    if (displayClients > 0) { vTaskDelay(pdMS_TO_TICKS(120)); continue; }   // дисплей активен: видео в браузере на паузе
    lastUse = millis();
    size_t total = 0;
    xSemaphoreTake(frMtx, portMAX_DELAY);
    if (fr.seq != seen && fr.len) {
      char hd[96];
      int hl = snprintf(hd, sizeof(hd), "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)fr.len);
      if (ensureBuf(&sb, &scap, hl + fr.len + 2)) {
        memcpy(sb, hd, hl); memcpy(sb + hl, fr.buf, fr.len); memcpy(sb + hl + fr.len, "\r\n", 2);
        total = hl + fr.len + 2; seen = fr.seq;
      }
    }
    xSemaphoreGive(frMtx);
    if (!total) { vTaskDelay(pdMS_TO_TICKS(2)); continue; }
    r = httpd_resp_send_chunk(req, (const char*)sb, total);
  }
  streamClients--;
  return r;
}

// ================= ИИ: фото -> Gemini -> ответ на дисплей и в веб-пульт =================
// Задача идёт в фоне (дисплей и пульт не блокируются): снимок -> запрос к Gemini API (HTTPS) ->
// ответ в aiText. Модели по очереди (все с бесплатным уровнем): если у одной кончился лимит (429)
// или она недоступна — автоматически берётся следующая. Ключ API: константа ниже ИЛИ один раз
// вводится на веб-странице (хранится в памяти камеры, на дисплее не показывается).
#define AI_KEY_DEFAULT ""
// Порядок и параметры моделей (все с бесплатным уровнем). Быстрый режим: Flash с минимальным «мышлением» — ответ за секунды;
// умный режим (переключатель на веб-странице): сначала Hydrogen — сильнее, но «думает» заметно дольше.
// Если у модели лимит/сбой/таймаут — берётся следующая. toMs — сколько ждём ответ именно от этой модели.
struct AiModel { const char* id; const char* think; uint32_t toMs; };
static const AiModel AI_FAST[] = {{"gemini-3.8-flash", "minimal", 40000}, {"gemini-4-hydrogen", "low", 55000}, {"gemini-3.6-flash", "minimal", 40000}, {"gemini-3.5-flash-lite", "minimal", 30000}};
static const AiModel AI_SMART[] = {{"gemini-4-hydrogen", "low", 70000}, {"gemini-3.8-flash", "low", 45000}, {"gemini-3.6-flash", "minimal", 40000}, {"gemini-3.5-flash-lite", "minimal", 30000}};
#define AI_NMODELS 4
#define AI_BUDGET_MS 125000UL      // общий лимит времени на запрос (все попытки вместе)
#define AI_TEXT_MAX 6000
#define AI_RESP_MAX 40000
static const char* AI_SYS =
  "Ты — помощник портативного устройства с крошечным монохромным экраном (5 строк по ~21 символу). "
  "Отвечай по-русски (если просят перевод или язык ответа указан иначе — следуй просьбе), коротко и по делу, "
  "без Markdown, без приветствий и рассказов о себе. Формулы пиши простым текстом в LaTeX-стиле без долларов: "
  "x^2, \\frac{a}{b}, \\sqrt{x}, \\alpha. Не выдумывай того, чего не видно; если что-то не читается — так и скажи.";
static const char* const AI_PROMPT[6] = {
  "Опиши, что на фото: главное, важные детали и текст, если он есть. Не более 60 слов.",
  "Прочитай весь текст на фото и перепиши его дословно, сохраняя порядок строк. Если текста нет — так и напиши.",
  "Это фото документа. Укажи: тип документа, ключевые данные (даты, суммы, имена, номера), что нужно сделать. Не более 90 слов.",
  "Найди текст на фото и переведи его на русский язык. Если он уже на русском — переведи на английский.",
  "Реши задачу или ответь на вопрос с фото. Сначала итоговый ответ, затем самые важные шаги — кратко.",
  "Определи, что изображено (объект, растение, животное, деталь, продукт). Назови и дай 2-3 важных факта."
};

static String aiKey, aiCustom, aiPromptRun;
static volatile int aiState = 0;            // 0 нет задачи, 1 съёмка, 2 ждём ИИ, 3 готово, 4 ошибка
static volatile uint32_t aiId = 0;
static volatile bool aiBusy = false;
static char* aiText = NULL;
static char aiErr[44] = "", aiModelUsed[32] = "";
static uint32_t aiMs = 0;
static bool aiReuse = false, aiDiag = false, aiSmart = false;
static volatile int aiStage = 0;            // 1 съёмка, 2 соединение, 3 загрузка фото, 4 ожидание модели
static uint32_t aiDeadline = 0;
static char aiNetWhy[40] = "";
static uint8_t* aiSnap = NULL;
static size_t aiSnapLen = 0;

// ---------- вспомогательные функции ИИ-модуля (без зависимостей от железа — проверяются на компьютере) ----------

// экранирование строки для JSON
static size_t jsonEsc(const char* s, char* out, size_t cap) {
  size_t n = 0;
  for (; *s && n + 8 < cap; s++) {
    unsigned char c = *s;
    if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = c; }
    else if (c == '\n') { out[n++] = '\\'; out[n++] = 'n'; }
    else if (c == '\r') { out[n++] = '\\'; out[n++] = 'r'; }
    else if (c == '\t') { out[n++] = '\\'; out[n++] = 't'; }
    else if (c < 0x20) n += snprintf(out + n, 8, "\\u%04x", c);
    else out[n++] = c;
  }
  out[n] = 0;
  return n;
}

// %XX и + в строке запроса
static void urlDecode(char* s) {
  char* o = s;
  while (*s) {
    if (*s == '+') { *o++ = ' '; s++; }
    else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
      char h[3] = {s[1], s[2], 0}; *o++ = (char)strtol(h, NULL, 16); s += 3;
    } else *o++ = *s++;
  }
  *o = 0;
}

// base64 (кусками по 3 байта кратно — чтобы можно было кодировать поток частями)
static size_t b64enc(const uint8_t* in, size_t len, char* out) {
  static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0, i = 0;
  for (; i + 2 < len; i += 3) {
    uint32_t v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
    out[o++] = T[v >> 18]; out[o++] = T[(v >> 12) & 63]; out[o++] = T[(v >> 6) & 63]; out[o++] = T[v & 63];
  }
  if (i < len) {
    uint32_t v = in[i] << 16; if (i + 1 < len) v |= in[i + 1] << 8;
    out[o++] = T[v >> 18]; out[o++] = T[(v >> 12) & 63];
    out[o++] = (i + 1 < len) ? T[(v >> 6) & 63] : '='; out[o++] = '=';
  }
  return o;
}

static int hex4(const char* p) {
  int v = 0;
  for (int i = 0; i < 4; i++) {
    char c = p[i]; v <<= 4;
    if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else return -1;
  }
  return v;
}
static void putUtf8(uint32_t cp, char* out, size_t* n, size_t cap) {
  if (cp < 0x80) { if (*n + 1 < cap) out[(*n)++] = (char)cp; }
  else if (cp < 0x800) { if (*n + 2 < cap) { out[(*n)++] = 0xC0 | (cp >> 6); out[(*n)++] = 0x80 | (cp & 0x3F); } }
  else if (cp < 0x10000) { if (*n + 3 < cap) { out[(*n)++] = 0xE0 | (cp >> 12); out[(*n)++] = 0x80 | ((cp >> 6) & 0x3F); out[(*n)++] = 0x80 | (cp & 0x3F); } }
  else { if (*n + 4 < cap) { out[(*n)++] = 0xF0 | (cp >> 18); out[(*n)++] = 0x80 | ((cp >> 12) & 0x3F); out[(*n)++] = 0x80 | ((cp >> 6) & 0x3F); out[(*n)++] = 0x80 | (cp & 0x3F); } }
}

// Читает JSON-строку (p — сразу после открывающей кавычки), добавляет UTF-8 в out. Возвращает указатель за закрывающей кавычкой.
static const char* jsonStrAppend(const char* p, char* out, size_t* n, size_t cap) {
  while (*p && *p != '"') {
    if (*p == '\\') {
      p++;
      switch (*p) {
        case 'n': putUtf8('\n', out, n, cap); p++; break;
        case 't': putUtf8('\t', out, n, cap); p++; break;
        case 'r': p++; break;
        case 'b': case 'f': p++; break;
        case 'u': {
          int cp = hex4(p + 1); if (cp < 0) { p++; break; }
          p += 5;
          if (cp >= 0xD800 && cp < 0xDC00 && p[0] == '\\' && p[1] == 'u') {
            int lo = hex4(p + 2);
            if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
          }
          putUtf8(cp, out, n, cap); break; }
        default: if (*p) { putUtf8((unsigned char)*p, out, n, cap); p++; } break;   // \" \\ \/
      }
    } else { if (*n + 1 < cap) out[(*n)++] = *p; p++; }                // обычные байты UTF-8 — как есть
  }
  out[*n] = 0;
  return *p == '"' ? p + 1 : NULL;
}

// Текст ответа Gemini: все "text" внутри candidates[0].content.parts (до finishReason)
static bool geminiText(const char* body, char* out, size_t cap) {
  size_t n = 0; out[0] = 0;
  const char* p = strstr(body, "\"parts\"");
  if (!p) return false;
  const char* end = strstr(p, "\"finishReason\"");
  while ((p = strstr(p, "\"text\"")) && (!end || p < end)) {
    p += 6;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (*p != ':') continue;
    p++;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (*p != '"') continue;
    p = jsonStrAppend(p + 1, out, &n, cap);
    if (!p) break;
  }
  return n > 0;
}

// Короткое описание ошибки из тела {"error":{"code":429,"message":"...","status":"RESOURCE_EXHAUSTED"}}
static void geminiErrMsg(const char* body, char* out, size_t cap) {
  out[0] = 0;
  const char* p = strstr(body, "\"message\"");
  if (!p) return;
  p += 9;
  while (*p == ' ' || *p == ':' || *p == '\n' || *p == '\r') p++;
  if (*p != '"') return;
  size_t n = 0; jsonStrAppend(p + 1, out, &n, cap);
}

// Тело ответа с «Transfer-Encoding: chunked» -> склеенное тело (на месте)
static size_t dechunk(char* body, size_t len) {
  size_t in = 0, out = 0;
  body[len] = 0;
  while (in < len) {
    unsigned long sz = strtoul(body + in, NULL, 16);
    while (in < len && body[in] != '\n') in++;
    in++;
    if (sz == 0 || in > len) break;
    if (in + sz > len) sz = len - in;
    memmove(body + out, body + in, sz); out += sz; in += sz;
    if (in < len && body[in] == '\r') in++;
    if (in < len && body[in] == '\n') in++;
  }
  body[out] = 0;
  return out;
}
static bool headerHasChunked(const char* hdr, size_t hlen) {
  static const char key[] = "transfer-encoding:";
  for (size_t i = 0; i + sizeof(key) < hlen; i++) {
    if (i && hdr[i - 1] != '\n') continue;
    if (strncasecmp(hdr + i, key, sizeof(key) - 1) == 0) {
      const char* v = hdr + i + sizeof(key) - 1; const char* e = (const char*)memchr(v, '\n', hlen - i);
      for (; v < (e ? e : hdr + hlen); v++) if (strncasecmp(v, "chunked", 7) == 0) return true;
      return false;
    }
  }
  return false;
}

// Content-Length из заголовков ответа (или -1)
static long headerContentLength(const char* hdr, size_t hlen) {
  static const char key[] = "content-length:";
  for (size_t i = 0; i + sizeof(key) < hlen; i++) {
    if (i && hdr[i - 1] != '\n') continue;
    if (strncasecmp(hdr + i, key, sizeof(key) - 1) == 0) return strtol(hdr + i + sizeof(key) - 1, NULL, 10);
  }
  return -1;
}
// Пришёл ли HTTP-ответ целиком (r завершён нулём). Позволяет не ждать закрытия соединения сервером.
static bool respComplete(const char* r, size_t n) {
  const char* he = strstr(r, "\r\n\r\n");
  if (!he) return false;
  size_t hl = (size_t)(he - r) + 4;
  long cl = headerContentLength(r, hl);
  if (cl >= 0) return n >= hl + (size_t)cl;
  if (headerHasChunked(r, hl)) return n >= hl + 5 && memcmp(r + n - 5, "0\r\n\r\n", 5) == 0;
  return false;
}

// Убирает Markdown (**, `, заголовки #, маркеры "* ") — на крошечном экране это только мусор
static void stripMd(char* s) {
  char* o = s; bool ls = true;
  while (*s) {
    if (*s == '*' && s[1] == '*') { s += 2; continue; }
    if (*s == '`') { s++; continue; }
    if (ls && *s == '#') { while (*s == '#') s++; if (*s == ' ') s++; continue; }
    if (ls && *s == '*' && s[1] == ' ') { *o++ = '-'; s++; ls = false; continue; }
    *o = *s; ls = (*s == '\n'); o++; s++;
  }
  *o = 0;
}
// обрезать по границе символа UTF-8
static void cutUtf8(char* s, size_t maxBytes) {
  size_t n = strlen(s);
  if (n <= maxBytes) return;
  n = maxBytes;
  while (n > 0 && (((unsigned char)s[n]) & 0xC0) == 0x80) n--;
  s[n] = 0;
}

// ---------- журнал последнего запроса к ИИ (читается на веб-странице: «Журнал ИИ») ----------
static char aiLogBuf[3600];
static size_t aiLogN = 0;
static uint32_t aiT0 = 0;
static void aiLogf(const char* fmt, ...) {
  if (aiLogN + 16 >= sizeof(aiLogBuf)) return;
  uint32_t dt = millis() - aiT0;
  int k = snprintf(aiLogBuf + aiLogN, sizeof(aiLogBuf) - aiLogN, "[%u.%u] ", (unsigned)(dt / 1000), (unsigned)((dt / 100) % 10));
  if (k < 0) return;
  aiLogN += (size_t)k;
  va_list ap; va_start(ap, fmt);
  int m = vsnprintf(aiLogBuf + aiLogN, sizeof(aiLogBuf) - aiLogN - 2, fmt, ap);
  va_end(ap);
  if (m < 0) return;
  size_t room = sizeof(aiLogBuf) - aiLogN - 2;
  aiLogN += (size_t)m < room ? (size_t)m : (room ? room - 1 : 0);   // при обрезке не захватывать завершающий ноль vsnprintf
  aiLogBuf[aiLogN++] = '\n'; aiLogBuf[aiLogN] = 0;
}
static void aiLogReset() { aiLogN = 0; aiLogBuf[0] = 0; aiT0 = millis(); }
static const char* resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "POWERON"; case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC (сбой программы)"; case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT"; case ESP_RST_WDT: return "WDT";
    case ESP_RST_BROWNOUT: return "BROWNOUT (просадка питания)"; case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_EXT: return "EXT"; default: return "OTHER";
  }
}
static const char* rstName = "?";

// ---------- память под TLS ----------
// TLS (mbedTLS 4 в ядре 4.x) требует десятки КБ ВНУТРЕННЕЙ RAM. Ошибка 0x8D (-141) = PSA_ERROR_INSUFFICIENT_MEMORY.
// Камера держит в внутренней RAM DMA-буферы и свою задачу, а серверы видео/дисплея — стеки потоков. На время
// запроса к ИИ камеру останавливаем, а если памяти всё равно мало — ещё и эти серверы; после запроса всё поднимаем.
static bool aiNetMem = false, aiAuxStopped = false;
static unsigned aiRamBefore = 0, aiBlkBefore = 0;
static void startAuxServers();
static void aiRamNote() { aiRamBefore = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL); aiBlkBefore = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }
static void camSuspend() {
  photoPend++;                                          // фоновый захват и дисплей понимают «камера занята»
  xSemaphoreTake(camMtx, portMAX_DELAY);
  esp_camera_deinit(); camDown = true;
  xSemaphoreGive(camMtx);
  vTaskDelay(pdMS_TO_TICKS(150));
}
static void camResume() {
  xSemaphoreTake(camMtx, portMAX_DELAY);
  bool ok = camInit();                                  // повторная инициализация + прежние настройки
  camDown = !ok;
  xSemaphoreGive(camMtx);
  photoPend--;
  if (!ok) { Serial.println("camera re-init failed -> restart"); delay(500); ESP.restart(); }
}
static void aiStopAux() {
  if (aiAuxStopped) return;
  aiAuxStopped = true;
  if (srvStream) { httpd_stop(srvStream); srvStream = NULL; }
  if (srvOled)   { httpd_stop(srvOled);   srvOled = NULL; }
  vTaskDelay(pdMS_TO_TICKS(250));
  aiLogf("серверы видео и дисплея остановлены: внутр. RAM %u, блок %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}
static void aiRestoreAux() { if (aiAuxStopped) { startAuxServers(); aiAuxStopped = false; } }

static void aiFail(const char* msg) {
  snprintf(aiErr, sizeof(aiErr), "%s", msg);
  for (char* p = aiErr; *p; p++) if (*p == '"' || *p == '\\') *p = '\'';
  aiState = 4;
}

// Один запрос. Возвращает HTTP-код, -1 = нет связи/TLS, -2 = нет ответа. Тело ответа — resp + *bodyOff.
static int aiRequest(const char* model, const char* think, uint32_t waitMs, char* resp, size_t respCap, size_t* bodyOff) {
  aiNetWhy[0] = 0; aiNetMem = false; aiStage = 2;
  { IPAddress ip; if (WiFi.hostByName("generativelanguage.googleapis.com", ip) != 1) { snprintf(aiNetWhy, sizeof(aiNetWhy), "DNS FAIL"); aiLogf("DNS: ОШИБКА"); return -1; } aiLogf("DNS ok %s", ip.toString().c_str()); }
  WiFiClientSecure cli;
  cli.setInsecure();                    // без проверки сертификата (иначе нужны корневые сертификаты и точное время)
  cli.setHandshakeTimeout(25);
  if (!cli.connect("generativelanguage.googleapis.com", 443, 15000)) {
    char eb[64] = ""; int ec = cli.lastError(eb, sizeof(eb));
    aiLogf("TLS connect: ОШИБКА %d (%s); RAM внутр. %u, блок %u", ec, eb, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    aiNetMem = (ec == -0x7F00 || ec == -141);                 // -0x7F00: mbedTLS alloc failed; -141 (0x8D): PSA_ERROR_INSUFFICIENT_MEMORY
    if (aiNetMem) snprintf(aiNetWhy, sizeof(aiNetWhy), "TLS NO MEMORY");
    else if (ec) snprintf(aiNetWhy, sizeof(aiNetWhy), "TLS ERR %X", (unsigned)(ec < 0 ? -ec : ec));
    else snprintf(aiNetWhy, sizeof(aiNetWhy), "NO CONNECT");
    return -1;
  }

  aiLogf("TLS ok; RAM внутр. %u, блок %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  char sysEsc[1100], prEsc[1100];
  jsonEsc(AI_SYS, sysEsc, sizeof(sysEsc)); jsonEsc(aiPromptRun.c_str(), prEsc, sizeof(prEsc));
  char* pre = (char*)malloc(1500); char* suf = (char*)malloc(1500);
  char* b64 = (char*)ps_malloc(16500);
  if (!pre || !suf || !b64) { free(pre); free(suf); free(b64); snprintf(aiNetWhy, sizeof(aiNetWhy), "NO MEMORY"); return -1; }
  char tcfg[80] = "";
  if (think) snprintf(tcfg, sizeof(tcfg), ",\"thinkingConfig\":{\"thinkingLevel\":\"%s\"}", think);
  int pl = snprintf(pre, 1500, "{\"systemInstruction\":{\"parts\":[{\"text\":\"%s\"}]},\"contents\":[{\"role\":\"user\",\"parts\":[{\"inline_data\":{\"mime_type\":\"image/jpeg\",\"data\":\"", sysEsc);
  int sl = snprintf(suf, 1500, "\"}},{\"text\":\"%s\"}]}],\"generationConfig\":{\"maxOutputTokens\":1500%s}}", prEsc, tcfg);
  size_t total = (size_t)pl + ((aiSnapLen + 2) / 3) * 4 + (size_t)sl;
  char head[420];
  int hl = snprintf(head, sizeof(head),
    "POST /v1beta/models/%s:generateContent HTTP/1.1\r\nHost: generativelanguage.googleapis.com\r\n"
    "x-goog-api-key: %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
    model, aiKey.c_str(), (unsigned)total);

  aiStage = 3; uint32_t tUp = millis();
  bool ok = pl < 1500 && sl < 1500 && hl < (int)sizeof(head);
  ok = ok && cli.write((const uint8_t*)head, hl) == (size_t)hl && cli.write((const uint8_t*)pre, pl) == (size_t)pl;
  for (size_t i = 0; ok && i < aiSnapLen; i += 12288) {           // фото кусками: 12 КБ -> 16 КБ base64
    size_t l = aiSnapLen - i < 12288 ? aiSnapLen - i : 12288;
    size_t ol = b64enc(aiSnap + i, l, b64);
    ok = cli.write((const uint8_t*)b64, ol) == ol;
  }
  ok = ok && cli.write((const uint8_t*)suf, sl) == (size_t)sl;
  free(pre); free(suf); free(b64);
  if (!ok) { snprintf(aiNetWhy, sizeof(aiNetWhy), "SEND FAIL"); aiLogf("отправка оборвалась"); return -1; }
  aiStage = 4;
  aiLogf("загружено %u Б за %u мс; жду ответ до %u с…", (unsigned)total, (unsigned)(millis() - tUp), (unsigned)(waitMs / 1000));

  size_t n = 0; uint32_t t0 = millis();
  resp[0] = 0;
  while (millis() - t0 < waitMs && n < respCap - 1) {
    int av = cli.available();
    if (av > 0) {
      size_t room = respCap - 1 - n; int r = cli.read((uint8_t*)resp + n, (size_t)av < room ? (size_t)av : room);
      if (r > 0) { n += r; resp[n] = 0; if (respComplete(resp, n)) break; }   // ответ пришёл целиком — не ждём закрытия соединения
    } else if (!cli.connected()) break;
    else delay(5);
  }
  resp[n] = 0;
  aiLogf("получено %u Б за %u мс", (unsigned)n, (unsigned)(millis() - t0));
  int code = 0;
  if (sscanf(resp, "HTTP/%*d.%*d %d", &code) != 1) return n ? -1 : -2;
  char* b = strstr(resp, "\r\n\r\n");
  if (!b) return -2;
  size_t hdrLen = (size_t)(b - resp); b += 4;
  size_t blen = (size_t)(resp + n - b);
  if (headerHasChunked(resp, hdrLen)) blen = dechunk(b, blen);
  *bodyOff = (size_t)(b - resp);
  return code;
}

// Диагностика связи с ИИ: что именно не так (память, DNS, интернет, TLS, ключ). Результат — текстом в ответ.
static void aiDiagRun() {
  char* o = aiText; const size_t cap = AI_TEXT_MAX; size_t n = 0;
  #define DP(...) do { if (n < cap - 1) n += snprintf(o + n, cap - n, __VA_ARGS__); } while (0)
  o[0] = 0;
  DP("Тест связи с ИИ (камера v6.4), последний сброс: %s\n", rstName);
  DP("RAM до остановки камеры: внутр. %u Б, блок %u Б\n", aiRamBefore, aiBlkBefore);
  DP("RAM сейчас (камера остановлена): внутр. %u Б, блок %u Б\nPSRAM: %u Б\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
  DP("Wi-Fi: %s, %d dBm\nIP %s, шлюз %s\nDNS %s\n", WiFi.SSID().c_str(), WiFi.RSSI(), WiFi.localIP().toString().c_str(),
     WiFi.gatewayIP().toString().c_str(), WiFi.dnsIP().toString().c_str());
  IPAddress ip;
  bool dns = WiFi.hostByName("generativelanguage.googleapis.com", ip) == 1;
  DP("DNS: %s %s\n", dns ? "OK" : "ОШИБКА —", dns ? ip.toString().c_str() : "имя не находится (нет интернета или DNS в этой сети)");
  if (!dns) { DP("→ Сеть не пускает в интернет или режет DNS. Попробуйте другую сеть (например, точку доступа телефона).\n"); return; }
  { WiFiClient t; bool ok = t.connect(ip, 443, 8000); t.stop();
    DP("TCP :443 %s\n", ok ? "OK" : "ОШИБКА — порт недоступен (сеть блокирует Google?)");
    if (!ok) return; }
  WiFiClientSecure s; s.setInsecure(); s.setHandshakeTimeout(25);
  bool tlsOk = s.connect("generativelanguage.googleapis.com", 443, 15000);
  char eb[96] = ""; int ec = 0;
  if (!tlsOk) {
    ec = s.lastError(eb, sizeof(eb));
    if (ec == -0x7F00 || ec == -141) {
      DP("TLS: нет памяти (код %d) → останавливаю серверы видео/дисплея и повторяю\n", ec);
      s.stop(); aiStopAux();
      DP("RAM теперь: внутр. %u Б, блок %u Б\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      tlsOk = s.connect("generativelanguage.googleapis.com", 443, 15000);
      if (!tlsOk) ec = s.lastError(eb, sizeof(eb));
    }
  }
  if (!tlsOk) {
    DP("TLS: ОШИБКА %d (%s)\n%s", ec, eb, (ec == -0x7F00 || ec == -141) ? "→ Не хватает внутренней памяти для TLS даже после остановки камеры и серверов.\n" : "");
    return;
  }
  DP("TLS: OK\n");
  if (!aiKey.length()) { DP("Ключ: не задан (введите внизу страницы)\n"); return; }
  char req[300];
  int rl = snprintf(req, sizeof(req), "GET /v1beta/models?pageSize=1 HTTP/1.1\r\nHost: generativelanguage.googleapis.com\r\nx-goog-api-key: %s\r\nConnection: close\r\n\r\n", aiKey.c_str());
  s.write((const uint8_t*)req, rl);
  char* resp = (char*)ps_malloc(4096); size_t rn = 0;
  if (resp) {
    uint32_t t0 = millis();
    while (millis() - t0 < 15000 && rn < 4095) {
      int av = s.available();
      if (av > 0) { int r = s.read((uint8_t*)resp + rn, (size_t)av < 4095 - rn ? (size_t)av : 4095 - rn); if (r > 0) rn += r; }
      else if (!s.connected()) break; else delay(5);
    }
    resp[rn] = 0;
    int code = 0; sscanf(resp, "HTTP/%*d.%*d %d", &code);
    char* b = strstr(resp, "\r\n\r\n"); char em[100] = "";
    if (b && code != 200) geminiErrMsg(b + 4, em, sizeof(em));
    DP("Ключ: HTTP %d %s\n", code, code == 200 ? "— ключ принят, регион поддерживается ✓" : em);
    free(resp);
  }
  #undef DP
}

static void aiTask(void*) {
  uint32_t t0 = millis();
  aiState = 1; aiStage = 1; aiErr[0] = 0; aiModelUsed[0] = 0;
  bool susp = false;
  // Пик тока при отправке по Wi-Fi может просаживать питание ESP32-CAM (сброс по BROWNOUT) — при хорошем
  // сигнале на время запроса снижаем мощность передатчика.
  wifi_power_t oldPwr = WiFi.getTxPower(); bool pwrCut = false;
  if (WiFi.status() == WL_CONNECTED && WiFi.RSSI() > -75) { WiFi.setTxPower(WIFI_POWER_11dBm); pwrCut = true; }
  aiLogf("Wi-Fi %d dBm, мощность снижена: %s", WiFi.RSSI(), pwrCut ? "да" : "нет");
  if (aiDiag) {                                     // режим «Проверить связь»: без фото и без запроса к модели
    aiState = 2; snprintf(aiModelUsed, sizeof(aiModelUsed), "тест связи");
    aiRamNote(); camSuspend();
    aiDiagRun();
    aiMs = millis() - t0; aiState = 3;
    camResume(); aiRestoreAux();
    aiDiag = false; aiBusy = false;
    if (pwrCut) WiFi.setTxPower(oldPwr);
    vTaskDelete(NULL);
  }
  bool ok = true;
  if (!aiReuse) ok = takePhoto(3);                 // ~q10: 100-200 КБ — быстрее грузится по TLS, текст читается; фото видно и в веб-пульте
  aiLogf("фото: %s, %u Б", (ok && photoLen) ? "ok" : "ОШИБКА", (unsigned)photoLen);
  if (!ok || photoLen == 0) aiFail("CAMERA");
  else {
    aiSnap = (uint8_t*)ps_malloc(photoLen);        // копия: пользователь может снять другое фото, пока идёт загрузка
    char* resp = (char*)ps_malloc(AI_RESP_MAX);
    if (!aiSnap || !resp) aiFail("NO MEMORY");
    else {
      memcpy(aiSnap, photoBuf, photoLen); aiSnapLen = photoLen;
      aiState = 2;
      aiRamNote(); aiLogf("RAM перед сетью: внутр. %u, блок %u", aiRamBefore, aiBlkBefore);
      camSuspend(); susp = true;
      aiLogf("камера остановлена: внутр. RAM %u, блок %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      bool stopAll = false;
      const AiModel* models = aiSmart ? AI_SMART : AI_FAST;
      aiDeadline = millis() + AI_BUDGET_MS;
      aiLogf("режим: %s", aiSmart ? "умный (Hydrogen первым)" : "быстрый (Flash первым)");
      int result = 0, lastCode = 0;                // result: 1 успех, 2 фатальная ошибка уже записана
      char emsg[80] = "";
      for (int m = 0; m < AI_NMODELS && !result && !stopAll; m++) {
        for (int th = 1; th >= 0 && !result; th--) {   // th=1: с thinkingLevel low; th=0: без (если модель такого не принимает)
          const AiModel& M = models[m];
          uint32_t left = aiDeadline > millis() ? aiDeadline - millis() : 0;
          if (left < 8000) { aiLogf("лимит времени запроса исчерпан"); stopAll = true; break; }
          uint32_t tmo = M.toMs < left ? M.toMs : left;
          snprintf(aiModelUsed, sizeof(aiModelUsed), "%s", M.id);
          size_t off = 0;
          aiLogf("→ %s, мышление: %s, жду до %u с", M.id, th ? M.think : "по умолчанию", (unsigned)(tmo / 1000));
          int code = aiRequest(M.id, th ? M.think : NULL, tmo, resp, AI_RESP_MAX, &off);
          if (code == -1 && aiNetMem && !aiAuxStopped) { aiLogf("  нет памяти для TLS → останавливаю серверы видео и дисплея и повторяю"); aiStopAux(); code = aiRequest(M.id, th ? M.think : NULL, tmo, resp, AI_RESP_MAX, &off); }
          lastCode = code; emsg[0] = 0;
          aiLogf("  ← код %d%s%s", code, code == -1 ? ", " : "", code == -1 ? aiNetWhy : "");
          if (code == -1 && aiNetMem) { stopAll = true; break; }                // память не появится от смены модели
          if (code == 200) {
            if (geminiText(resp + off, aiText, AI_TEXT_MAX)) {
              stripMd(aiText); cutUtf8(aiText, AI_TEXT_MAX);
              snprintf(aiModelUsed, sizeof(aiModelUsed), "%s", M.id); result = 1;
              aiLogf("  готово: %u байт текста", (unsigned)strlen(aiText));
            } else { aiLogf("  ответ 200, но текст не найден. Начало: %.200s", resp + off); aiFail(strstr(resp + off, "blockReason") ? "BLOCKED" : "NO ANSWER"); result = 2; }
            break;
          }
          if (code > 0) { geminiErrMsg(resp + off, emsg, sizeof(emsg)); aiLogf("  ошибка API: %s", emsg); }
          if (code == 400 && th && strstr(emsg, "hink")) continue;   // повторить без thinkingConfig
          break;                                                      // иначе — следующая модель
        }
      }
      if (result == 1) aiState = 3;
      else if (result == 0) {
        const char* w = (lastCode == 400 && strstr(emsg, "API key")) ? "BAD KEY" : lastCode == 429 ? "QUOTA" : (lastCode == 401 || lastCode == 403) ? "KEY/REGION" : lastCode == 404 ? "MODEL" :
                        lastCode == -1 ? (aiNetWhy[0] ? aiNetWhy : "NO NET") : lastCode == -2 ? "TIMEOUT" : lastCode >= 500 ? "SERVER" : "BAD REQUEST";
        char b[44]; if (lastCode == -1) snprintf(b, sizeof(b), "%s", w); else snprintf(b, sizeof(b), "%d %s", lastCode, w); aiFail(b);
      }
    }
    free(aiSnap); aiSnap = NULL; free(resp);
  }
  aiStage = 0;
  aiLogf("итог: %s %s", aiState == 3 ? "ОТВЕТ ПОЛУЧЕН" : "ОШИБКА", aiErr);
  if (pwrCut) WiFi.setTxPower(oldPwr);
  aiMs = millis() - t0;
  if (susp) camResume();                              // камера снова работает; ответ уже доступен
  aiRestoreAux();
  aiLogf("камера и серверы восстановлены");
  aiBusy = false;
  vTaskDelete(NULL);
}

static bool qStr(httpd_req_t* req, const char* key, char* out, size_t cap) {   // значение параметра, уже раскодированное
  char* q = (char*)malloc(1100); char* v = (char*)malloc(1100);
  bool ok = false;
  if (q && v && httpd_req_get_url_query_str(req, q, 1100) == ESP_OK && httpd_query_key_value(q, key, v, 1100) == ESP_OK) {
    urlDecode(v); snprintf(out, cap, "%s", v); cutUtf8(out, cap - 1); ok = true;
  }
  free(q); free(v);
  return ok;
}
static esp_err_t jsonReply(httpd_req_t* req, const char* s) {
  httpd_resp_set_type(req, "application/json"); httpd_resp_set_hdr(req, "Cache-Control", "no-store"); cors(req);
  return httpd_resp_send(req, s, strlen(s));
}

static esp_err_t askHandler(httpd_req_t* req) {
  if (aiBusy) return jsonReply(req, "{\"ok\":0,\"e\":\"BUSY\"}");
  if (!aiKey.length()) return jsonReply(req, "{\"ok\":0,\"e\":\"NO KEY\"}");
  if (!aiText) return jsonReply(req, "{\"ok\":0,\"e\":\"NO MEMORY\"}");
  int p = constrain(qInt(req, "p", 0), 0, 6);
  aiReuse = qInt(req, "reuse", 0) != 0;
  if (aiReuse && !photoLen) return jsonReply(req, "{\"ok\":0,\"e\":\"NO PHOTO\"}");
  char q[220] = "";
  qStr(req, "q", q, sizeof(q));
  if (q[0]) aiPromptRun = q;
  else if (p == 6) aiPromptRun = aiCustom.length() ? aiCustom : String(AI_PROMPT[0]);
  else aiPromptRun = AI_PROMPT[p];
  aiBusy = true; aiState = 1; aiErr[0] = 0; aiId++;
  aiLogReset();
  aiLogf("запрос #%u: задача %d%s, вопрос %u симв.; ключ %u симв. (начало «%.3s»); последний сброс камеры: %s", (unsigned)aiId, p, aiReuse ? " (то же фото)" : "", (unsigned)aiPromptRun.length(), (unsigned)aiKey.length(), aiKey.c_str(), rstName);
  aiLogf("RAM внутр. %u, блок %u; PSRAM %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
  if (xTaskCreatePinnedToCore(aiTask, "ai", 16384, NULL, 4, NULL, 0) != pdPASS) { aiBusy = false; aiFail("NO TASK"); return jsonReply(req, "{\"ok\":0,\"e\":\"NO TASK\"}"); }
  char b[48]; snprintf(b, sizeof(b), "{\"ok\":1,\"id\":%u}", (unsigned)aiId);
  return jsonReply(req, b);
}
static esp_err_t aiTestHandler(httpd_req_t* req) {
  if (aiBusy) return jsonReply(req, "{\"ok\":0,\"e\":\"BUSY\"}");
  if (!aiText) return jsonReply(req, "{\"ok\":0,\"e\":\"NO MEMORY\"}");
  aiDiag = true; aiBusy = true; aiState = 1; aiErr[0] = 0; aiId++;
  aiLogReset();
  if (xTaskCreatePinnedToCore(aiTask, "ai", 16384, NULL, 4, NULL, 0) != pdPASS) { aiBusy = false; aiDiag = false; return jsonReply(req, "{\"ok\":0,\"e\":\"NO TASK\"}"); }
  char b[48]; snprintf(b, sizeof(b), "{\"ok\":1,\"id\":%u}", (unsigned)aiId);
  return jsonReply(req, b);
}
static esp_err_t aiStateHandler(httpd_req_t* req) {
  char b[200];
  snprintf(b, sizeof(b), "{\"id\":%u,\"s\":%d,\"g\":%d,\"ms\":%u,\"m\":\"%s\",\"e\":\"%s\"}", (unsigned)aiId, (int)aiState, (int)aiStage, (unsigned)aiMs, aiModelUsed, aiErr);
  return jsonReply(req, b);
}
static esp_err_t aiTextHandler(httpd_req_t* req) {
  if (aiState != 3 || !aiText) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no answer");
  httpd_resp_set_type(req, "text/plain; charset=utf-8"); cors(req);
  return httpd_resp_send(req, aiText, strlen(aiText));
}
static void aiLastLine(char* out, size_t cap) {                // последняя строка журнала (что делает камера сейчас)
  out[0] = 0;
  size_t e = aiLogN;
  if (!e) return;
  if (aiLogBuf[e - 1] == '\n') e--;
  size_t b = e; while (b > 0 && aiLogBuf[b - 1] != '\n') b--;
  size_t n = e - b; if (n >= cap) n = cap - 1;
  memcpy(out, aiLogBuf + b, n); out[n] = 0;
  if (e - b >= cap) cutUtf8(out, n > 1 ? n - 1 : 0);
}
static esp_err_t aiFullHandler(httpd_req_t* req) {          // для веб-страницы: состояние + текст
  size_t cap = 2 * AI_TEXT_MAX + 900;
  char* b = (char*)malloc(cap); char* t = (char*)malloc(2 * AI_TEXT_MAX + 16);
  if (!b || !t) { free(b); free(t); return jsonReply(req, "{\"s\":4,\"e\":\"NO MEMORY\"}"); }
  t[0] = 0; if (aiState == 3 && aiText) jsonEsc(aiText, t, 2 * AI_TEXT_MAX + 16);
  char last[260], lastEsc[560]; aiLastLine(last, sizeof(last)); jsonEsc(last, lastEsc, sizeof(lastEsc));
  snprintf(b, cap, "{\"id\":%u,\"s\":%d,\"g\":%d,\"ms\":%u,\"m\":\"%s\",\"e\":\"%s\",\"l\":\"%s\",\"t\":\"%s\"}", (unsigned)aiId, (int)aiState, (int)aiStage, (unsigned)aiMs, aiModelUsed, aiErr, lastEsc, t);
  esp_err_t r = jsonReply(req, b);
  free(b); free(t);
  return r;
}
static esp_err_t aiLogHandler(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/plain; charset=utf-8"); httpd_resp_set_hdr(req, "Cache-Control", "no-store"); cors(req);
  char head[160]; snprintf(head, sizeof(head), "Журнал последнего запроса к ИИ (камера v6.4, последний сброс: %s, работает %lu с)\n\n", rstName, millis() / 1000);
  size_t hl = strlen(head); char* b = (char*)malloc(hl + aiLogN + 8);
  if (!b) return httpd_resp_send(req, "no memory", 9);
  memcpy(b, head, hl); memcpy(b + hl, aiLogBuf, aiLogN); b[hl + aiLogN] = 0;
  esp_err_t r = httpd_resp_send(req, b, hl + aiLogN);
  free(b); return r;
}
static esp_err_t aiModeHandler(httpd_req_t* req) {          // быстрый (0) / умный (1) режим
  aiSmart = qInt(req, "v", 0) != 0;
  prefs.putUChar("ais", aiSmart ? 1 : 0);
  return jsonReply(req, "{\"ok\":1}");
}
static esp_err_t aiKeyHandler(httpd_req_t* req) {
  char k[120] = "";
  if (!qStr(req, "k", k, sizeof(k))) return jsonReply(req, "{\"ok\":0,\"e\":\"no key\"}");
  size_t n = strlen(k);
  if (n == 0) { aiKey = ""; prefs.putString("aik", ""); return jsonReply(req, "{\"ok\":1}"); }
  for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)k[i]) && k[i] != '_' && k[i] != '-' && k[i] != '.') return jsonReply(req, "{\"ok\":0,\"e\":\"bad characters\"}");
  if (n < 20 || n > 110) return jsonReply(req, "{\"ok\":0,\"e\":\"bad length\"}");
  aiKey = k; prefs.putString("aik", aiKey);
  return jsonReply(req, "{\"ok\":1}");
}
static esp_err_t aiQHandler(httpd_req_t* req) {             // вопрос для пункта CUSTOM на дисплее
  char q[220] = "";
  qStr(req, "t", q, sizeof(q));
  aiCustom = q; prefs.putString("aiq", aiCustom);
  return jsonReply(req, "{\"ok\":1}");
}

static esp_err_t statusHandler(httpd_req_t* req) {
  char b[800];
  sensor_t* s = esp_camera_sensor_get();
  snprintf(b, sizeof(b),
    "{\"framesize\":%d,\"quality\":%d,\"hmirror\":%d,\"vflip\":%d,\"pq\":%d,\"doc\":%d,\"pid\":\"0x%X\",\"max\":\"%dx%d\","
    "\"photo\":%u,\"ps\":%u,\"pw\":%d,\"ph\":%d,\"fps\":%d,\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,\"rssi\":%d,\"heap\":%u,\"psram\":%u,\"uptime\":%lu,\"disp\":%d,\"ai\":%u,\"ais\":%d,\"key\":%d,\"sm\":%d,\"rr\":\"%s\",\"ver\":\"6.4\"}",
    cfgFs, cfgQ, cfgHm, cfgVf, cfgPq, cfgDoc, sensorPid, maxW, maxH,
    (unsigned)photoId, (unsigned)photoLen, photoW, photoH, (int)(grabFps * 10 + 0.5f), s ? s->status.brightness : 0, s ? s->status.contrast : 0, s ? s->status.saturation : 0, WiFi.RSSI(),
    (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram(), millis() / 1000, (int)displayClients, (unsigned)aiId, (int)aiState, aiKey.length() ? 1 : 0, aiSmart ? 1 : 0, rstName);
  httpd_resp_set_type(req, "application/json"); cors(req);
  return httpd_resp_send(req, b, strlen(b));
}

static esp_err_t controlHandler(httpd_req_t* req) {
  char q[96], var[20] = "", val[12] = "";
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
      httpd_query_key_value(q, "var", var, sizeof(var)) != ESP_OK ||
      httpd_query_key_value(q, "val", val, sizeof(val)) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "var/val");
  int v = atoi(val);
  xSemaphoreTake(camMtx, portMAX_DELAY);
  sensor_t* s = esp_camera_sensor_get();
  if (!s) { xSemaphoreGive(camMtx); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "camera busy"); }
  if (!strcmp(var, "framesize")) { if (v >= 0 && v < (int)FS_N) { cfgFs = v; } }
  else if (!strcmp(var, "quality"))    { cfgQ = constrain(v, 4, 63); s->set_quality(s, cfgQ); }
  else if (!strcmp(var, "hmirror"))    { cfgHm = v ? 1 : 0; s->set_hmirror(s, cfgHm); }
  else if (!strcmp(var, "vflip"))      { cfgVf = v ? 1 : 0; s->set_vflip(s, cfgVf); }
  else if (!strcmp(var, "pq"))         { cfgPq = constrain(v, 0, 2); cfgGq = 0; }
  else if (!strcmp(var, "doc"))        { cfgDoc = v ? 1 : 0; }
  else if (!strcmp(var, "brightness")) s->set_brightness(s, constrain(v, -2, 2));
  else if (!strcmp(var, "contrast"))   s->set_contrast(s, constrain(v, -2, 2));
  else if (!strcmp(var, "saturation")) s->set_saturation(s, constrain(v, -2, 2));
  else { xSemaphoreGive(camMtx); return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown var"); }
  xSemaphoreGive(camMtx);
  saveCfg();
  cors(req);
  return httpd_resp_send(req, "OK", 2);
}

static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html><html lang=ru><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1"><title>CYBERDECK CAM</title><style>
:root{--bg:#080d12;--cd:#101921;--ac:#00e5a8;--tx:#d8e6ee;--mu:#6f8796;--er:#ff6b6b}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--tx);font:14px system-ui,sans-serif}
.w{max-width:980px;margin:0 auto;padding:12px}h1{font-size:16px;letter-spacing:3px;color:var(--ac);margin:4px 0 10px}
#v{width:100%;background:#000;border:1px solid #1c2b36;border-radius:8px;display:block;min-height:120px}
.c{background:var(--cd);border-radius:8px;padding:10px;margin-top:10px;display:flex;flex-wrap:wrap;gap:10px;align-items:center}
.r{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
button,select{background:#16232d;color:var(--tx);border:1px solid #24394a;border-radius:6px;padding:9px 12px;font:inherit}
button.p{background:var(--ac);color:#04110c;border:0;font-weight:700}button:disabled{opacity:.4}
button.on{background:var(--ac);color:#04110c;border:0}
label{color:var(--mu)}input[type=range]{accent-color:var(--ac);vertical-align:middle}
#P{display:none;flex-direction:column;align-items:stretch}
#cv{position:relative;touch-action:none;line-height:0;cursor:crosshair}
#o{width:100%;border-radius:6px;background:#fff;display:block}
#sel{position:absolute;border:2px dashed var(--ac);background:rgba(0,229,168,.14);display:none;pointer-events:none}
.dot{position:absolute;width:24px;height:24px;margin:-12px 0 0 -12px;border-radius:50%;background:var(--ac);color:#04110c;font:700 13px/24px system-ui;text-align:center;pointer-events:none}
.bar{flex:1;min-width:120px;height:12px;background:#16232d;border-radius:6px;overflow:hidden}#fb{height:100%;width:0;background:var(--ac)}
#m{color:var(--mu)}#m.e{color:var(--er)}.t{color:var(--mu);font-size:12px;line-height:1.5}
</style></head><body><div class=w>
<h1>CYBERDECK CAM</h1><img id=v alt="">
<div id=pz class="c t" style="display:none;color:#ffb454">⏸ Видео в браузере на паузе: сейчас активен дисплей (у него приоритет). Выйдите из CAM на дисплее — видео вернётся.</div>
<div class=c><span class=t>Фокус</span><div class=bar><div id=fb></div></div><span id=fv class=t style="min-width:120px"></span><button onclick="fmx=1">Сбросить пик</button></div>
<div class=c><button class=p id=sh onclick=shoot()>📷 СНЯТЬ ФОТО</button>
<button id=lp onclick=lastPhoto() style="display:none">📂 Последнее фото</button>
<label>Качество <select id=pq onchange="S('pq',this.value)"><option value=0>МАКСИМУМ</option><option value=1>Высокое</option><option value=2>Обычное</option></select></label>
<label><input id=doc type=checkbox onchange="S('doc',+this.checked)"> режим документа</label>
<span id=m></span></div>
<div class=c id=aip><span class=t>🤖 ИИ</span>
<select id=ap><option value=0>Описать</option><option value=1>Прочитать текст</option><option value=2>Про документ</option><option value=3>Перевести</option><option value=4>Решить</option><option value=5>Определить</option></select>
<input id=aq type=text maxlength=100 placeholder="или свой вопрос…" style="flex:1;min-width:150px;background:#0a1117;color:var(--tx);border:1px solid #24394a;border-radius:6px;padding:9px;font:inherit">
<button class=p onclick="ask(0)">🤖 Снять и спросить</button><button onclick="ask(1)">Про это фото</button><button onclick=saveQ()>Вопрос → дисплей</button>
<label><input id=sm type=checkbox onchange="fetch('/aimode?v='+(+this.checked))"> умный режим (медленнее)</label></div>
<div id=ar class="c t" style="display:none;white-space:pre-wrap;color:var(--tx);font-size:15px;line-height:1.55"></div>
<div class="c t"><span id=ak></span><input id=kk type=password placeholder="Gemini API key" style="background:#0a1117;color:var(--tx);border:1px solid #24394a;border-radius:6px;padding:9px;font:inherit"><button onclick=saveKey()>Сохранить ключ</button><button onclick=testAi()>Проверить связь с ИИ</button><button onclick=showLog()>Журнал ИИ</button>
<span>Ключ: aistudio.google.com/apikey. Бесплатный уровень Gemini API может использовать запросы для улучшения продуктов Google — не отправляйте паспорта, банковские и другие личные документы.</span></div>
<div class="c t" style="display:block">Фокус: вращайте объектив, пока полоска «Фокус» не станет максимальной (у OV2640 фокус ручной). Лист — на весь кадр, ровный свет без бликов и теней от руки. Фото, снятое кнопкой на дисплее, откроется здесь само.</div>
<div class=c id=P>
<div class=r><button class=tab data-m=orig>Оригинал</button><button class="tab on" data-m=scan>Скан</button><button class=tab data-m=color>Цвет+</button><button class=tab data-m=bw>Ч/Б</button>
<button onclick=rot(-1)>⟲</button><button onclick=rot(1)>⟳</button><button id=wb onclick=startWarp()>Выровнять по углам</button>
<button id=cb onclick=applyCrop() disabled>Обрезать</button><button onclick=resetImg()>Сброс</button></div>
<div class=r><label>Резкость <input id=sk type=range min=0 max=30 value=12></label>
<label>Контраст <input id=ct type=range min=0 max=100 value=40></label>
<label>Шум <input id=dn type=range min=0 max=20 value=6></label>
<label id=thl>Порог <input id=th type=range min=60 max=230 value=165></label>
<label><input id=up type=checkbox> сглаживание ×2</label></div>
<div class=t>Обрезка: выделите область на фото пальцем или мышью → «Обрезать». «Выровнять по углам»: нажмите 4 угла листа по порядку ↖ ↗ ↘ ↙ — перекос исправится. «Сглаживание ×2» делает края букв ровнее (особенно в Ч/Б).</div>
<div id=cv><canvas id=o></canvas><div id=sel></div></div>
<div class=r><button class=p onclick=dlJpg()>⬇ Скачать JPG</button><button onclick=dlOrig()>⬇ Оригинал с камеры</button>
<button onclick=addPage()>＋ Страница в PDF</button><button id=pdfb onclick=dlPdf() disabled>⬇ PDF (0)</button>
<button onclick="pages=[];upd()">Очистить PDF</button><button onclick=closeP()>Закрыть</button></div>
</div>
<div class=c><label>Видео <select id=fs onchange="S('framesize',this.value)"></select></label>
<label>Качество видео <input id=q type=range min=4 max=40 onchange="S('quality',this.value)"></label>
<button onclick="preset(0,12)">Быстро</button><button onclick="preset(1,12)">Баланс</button><button onclick="preset(2,10)">Чётко</button>
<label><input id=hm type=checkbox onchange="S('hmirror',+this.checked)"> зеркало</label>
<label><input id=vf type=checkbox onchange="S('vflip',+this.checked)"> поворот 180°</label></div>
<div id=i class=t></div></div><script>
const $=i=>document.getElementById(i),N=["QVGA 320x240","VGA 640x480","SVGA 800x600","XGA 1024x768","HD 1280x720","SXGA 1280x1024","UXGA 1600x1200"];
N.forEach((n,k)=>$('fs').add(new Option(n,k)));
const S=(k,v)=>fetch('/control?var='+k+'&val='+v);
const preset=(f,q)=>{$('fs').value=f;$('q').value=q;S('framesize',f).then(()=>S('quality',q))};
$('v').crossOrigin='anonymous';
const live=()=>{$('v').src='http://'+location.hostname+':81/stream?'+Date.now()};
const stopLive=()=>{$('v').src='data:image/gif;base64,R0lGODlhAQABAAAAACw='};
const msg=(t,e)=>{const m=$('m');m.textContent=t;m.className=e?'e':''};
let bmp0=null,src=null,mode='scan',origBlob=null,pages=[],crop=null,edited=false,tm=0,lastId=0,busy=false,corners=null,fmx=1,lastAi=0,aiW=false;
live();
function stat(first){fetch('/status',{cache:'no-store'}).then(r=>r.json()).then(s=>{
 if(first){lastAi=s.ai;$('fs').value=s.framesize;$('q').value=s.quality;$('hm').checked=!!s.hmirror;$('vf').checked=!!s.vflip;$('pq').value=s.pq;$('doc').checked=!!s.doc;$('sm').checked=!!s.sm;lastId=s.photo;if(s.photo)$('lp').style.display=''}
 else if(s.photo&&s.photo!==lastId&&!busy){lastId=s.photo;$('lp').style.display='';openPhoto({id:s.photo,size:s.ps,w:s.pw,h:s.ph},'Новое фото с дисплея')}
 $('pz').style.display=s.disp?'':'none';
 $('ak').textContent=s.key?'ключ ИИ задан ✓':'⚠ введите ключ Gemini →';
 if(!first&&s.ai&&s.ai!==lastAi){lastAi=s.ai;trackAi(s.ai)}
 $('i').textContent='прошивка v'+s.ver+' / сенсор '+s.pid+' / макс. '+s.max+' / камера: '+(s.fps/10).toFixed(1)+' кадр/с / WiFi '+s.rssi+' dBm / PSRAM '+(s.psram/1024|0)+' КБ'}).catch(()=>{})}
stat(1);setInterval(stat,1500);
document.addEventListener('visibilitychange',()=>{if(document.hidden)stopLive();else if(!busy)live()});
// индикатор фокуса: энергия границ в центре кадра (чем резче, тем выше)
const fcv=document.createElement('canvas');fcv.width=320;fcv.height=240;const fcx=fcv.getContext('2d',{willReadFrequently:true});
setInterval(()=>{const v=$('v');if(!v.naturalWidth||v.src.indexOf('data:')===0)return;
 try{fcx.drawImage(v,0,0,320,240);const d=fcx.getImageData(80,60,160,120).data,W=160,H=120;let e=0;
  for(let y=0;y<H-1;y++)for(let x=0;x<W-1;x++){const i=(y*W+x)*4,a=d[i+1],b=d[i+5]-a,c=d[i+W*4+1]-a;e+=b*b+c*c}
  e=Math.sqrt(e/(W*H));if(e>fmx)fmx=e;$('fb').style.width=Math.min(100,e/fmx*100)+'%';$('fv').textContent=e.toFixed(1)+' (пик '+fmx.toFixed(1)+')'}catch(x){}},300);
async function getPhoto(j){
 for(let t=1;t<=4;t++){
  try{msg('Получаю фото… попытка '+t+'/4');
   const r=await fetch('/photo?id='+j.id,{cache:'no-store'});if(!r.ok)throw 0;
   const u=new Uint8Array(await r.arrayBuffer()),n=u.length;
   if((!j.size||n===j.size)&&u[0]===255&&u[1]===216&&u[n-2]===255&&u[n-1]===217)return new Blob([u],{type:'image/jpeg'});
  }catch(e){}
  await new Promise(r=>setTimeout(r,700));
 }
 throw new Error('не удалось получить целый файл (4 попытки). Проверьте сигнал WiFi и повторите.');
}
async function openPhoto(j,label){
 busy=true;stopLive();
 try{origBlob=await getPhoto(j);bmp0=await createImageBitmap(origBlob);loadSrc(bmp0);
  msg(label+': '+(j.w||bmp0.width)+'×'+(j.h||bmp0.height)+', '+(origBlob.size/1024|0)+' КБ, файл проверен ✓')}
 catch(e){msg('Ошибка: '+e.message,1)}
 busy=false;live();
}
async function lastPhoto(){
 try{const s=await(await fetch('/status',{cache:'no-store'})).json();
  if(!s.photo){msg('Фото ещё не снимали',1);return}
  lastId=s.photo;openPhoto({id:s.photo,size:s.ps,w:s.pw,h:s.ph},'Последнее фото')}catch(e){msg('Нет связи с камерой',1)}
}
async function shoot(){
 const b=$('sh');b.disabled=true;busy=true;stopLive();
 const t0=Date.now(),tk=setInterval(()=>msg('Съёмка… '+((Date.now()-t0)/1000|0)+' с (первая съёмка может занять до 10 с — камера подбирает качество)'),400);
 let j=null,err='';
 try{const ac=new AbortController(),to=setTimeout(()=>ac.abort(),60000);
  try{const r=await fetch('/shoot',{cache:'no-store',signal:ac.signal});j=await r.json()}finally{clearTimeout(to)}
 }catch(e){err=e.name==='AbortError'?'камера не ответила за 60 с':e.message}
 clearInterval(tk);
 if(!j||!j.ok){msg('Ошибка: '+(err||'камера не смогла снять кадр. Повторите или выберите качество «Высокое».'),1);b.disabled=false;busy=false;live();return}
 lastId=j.id;$('lp').style.display='';
 await openPhoto(j,'Готово (съёмка '+((Date.now()-t0)/1000).toFixed(1)+' с)');
 b.disabled=false;
}
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
async function trackAi(id){
 if(aiW)return;aiW=true;const t0=Date.now(),box=$('ar');box.style.display='block';
 try{for(;;){const s=await(await fetch('/ai',{cache:'no-store'})).json(),sec=(Date.now()-t0)/1000|0;
  if(s.s===1||s.s===2){const gl={1:'📷 Съёмка',2:'🔌 Соединение с Google',3:'⬆ Загрузка фото',4:'🤖 Модель думает'};box.textContent=(gl[s.g]||'⏳ Работаю')+'… '+sec+' с'+(s.m?'  ['+s.m+']':'')+(s.l?'\n'+s.l:'')}
  else if(s.s===3){box.textContent=s.t+(s.m?'\n\n— '+s.m+', '+(s.ms/1000).toFixed(1)+' с':'');lastAi=s.id;break}
  else if(s.s===4){box.textContent='⚠ Ошибка: '+s.e;lastAi=s.id;break}
  else{const st=await(await fetch('/status',{cache:'no-store'})).json();box.textContent='⚠ Задача пропала: камера, похоже, перезагрузилась во время запроса (причина последнего сброса: '+st.rr+'; работает '+st.uptime+' с). Частая причина — просадка питания ESP32-CAM при отправке по Wi-Fi: нужен блок питания 5 В / 2 А, короткий кабель, конденсатор 470 мкФ у модуля. Подробности — кнопка «Журнал ИИ».';lastAi=s.id;break}
  if(sec>170){box.textContent='⚠ Нет ответа почти 3 минуты. Нажмите «Журнал ИИ» — там видно, на каком шаге остановилось.';break}
  await sleep(900)}}catch(e){box.textContent='⚠ Нет связи с камерой'}
 aiW=false}
async function ask(reuse){
 const q=$('aq').value.trim(),box=$('ar');box.style.display='block';box.textContent='Отправляю…';
 try{const j=await(await fetch('/ask?p='+$('ap').value+(reuse?'&reuse=1':'')+(q?'&q='+encodeURIComponent(q):''),{cache:'no-store'})).json();
  if(!j.ok){box.textContent='⚠ '+(j.e==='NO KEY'?'сначала введите ключ Gemini (внизу страницы)':j.e==='BUSY'?'ИИ ещё работает над прошлым запросом':j.e==='NO PHOTO'?'фото ещё нет — нажмите «Снять и спросить»':j.e);return}
  lastAi=j.id;trackAi(j.id)}catch(e){box.textContent='⚠ Нет связи с камерой'}}
async function testAi(){const box=$('ar');box.style.display='block';box.textContent='Проверяю связь…';
 try{const j=await(await fetch('/aitest',{cache:'no-store'})).json();if(!j.ok){box.textContent='⚠ '+j.e;return}lastAi=j.id;trackAi(j.id)}catch(e){box.textContent='⚠ Нет связи с камерой'}}
async function showLog(){const box=$('ar');box.style.display='block';try{box.textContent=await(await fetch('/ailog',{cache:'no-store'})).text()}catch(e){box.textContent='⚠ Нет связи с камерой'}}
async function saveQ(){const q=$('aq').value.trim();await fetch('/aiq?t='+encodeURIComponent(q));msg(q?'Вопрос сохранён: на дисплее он в пункте CUSTOM':'Вопрос CUSTOM очищен')}
async function saveKey(){const k=$('kk').value.trim();try{const r=await(await fetch('/aikey?k='+encodeURIComponent(k))).json();msg(r.ok?'Ключ сохранён ✓':'Ключ не принят: '+r.e,!r.ok)}catch(e){msg('Нет связи с камерой',1)}$('kk').value=''}
function loadSrc(bm){src=document.createElement('canvas');src.width=bm.width;src.height=bm.height;src.getContext('2d').drawImage(bm,0,0);
 edited=false;corners=null;clearSel();$('P').style.display='flex';render();$('P').scrollIntoView({behavior:'smooth'})}
const resetImg=()=>bmp0&&loadSrc(bmp0);
const closeP=()=>{$('P').style.display='none'};
function rot(d){const c=document.createElement('canvas');c.width=src.height;c.height=src.width;const x=c.getContext('2d');
 x.translate(c.width/2,c.height/2);x.rotate(d*Math.PI/2);x.drawImage(src,-src.width/2,-src.height/2);src=c;edited=true;clearSel();render()}
function clearSel(){crop=null;$('sel').style.display='none';$('cb').disabled=true}
function applyCrop(){if(!crop)return;const c=document.createElement('canvas');c.width=crop.w;c.height=crop.h;
 c.getContext('2d').drawImage(src,crop.x,crop.y,crop.w,crop.h,0,0,crop.w,crop.h);src=c;edited=true;clearSel();render()}
const cv=$('cv'),sel=$('sel');let ds=null;
function startWarp(){clearSel();corners=[];cv.querySelectorAll('.dot').forEach(n=>n.remove());$('wb').classList.add('on');msg('Нажмите 4 угла листа по порядку: ↖ ↗ ↘ ↙')}
function addCorner(x,y,r){const k=src.width/r.width;corners.push([x*k,y*k]);
 const d=document.createElement('div');d.className='dot';d.textContent=corners.length;d.style.left=x+'px';d.style.top=y+'px';cv.appendChild(d);
 if(corners.length===4){const c=corners;corners=null;cv.querySelectorAll('.dot').forEach(n=>n.remove());$('wb').classList.remove('on');warp(c);msg('Перспектива выровнена')}}
cv.onpointerdown=e=>{const r=$('o').getBoundingClientRect(),x=e.clientX-r.left,y=e.clientY-r.top;
 if(corners){addCorner(x,y,r);return}
 ds={x,y};cv.setPointerCapture(e.pointerId);sel.style.display='none'};
cv.onpointermove=e=>{if(!ds)return;const r=$('o').getBoundingClientRect(),x=Math.max(0,Math.min(r.width,e.clientX-r.left)),y=Math.max(0,Math.min(r.height,e.clientY-r.top));
 const l=Math.min(ds.x,x),t=Math.min(ds.y,y),w=Math.abs(x-ds.x),h=Math.abs(y-ds.y);
 Object.assign(sel.style,{display:'block',left:l+'px',top:t+'px',width:w+'px',height:h+'px'});ds.r={l,t,w,h,rw:r.width}};
cv.onpointerup=()=>{if(ds&&ds.r&&ds.r.w>20&&ds.r.h>20){const k=src.width/ds.r.rw;
 crop={x:Math.round(ds.r.l*k),y:Math.round(ds.r.t*k),w:Math.round(ds.r.w*k),h:Math.round(ds.r.h*k)};$('cb').disabled=false}else clearSel();ds=null};
document.querySelectorAll('.tab').forEach(b=>b.onclick=()=>{mode=b.dataset.m;document.querySelectorAll('.tab').forEach(x=>x.classList.toggle('on',x===b));render()});
['sk','ct','th','dn'].forEach(i=>$(i).oninput=()=>{clearTimeout(tm);tm=setTimeout(render,120)});
$('up').onchange=()=>render();
function mx(a,w,h,r){const t=new Float32Array(w*h),o=new Float32Array(w*h);
 for(let y=0;y<h;y++)for(let x=0;x<w;x++){let m=0;for(let i=Math.max(0,x-r);i<=Math.min(w-1,x+r);i++)m=Math.max(m,a[y*w+i]);t[y*w+x]=m}
 for(let y=0;y<h;y++)for(let x=0;x<w;x++){let m=0;for(let i=Math.max(0,y-r);i<=Math.min(h-1,y+r);i++)m=Math.max(m,t[i*w+x]);o[y*w+x]=m}
 return o}
function bx(a,w,h,r){const t=new Float32Array(w*h),o=new Float32Array(w*h);
 for(let y=0;y<h;y++)for(let x=0;x<w;x++){let s=0,c=0;for(let i=Math.max(0,x-r);i<=Math.min(w-1,x+r);i++){s+=a[y*w+i];c++}t[y*w+x]=s/c}
 for(let y=0;y<h;y++)for(let x=0;x<w;x++){let s=0,c=0;for(let i=Math.max(0,y-r);i<=Math.min(h-1,y+r);i++){s+=t[i*w+x];c++}o[y*w+x]=s/c}
 return o}
function blur3(a,w,h){const t=new Float32Array(w*h),o=new Float32Array(w*h);
 for(let y=0;y<h;y++){const r=y*w;for(let x=0;x<w;x++)t[r+x]=(a[r+Math.max(0,x-1)]+a[r+x]+a[r+Math.min(w-1,x+1)])/3}
 for(let y=0;y<h;y++){const u=Math.max(0,y-1)*w,m=y*w,l=Math.min(h-1,y+1)*w;for(let x=0;x<w;x++)o[m+x]=(t[u+x]+t[m+x]+t[l+x])/3}
 return o}
function bgEst(g,w,h){
 const f=8,sw=Math.ceil(w/f),sh=Math.ceil(h/f);let a=new Float32Array(sw*sh);
 for(let y=0;y<sh;y++)for(let x=0;x<sw;x++){let t=0,c=0;const y1=Math.min(h,y*f+f),x1=Math.min(w,x*f+f);
  for(let yy=y*f;yy<y1;yy++){const o=yy*w;for(let xx=x*f;xx<x1;xx++){t+=g[o+xx];c++}}a[y*sw+x]=t/c}
 a=bx(bx(mx(a,sw,sh,3),sw,sh,3),sw,sh,3);
 const bg=new Float32Array(w*h);
 for(let y=0;y<h;y++){const fy=Math.max(0,Math.min(sh-1,(y+.5)/f-.5)),y0=Math.floor(fy),y1=Math.min(sh-1,y0+1),ty=fy-y0;
  for(let x=0;x<w;x++){const fx=Math.max(0,Math.min(sw-1,(x+.5)/f-.5)),x0=Math.floor(fx),x1=Math.min(sw-1,x0+1),tx=fx-x0;
   bg[y*w+x]=(a[y0*sw+x0]*(1-tx)+a[y0*sw+x1]*tx)*(1-ty)+(a[y1*sw+x0]*(1-tx)+a[y1*sw+x1]*tx)*ty}}
 return bg}
function scaleTo(c,w2,h2){const o=document.createElement('canvas');o.width=w2;o.height=h2;const x=o.getContext('2d');
 x.imageSmoothingEnabled=true;x.imageSmoothingQuality='high';x.drawImage(c,0,0,w2,h2);return o}
function solve(A,B){const n=8;for(let i=0;i<n;i++){let m=i;for(let r=i+1;r<n;r++)if(Math.abs(A[r][i])>Math.abs(A[m][i]))m=r;
 [A[i],A[m]]=[A[m],A[i]];[B[i],B[m]]=[B[m],B[i]];
 for(let r=i+1;r<n;r++){const f=A[r][i]/A[i][i];for(let c=i;c<n;c++)A[r][c]-=f*A[i][c];B[r]-=f*B[i]}}
 const x=new Array(n).fill(0);for(let i=n-1;i>=0;i--){let s=B[i];for(let c=i+1;c<n;c++)s-=A[i][c]*x[c];x[i]=s/A[i][i]}return x}
function warp(c){
 const dd=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1]);
 let W=Math.round(Math.max(dd(c[0],c[1]),dd(c[3],c[2]))),H=Math.round(Math.max(dd(c[0],c[3]),dd(c[1],c[2])));
 const k=Math.min(1,Math.sqrt(6e6/(W*H)));W=Math.max(16,Math.round(W*k));H=Math.max(16,Math.round(H*k));
 const U=[[0,0],[W,0],[W,H],[0,H]],A=[],B=[];
 for(let i=0;i<4;i++){const u=U[i][0],v=U[i][1],x=c[i][0],y=c[i][1];A.push([u,v,1,0,0,0,-u*x,-v*x]);B.push(x);A.push([0,0,0,u,v,1,-u*y,-v*y]);B.push(y)}
 const h=solve(A,B),sw=src.width,sh=src.height,sd=src.getContext('2d').getImageData(0,0,sw,sh).data;
 const out=document.createElement('canvas');out.width=W;out.height=H;const ox=out.getContext('2d'),od=ox.createImageData(W,H),o=od.data;
 for(let v=0;v<H;v++)for(let u=0;u<W;u++){
  const z=h[6]*u+h[7]*v+1,x=(h[0]*u+h[1]*v+h[2])/z,y=(h[3]*u+h[4]*v+h[5])/z,x0=Math.floor(x),y0=Math.floor(y),i=(v*W+u)*4;
  if(!(x0>=0&&y0>=0&&x0<sw-1&&y0<sh-1)){o[i]=o[i+1]=o[i+2]=255;o[i+3]=255;continue}
  const fx=x-x0,fy=y-y0,p=(y0*sw+x0)*4,q=p+sw*4;
  for(let ch=0;ch<3;ch++)o[i+ch]=(sd[p+ch]*(1-fx)+sd[p+4+ch]*fx)*(1-fy)+(sd[q+ch]*(1-fx)+sd[q+4+ch]*fx)*fy;
  o[i+3]=255}
 ox.putImageData(od,0,0);src=out;edited=true;render()}
function render(){
 const w=src.width,h=src.height,o=$('o');
 $('thl').style.display=mode==='bw'?'':'none';
 if(mode==='orig'){o.width=w;o.height=h;o.getContext('2d').drawImage(src,0,0);return}
 const im=src.getContext('2d').getImageData(0,0,w,h),d=im.data,n=w*h;
 const g=new Uint8ClampedArray(n);for(let i=0;i<n;i++)g[i]=(d[4*i]*77+d[4*i+1]*150+d[4*i+2]*29)>>8;
 const bg=bgEst(g,w,h),f=new Float32Array(n);
 for(let i=0;i<n;i++)f[i]=Math.min(255,g[i]*255/Math.max(bg[i],1));
 const nt=+$('dn').value,k=$('sk').value/10,bl=blur3(f,w,h),fd=new Float32Array(n);
 for(let i=0;i<n;i++)fd[i]=Math.abs(f[i]-bl[i])<nt?bl[i]:f[i];          // шум: в ровных местах заменяем средним, края не трогаем
 const b2=blur3(fd,w,h),s=new Float32Array(n);
 for(let i=0;i<n;i++){const v=fd[i]+k*(fd[i]-b2[i]);s[i]=v<0?0:v>255?255:v}
 const gm=1+$('ct').value/50,lut=new Uint8ClampedArray(256);for(let i=0;i<256;i++)lut[i]=255*Math.pow(i/255,gm);
 const q=v=>v<0?0:v>255?255:v|0;
 if(mode==='color'){for(let i=0;i<n;i++){const sc=255/Math.max(bg[i],1),e=s[i]-f[i];
  d[4*i]=lut[q(d[4*i]*sc+e)];d[4*i+1]=lut[q(d[4*i+1]*sc+e)];d[4*i+2]=lut[q(d[4*i+2]*sc+e)]}}
 else if(mode==='scan'){for(let i=0;i<n;i++)d[4*i]=d[4*i+1]=d[4*i+2]=lut[q(s[i])]}
 else{for(let i=0;i<n;i++)d[4*i]=d[4*i+1]=d[4*i+2]=q(s[i])}
 const t=document.createElement('canvas');t.width=w;t.height=h;t.getContext('2d').putImageData(im,0,0);
 let c=$('up').checked?scaleTo(t,w*2,h*2):t;                          // ×2 до порога: края букв получаются ровнее
 if(mode==='bw'){const cx=c.getContext('2d'),id=cx.getImageData(0,0,c.width,c.height),dd=id.data,T=+$('th').value;
  for(let i=0;i<dd.length;i+=4)dd[i]=dd[i+1]=dd[i+2]=dd[i]<T?0:255;cx.putImageData(id,0,0)}
 o.width=c.width;o.height=c.height;o.getContext('2d').drawImage(c,0,0)}
const stamp=()=>{const d=new Date(),p=n=>String(n).padStart(2,'0');return'doc_'+d.getFullYear()+p(d.getMonth()+1)+p(d.getDate())+'_'+p(d.getHours())+p(d.getMinutes())+p(d.getSeconds())};
function save(b,n){const a=document.createElement('a');a.href=URL.createObjectURL(b);a.download=n;document.body.appendChild(a);a.click();
 setTimeout(()=>{URL.revokeObjectURL(a.href);a.remove()},5000);msg('Скачивание запущено: '+n+' ('+(b.size/1024|0)+' КБ). Файл появится в папке «Загрузки».')}
const jpgBlob=()=>new Promise(r=>$('o').toBlob(r,'image/jpeg',.95));
async function dlJpg(){const raw=mode==='orig'&&!edited;save(raw?origBlob:await jpgBlob(),stamp()+(raw?'_orig':'_'+mode)+'.jpg')}
const dlOrig=()=>origBlob&&save(origBlob,stamp()+'_orig.jpg');
async function addPage(){const b=await jpgBlob();pages.push({u:new Uint8Array(await b.arrayBuffer()),w:$('o').width,h:$('o').height});upd();msg('Страница '+pages.length+' добавлена в PDF')}
function upd(){$('pdfb').textContent='⬇ PDF ('+pages.length+')';$('pdfb').disabled=!pages.length}
function makePdf(P){const e=new TextEncoder(),parts=[],xr=[];let off=0;
 const add=x=>{const b=typeof x==='string'?e.encode(x):x;parts.push(b);off+=b.length};
 const ob=(n,s)=>{xr[n]=off;add(s)};
 add('%PDF-1.4\n');ob(1,'1 0 obj\n<</Type/Catalog/Pages 2 0 R>>\nendobj\n');
 ob(2,'2 0 obj\n<</Type/Pages/Kids['+P.map((_,i)=>(3+i*3)+' 0 R').join(' ')+']/Count '+P.length+'>>\nendobj\n');
 P.forEach((p,i)=>{const a=3+i*3,c=a+1,m=a+2,pw=595,ph=Math.round(595*p.h/p.w),cs='q '+pw+' 0 0 '+ph+' 0 0 cm /Im0 Do Q';
  ob(a,a+' 0 obj\n<</Type/Page/Parent 2 0 R/MediaBox[0 0 '+pw+' '+ph+']/Resources<</XObject<</Im0 '+m+' 0 R>>>>/Contents '+c+' 0 R>>\nendobj\n');
  ob(c,c+' 0 obj\n<</Length '+cs.length+'>>\nstream\n'+cs+'\nendstream\nendobj\n');
  xr[m]=off;add(m+' 0 obj\n<</Type/XObject/Subtype/Image/Width '+p.w+'/Height '+p.h+'/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode/Length '+p.u.length+'>>\nstream\n');
  add(p.u);add('\nendstream\nendobj\n')});
 const nn=2+P.length*3,xo=off;let t='xref\n0 '+(nn+1)+'\n0000000000 65535 f \n';
 for(let i=1;i<=nn;i++)t+=String(xr[i]).padStart(10,'0')+' 00000 n \n';
 add(t+'trailer\n<</Size '+(nn+1)+'/Root 1 0 R>>\nstartxref\n'+xo+'\n%%EOF');
 return new Blob(parts,{type:'application/pdf'})}
const dlPdf=()=>pages.length&&save(makePdf(pages),stamp()+'.pdf');
</script></body></html>)HTML";

static esp_err_t indexHandler(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, INDEX_HTML, strlen(INDEX_HTML));
}

static bool startOne(httpd_handle_t* h, httpd_config_t* cfg, const httpd_uri_t* uris, int n, const char* name) {
  for (int t = 0; t < 3; t++) {
    esp_err_t e = httpd_start(h, cfg);
    if (e == ESP_OK) {
      for (int i = 0; i < n; i++) httpd_register_uri_handler(*h, &uris[i]);
      Serial.printf("HTTP %-7s :%d  OK\n", name, cfg->server_port);
      return true;
    }
    Serial.printf("HTTP %-7s :%d  FAILED (%s), free internal heap %u\n", name, cfg->server_port, esp_err_to_name(e),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    *h = NULL; delay(300);
  }
  return false;
}

// Серверы видео (81) и дисплея (82): вынесены в функцию, чтобы их можно было остановить на время TLS и поднять заново.
static void startAuxServers() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.lru_purge_enable = true; cfg.send_wait_timeout = 20; cfg.recv_wait_timeout = 20;
  cfg.server_port = 81; cfg.ctrl_port = 32768 + 1; cfg.max_open_sockets = 2; cfg.stack_size = 5120;
  const httpd_uri_t st[] = {{"/stream", HTTP_GET, streamHandler, NULL}};
  if (!srvStream) startOne(&srvStream, &cfg, st, 1, "stream");

  cfg.server_port = 82; cfg.ctrl_port = 32768 + 2; cfg.max_open_sockets = 2; cfg.stack_size = 8192;
  cfg.send_wait_timeout = 3; cfg.recv_wait_timeout = 5;     // кадры крошечные; если дисплей пропал, поток быстро освободится
  const httpd_uri_t od[] = {{"/oledstream", HTTP_GET, oledStreamHandler, NULL}, {"/oled", HTTP_GET, oledHandler, NULL},
                            {"/shoot", HTTP_GET, shootHandler, NULL}};
  if (!srvOled) startOne(&srvOled, &cfg, od, 3, "display");
}

// три независимых сервера = три потока: пульт (80), видео (81), дисплей (82).
// Длинная передача фото больше не блокирует ни стрим, ни дисплей. Возвращает true, если поднялся пульт.
static bool startServers() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = 80; cfg.max_uri_handlers = 22; cfg.stack_size = 8192; cfg.lru_purge_enable = true;
  cfg.max_uri_len = 1100; cfg.max_req_hdr_len = 1024;      // вопрос к ИИ по-русски в адресе занимает много байт
  cfg.max_open_sockets = 4;
  cfg.send_wait_timeout = 20; cfg.recv_wait_timeout = 20;   // большой JPEG по слабому WiFi: 5 с по умолчанию мало
  const httpd_uri_t U[] = {
    {"/", HTTP_GET, indexHandler, NULL}, {"/shoot", HTTP_GET, shootHandler, NULL},
    {"/photo", HTTP_GET, photoHandler, NULL}, {"/capture", HTTP_GET, captureHandler, NULL},
    {"/jpg", HTTP_GET, jpgHandler, NULL},
    {"/status", HTTP_GET, statusHandler, NULL}, {"/control", HTTP_GET, controlHandler, NULL},
    {"/ask", HTTP_GET, askHandler, NULL}, {"/aistate", HTTP_GET, aiStateHandler, NULL}, {"/aitext", HTTP_GET, aiTextHandler, NULL},
    {"/ai", HTTP_GET, aiFullHandler, NULL}, {"/aikey", HTTP_GET, aiKeyHandler, NULL}, {"/aiq", HTTP_GET, aiQHandler, NULL}, {"/aitest", HTTP_GET, aiTestHandler, NULL}, {"/ailog", HTTP_GET, aiLogHandler, NULL}, {"/aimode", HTTP_GET, aiModeHandler, NULL}
  };
  bool mainOk = startOne(&srvMain, &cfg, U, sizeof(U) / sizeof(U[0]), "panel");

  startAuxServers();
  return mainOk;
}

// ================= WIFI =================
static void wifiStart() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20);   // 20 МГц: стабильнее с точкой доступа телефона
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);                    // для стрима нужен максимум скорости
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(200);
  if (WiFi.status() != WL_CONNECTED) {     // дом. сети нет -> своя точка, но поиск сети продолжается
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(AP_SSID, AP_PASS);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.printf("AP mode: %s  http://%s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  } else {
    Serial.printf("WiFi OK: http://%s\n", WiFi.localIP().toString().c_str());
  }
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  rstName = resetName(esp_reset_reason());
  Serial.printf("reset reason: %s\n", rstName);
  pinMode(FLASH_PIN, OUTPUT); digitalWrite(FLASH_PIN, LOW);
  loadCfg();
  camMtx = xSemaphoreCreateMutex();
  if (!camInit()) { Serial.println("CAMERA INIT FAILED -> restart"); delay(3000); ESP.restart(); }
  Serial.printf("Sensor PID 0x%X, max %dx%d\n", sensorPid, maxW, maxH);
  frMtx = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(grabTask, "grab", 4096, NULL, 5, NULL, 1);
  Serial.printf("boot: free internal heap %u, psram %u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
  wifiStart();
  Serial.printf("after WiFi: free internal heap %u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  if (!startServers()) { Serial.println("PANEL SERVER FAILED -> restart in 3 s"); delay(3000); ESP.restart(); }
  aiKey = AI_KEY_DEFAULT; { String k = prefs.getString("aik", ""); if (k.length()) aiKey = k; }
  aiCustom = prefs.getString("aiq", "");
  aiSmart = prefs.getUChar("ais", 0) != 0;
  aiText = (char*)ps_malloc(AI_TEXT_MAX + 8); if (aiText) aiText[0] = 0;
  Serial.printf("AI: key %s, lwip sockets %d\n", aiKey.length() ? "set" : "NOT SET (enter it on the web page)", (int)CONFIG_LWIP_MAX_SOCKETS);
  oledAlloc();                       // только теперь, из того что осталось (иначе серверам не хватает памяти)
  Serial.printf("READY: panel http://%s  | free internal heap %u, psram %u\n",
                WiFi.getMode() == WIFI_STA ? WiFi.localIP().toString().c_str() : WiFi.softAPIP().toString().c_str(),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)ESP.getFreePsram());
}

// Сообщить приложению Cyberdeck Bridge на телефоне (шлюз = точка доступа) адрес камеры: по нему дисплей находит камеру
// без mDNS, который на точках доступа телефонов часто не работает. Короткое соединение раз в минуту; не отвечает — молча пропускаем.
static void phoneHello() {
  IPAddress gw = WiFi.gatewayIP();
  if (gw[0] == 0) return;
  WiFiClient c;
  if (!c.connect(gw, 8765, 300)) return;
  c.print(String("GET /hello?role=cam&ip=") + WiFi.localIP().toString() + " HTTP/1.1\r\nHost: bridge\r\nConnection: close\r\n\r\n");
  uint32_t t0 = millis();
  while (!c.available() && c.connected() && millis() - t0 < 300) delay(5);
  c.stop();
}

void loop() {
  static uint32_t lostAt = 0, helloAt = 0;
  static uint8_t okCnt = 0;
  delay(5000);
  if (WiFi.status() == WL_CONNECTED) {
    lostAt = 0;
    // Сервер видео/дисплея (порты 81/82) не поднялся при старте или не вернулся после запроса к ИИ: поднять снова.
    // Без него дисплей видит камеру в сети, но поток не открывается — вечный NO SIGNAL.
    if ((!srvStream || !srvOled) && !aiAuxStopped && !aiBusy) { Serial.println("видео/дисплей: сервер не работает -> перезапуск"); startAuxServers(); }
    // Сеть (точка доступа телефона) появилась уже после загрузки: резервная точка больше не нужна. Режим AP+STA делит один радиоканал
    // на два и заметно режет скорость и стабильность видео — возвращаемся в обычный режим клиента.
    if (WiFi.getMode() == WIFI_AP_STA) {
      if (++okCnt >= 2) {
        okCnt = 0;
        WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA);
        MDNS.end(); if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
      }
    } else okCnt = 0;
    if (!helloAt || millis() - helloAt > 60000UL) { helloAt = millis(); phoneHello(); }
    return;
  }
  if (!lostAt) lostAt = millis();
  helloAt = 0;
  WiFi.reconnect();
  if (millis() - lostAt > 10UL * 60UL * 1000UL && WiFi.getMode() == WIFI_STA) ESP.restart();  // 10 мин без сети
}
