// OV5640Fixed - an ESP32-CAM (AI-Thinker layout) with an OV5640, set up with ov5640_fix.h.
//
//   http://<ip>/            page with the live picture
//   http://<ip>/jpg         one JPEG
//   http://<ip>:81/stream   MJPEG stream
//   http://<ip>/status      JSON: size, gain, exposure, white-balance gains, sensor frame rate, dark level
//   http://<ip>/set?fs=11&q=10&fps=23&wbr=88&wbb=82&wbh=125&wb=1&analog=1&lowpower=1&gainlimit=248
//                           &vflip=0&hmirror=0&ae_level=0      (any subset; nothing is stored)
//   http://<ip>/reg?a=0x3036&n=4          read sensor registers (up to 32)
//   http://<ip>/reg?a=0x3036&v=0x60       write one (optional &m=<mask>)
//
// Board: "AI Thinker ESP32-CAM". With PSRAM: three buffers, sizes up to 1600x1200. Without: one buffer in
// internal RAM, sizes up to 800x600.
#include <WiFi.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include <ov5640_fix.h>

#ifndef WIFI_SSID
#define WIFI_SSID "your-network"
#define WIFI_PASS "your-password"
#endif

OV5640Fix fix;
static SemaphoreHandle_t bus;            // one lock around every sensor register access
static framesize_t fs_now = FRAMESIZE_SVGA, fs_max = FRAMESIZE_UXGA;
static int quality = 10;

static camera_config_t config(bool psram) {
  camera_config_t c = {};
  c.pin_pwdn = 32; c.pin_reset = -1; c.pin_xclk = 0;
  c.pin_sccb_sda = 26; c.pin_sccb_scl = 27;
  c.pin_d7 = 35; c.pin_d6 = 34; c.pin_d5 = 39; c.pin_d4 = 36;
  c.pin_d3 = 21; c.pin_d2 = 19; c.pin_d1 = 18; c.pin_d0 = 5;
  c.pin_vsync = 25; c.pin_href = 23; c.pin_pclk = 22;
  c.ledc_timer = LEDC_TIMER_0; c.ledc_channel = LEDC_CHANNEL_0;
  c.pixel_format = PIXFORMAT_JPEG;
  c.jpeg_quality = quality;
  c.frame_size = psram ? FRAMESIZE_UXGA : FRAMESIZE_VGA;   // sets the buffer size: width * height / 5 bytes
  c.fb_count = psram ? 3 : 1;
  c.fb_location = psram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  c.grab_mode = psram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;
  return c;
}

static bool arg(httpd_req_t *r, const char *key, long &out) {
  char q[160], v[16];
  if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, key, v, sizeof v) != ESP_OK) return false;
  out = strtol(v, NULL, 0);
  return true;
}

static esp_err_t h_jpg(httpd_req_t *r) {
  camera_fb_t *f = esp_camera_fb_get();
  if (!f) return httpd_resp_send_500(r);
  httpd_resp_set_type(r, "image/jpeg");
  esp_err_t e = httpd_resp_send(r, (const char *)f->buf, f->len);
  esp_camera_fb_return(f);
  return e;
}

static esp_err_t h_stream(httpd_req_t *r) {
  httpd_resp_set_type(r, "multipart/x-mixed-replace;boundary=frame");
  char head[80];
  for (;;) {
    camera_fb_t *f = esp_camera_fb_get();
    if (!f) return ESP_FAIL;
    int n = snprintf(head, sizeof head, "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)f->len);
    esp_err_t e = httpd_resp_send_chunk(r, head, n);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, (const char *)f->buf, f->len);
    if (e == ESP_OK) e = httpd_resp_send_chunk(r, "\r\n", 2);
    esp_camera_fb_return(f);
    if (e != ESP_OK) return e;
  }
}

static esp_err_t h_status(httpd_req_t *r) {
  char o[400];
  sensor_t *s = esp_camera_sensor_get();
  xSemaphoreTake(bus, portMAX_DELAY);
  int n = snprintf(o, sizeof o,
                   "{\"sensor\":\"%s\",\"psram\":%d,\"fs\":%d,\"w\":%d,\"h\":%d,\"q\":%d,\"gain\":%d,\"exp\":%d,\"dark\":%d,"
                   "\"sensor_fps\":%.1f,\"fps_target\":%d,\"wb\":%d,\"wbr\":%d,\"wbb\":%d,\"wbh\":%d,\"wb_r\":%.2f,\"wb_b\":%.2f,"
                   "\"analog\":%d,\"lowpower\":%d,\"vflip\":%d,\"hmirror\":%d,\"rssi\":%d}",
                   fix.present ? "OV5640" : "other", (int)psramFound(), (int)fs_now, resolution[fs_now].width, resolution[fs_now].height,
                   quality, fix.gain(), fix.exposure(), fix.darkLevel(), fix.sensor_fps, fix.fps, (int)fix.wb_follow, fix.wb_r,
                   fix.wb_b, fix.wb_headroom, fix.gain_r, fix.gain_b, (int)fix.analog, (int)fix.low_power,
                   s ? (int)s->status.vflip : 0, s ? (int)s->status.hmirror : 0, (int)WiFi.RSSI());
  xSemaphoreGive(bus);
  httpd_resp_set_type(r, "application/json");
  return httpd_resp_send(r, o, n);
}

static esp_err_t h_set(httpd_req_t *r) {
  long v; bool redo = false;
  sensor_t *s = esp_camera_sensor_get();
  xSemaphoreTake(bus, portMAX_DELAY);
  if (arg(r, "fs", v)) {
    if (v < 0 || v > fs_max) { xSemaphoreGive(bus); httpd_resp_set_status(r, "400 Bad Request"); return httpd_resp_send(r, "size not available", HTTPD_RESP_USE_STRLEN); }
    fs_now = (framesize_t)v; redo = true;
  }
  if (arg(r, "fps", v)) { fix.fps = constrain((int)v, 0, 60); redo = true; }
  if (arg(r, "analog", v)) { fix.analog = v; redo = true; }
  if (arg(r, "lowpower", v)) { fix.low_power = v; redo = true; }
  if (redo) fix.setFrameSize(fs_now);
  if (arg(r, "q", v)) { quality = constrain((int)v, 4, 63); s->set_quality(s, quality); }
  if (arg(r, "wb", v)) fix.wb_follow = v;
  if (arg(r, "wbr", v)) fix.wb_r = constrain((int)v, 50, 200);
  if (arg(r, "wbb", v)) fix.wb_b = constrain((int)v, 50, 200);
  if (arg(r, "wbh", v)) fix.wb_headroom = constrain((int)v, 100, 200);
  if (arg(r, "gainlimit", v)) fix.setGainLimit(v);
  if (arg(r, "vflip", v)) s->set_vflip(s, v);       // costs half the frame rate and misleads the white balance
  if (arg(r, "hmirror", v)) s->set_hmirror(s, v);   // at binned sizes: turn the picture in the receiver instead
  if (arg(r, "ae_level", v)) s->set_ae_level(s, constrain((int)v, -5, 5));
  xSemaphoreGive(bus);
  return h_status(r);
}

static esp_err_t h_reg(httpd_req_t *r) {
  long a, v, m = 0xff, n = 1; char o[160]; int k = 0;
  sensor_t *s = esp_camera_sensor_get();
  if (!s || !arg(r, "a", a)) return httpd_resp_send(r, "?", 1);
  xSemaphoreTake(bus, portMAX_DELAY);
  if (arg(r, "v", v)) { arg(r, "m", m); s->set_reg(s, a, m, v); }
  if (arg(r, "n", n)) n = constrain((int)n, 1, 32);
  for (int i = 0; i < n; i++) k += snprintf(o + k, sizeof o - k, "%02x ", s->get_reg(s, a + i, 0xff) & 0xff);
  xSemaphoreGive(bus);
  return httpd_resp_send(r, o, k);
}

static esp_err_t h_page(httpd_req_t *r) {
  static const char page[] =
    "<!doctype html><meta name=viewport content='width=device-width'><body style='margin:0;background:#111;color:#ccc;font:14px monospace'>"
    "<img id=i style='width:100%'><pre id=s></pre><script>i.src='http://'+location.hostname+':81/stream';"
    "setInterval(()=>fetch('/status').then(r=>r.text()).then(t=>s.textContent=t),2000)</script>";
  httpd_resp_set_type(r, "text/html");
  return httpd_resp_send(r, page, sizeof page - 1);
}

static void serve() {
  httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
  httpd_handle_t h = NULL;
  if (httpd_start(&h, &hc) == ESP_OK) {
    static const httpd_uri_t u[] = {{"/", HTTP_GET, h_page, NULL}, {"/jpg", HTTP_GET, h_jpg, NULL}, {"/status", HTTP_GET, h_status, NULL},
                                    {"/set", HTTP_GET, h_set, NULL}, {"/reg", HTTP_GET, h_reg, NULL}};
    for (auto &x : u) httpd_register_uri_handler(h, &x);
  }
  hc.server_port = 81; hc.ctrl_port += 1;
  httpd_handle_t hs = NULL;
  if (httpd_start(&hs, &hc) == ESP_OK) {
    static const httpd_uri_t u = {"/stream", HTTP_GET, h_stream, NULL};
    httpd_register_uri_handler(hs, &u);
  }
}

void setup() {
  Serial.begin(115200);
  bus = xSemaphoreCreateMutex();
  bool psram = psramFound();
  if (!psram) { fs_max = FRAMESIZE_SVGA; }

  // The trim is the fit for ONE module (an autofocus OV5640 from an ESP32-CAM kit) under overcast daylight.
  // Start with 100 / 100 and run tools/wb_fit.py on a sheet of white paper for yours.
  fix.wb_r = 88; fix.wb_b = 82;
  fix.fps = 23;                      // 800x600: 23 frames a second is clean; the driver's own timing gives 22

  camera_config_t c = config(psram);
  esp_err_t e = fix.begin(c);        // instead of esp_camera_init(&c)
  if (e != ESP_OK) { Serial.printf("camera failed: 0x%x\n", e); return; }
  fix.setFrameSize(fs_now);          // instead of sensor->set_framesize()
  sensor_t *s = esp_camera_sensor_get();
  s->set_hmirror(s, 0); s->set_vflip(s, 0);   // a defined orientation; flip is better done in the receiver
  Serial.printf("sensor %s, PSRAM %d, %.1f frames a second by the registers\n", fix.present ? "OV5640" : "other", (int)psram, fix.sensor_fps);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) { delay(300); Serial.print('.'); }
  Serial.printf("\nhttp://%s/\n", WiFi.localIP().toString().c_str());
  serve();
}

void loop() {
  xSemaphoreTake(bus, portMAX_DELAY);
  fix.poll();                        // white balance and exposure target, twice a second
  xSemaphoreGive(bus);
  delay(100);
}
