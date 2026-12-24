// ov5640_fix.h - set-up fixes for the OV5640 on an ESP32-CAM with Espressif's esp32-camera driver.
// Header-only. Every value in here was measured on real hardware; see docs/FINDINGS.md for the numbers,
// and README.md for what was NOT checked. Tested with the driver bundled in Arduino core esp32 3.3.12.
//
// Use:
//   OV5640Fix fix;                       // one object for the one sensor
//   fix.wb_r = 88; fix.wb_b = 82;        // white-balance trim for your module (see tools/wb_fit.py)
//   fix.begin(config);                   // instead of esp_camera_init(&config)
//   fix.setFrameSize(FRAMESIZE_SVGA);    // instead of sensor->set_framesize()
//   ... and in your main loop:  fix.poll();
//
// All calls talk to the sensor over its control bus. The driver does not serialise that bus, so call them
// from one task, or hold one lock of your own around them and around every other sensor_t call.
//
// With another sensor (OV2640, OV3660) every call is a plain pass-through and changes nothing.
//
// SPDX-License-Identifier: MIT
#pragma once
#include <math.h>
#include <stdlib.h>
#include "esp_camera.h"
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

class OV5640Fix {
 public:
  // ---- settings (change before begin(), or any time; then call apply() or wait for poll()) ----

  // Sensor clock. 24 MHz gave 22-24 corrupt JPEGs out of 25 with this driver; 22 MHz and below gave none.
  int xclk_hz = 20000000;
  // Camera supply switch of the AI-Thinker layout (low = on). -1: the pin is not touched.
  int power_pin = 32;
  // Half the clock-generator multiplier with half the system divider (same output clocks) and 1x pad drive.
  // A third less sensor current and about 19x less dark current than the driver's values.
  bool low_power = true;
  // OmniVision's reference values for the analog block, which the driver never writes. Removes the purple
  // haze over the picture centre at high gain.
  bool analog = true;
  // Shortest line (0x380C/D) for binned sizes. The driver's 2060 loses the colour; 2064 is the measured edge.
  int min_line = 2100;
  // Frame rate the sensor should run at, 0 = leave the driver's timing. Sets the clock multiplier just high
  // enough (50..100; from 108 on nearly every JPEG is corrupt). Needs low_power.
  int fps = 0;
  // White balance. With wb_follow the sensor's own estimate is read twice a second, scaled by wb_r / wb_b
  // percent and written back as manual gains, with wb_headroom percent as the smallest of the three gains.
  // 100 / 100 keeps the sensor's colours and only adds the headroom. wb_follow = false leaves the sensor's
  // automatic white balance alone.
  bool wb_follow = true;
  int wb_r = 100, wb_b = 100;
  int wb_headroom = 125;

  // ---- state, read-only ----
  bool present = false;        // an OV5640 was found
  float sensor_fps = 0;        // what the timing registers work out to
  float gain_r = 0, gain_b = 0;  // white-balance gains in force, relative to green
  int retries = 0;             // failed probes during begin()

  // Start the camera. Replaces esp_camera_init(): keeps the supply on, starts the sensor clock before the
  // probe and repeats the probe up to three times (the driver's own 10 ms power pulse made the OV5640 probe
  // fail on some boots). Sets pin_pwdn = -1 and the clock to xclk_hz in the config it is given.
  esp_err_t begin(camera_config_t &c) {
    if (power_pin >= 0) {
      gpio_reset_pin((gpio_num_t)power_pin);
      gpio_set_direction((gpio_num_t)power_pin, GPIO_MODE_OUTPUT);
      gpio_set_level((gpio_num_t)power_pin, 0);
      c.pin_pwdn = -1;
    }
    c.xclk_freq_hz = xclk_hz;
    esp_err_t e = ESP_FAIL;
    for (int k = 0; k < 3 && e != ESP_OK; k++) {
      xclkOn(c);
      vTaskDelay(pdMS_TO_TICKS(k ? 300 : 60));
      e = esp_camera_init(&c);
      if (e != ESP_OK) retries++;
    }
    if (e != ESP_OK) return e;
    s_ = esp_camera_sensor_get();
    present = s_ && s_->id.PID == OV5640_PID;
    manual_ = drive_low_ = false; pg_ = 0x400; gain_r = gain_b = 0;
    apply();
    return e;
  }

  // Use this instead of sensor->set_framesize(): the driver rewrites clock, line length and readout
  // registers on every size change, so the fixes go on again afterwards.
  int setFrameSize(framesize_t f) {
    if (!s_) s_ = esp_camera_sensor_get();
    if (!s_) return -1;
    int r = s_->set_framesize(s_, f);
    apply();
    return r;
  }

  // Put the fixes on again. Needed after anything that makes the driver rewrite its tables:
  // set_framesize(), set_pixformat(), a sensor reset.
  void apply() {
    if (!ok()) return;
    lineLength();
    analogBlock();
    clocks();
    // Black level: by default the sensor re-measures it only when the gain changes. With the gain pegged at
    // its limit a wrong value then stays (picture almost black until a restart). Bit 1: every frame.
    s_->set_reg(s_, 0x4005, 0x02, 0x02);
  }

  // Call about twice a second or more often (it limits itself to one run per 500 ms).
  void poll() {
    if (!ok() || esp_timer_get_time() - last_poll_ < 500000) return;
    last_poll_ = esp_timer_get_time();
    if (!wb_follow) {
      if (manual_ || (s_->get_reg(s_, 0x3406, 0x01) & 1)) s_->set_reg(s_, 0x3406, 0x01, 0x00);
      manual_ = false; gain_r = gain_b = 0; pg_ = 0x400;
    } else {
      // The sensor keeps updating its estimate (0x519F-0x51A4) while manual gains are in force.
      int r = ((s_->get_reg(s_, 0x519F, 0xff) & 0x0f) << 8) | (s_->get_reg(s_, 0x51A0, 0xff) & 0xff);
      int g = ((s_->get_reg(s_, 0x51A1, 0xff) & 0x0f) << 8) | (s_->get_reg(s_, 0x51A2, 0xff) & 0xff);
      int b = ((s_->get_reg(s_, 0x51A3, 0xff) & 0x0f) << 8) | (s_->get_reg(s_, 0x51A4, 0xff) & 0xff);
      if (r && g && b) {
        float fr = (float)r / g * wb_r / 100.0f, fb = (float)b / g * wb_b / 100.0f;
        gain_r = gain_r > 0 ? gain_r + (fr - gain_r) * 0.3f : fr;
        gain_b = gain_b > 0 ? gain_b + (fb - gain_b) * 0.3f : fb;
        // Headroom: the smallest gain is wb_headroom percent, not 1.0. A clipped pixel sits below full scale
        // once the black level is taken off, so a channel with gain 1.0 never reaches white while a channel
        // with a higher gain does: overexposed areas came out pink.
        float low = fminf(1.0f, fminf(gain_r, gain_b));
        float k = clampi(wb_headroom, 100, 200) / 100.0f / low;
        int wr = clampi((int)(gain_r * k * 1024 + 0.5f), 0x400, 0xfff), wg = clampi((int)(k * 1024 + 0.5f), 0x400, 0xfff),
            wb = clampi((int)(gain_b * k * 1024 + 0.5f), 0x400, 0xfff);
        // Plain writes, and only on a real change: a group write (0x3212) did not land at 3 frames a second.
        if (!manual_ || abs(wr - pr_) > 2 || abs(wb - pb_) > 2 || wg != pg_) {
          s_->set_reg(s_, 0x3400, 0xff, wr >> 8); s_->set_reg(s_, 0x3401, 0xff, wr & 0xff);
          s_->set_reg(s_, 0x3402, 0xff, wg >> 8); s_->set_reg(s_, 0x3403, 0xff, wg & 0xff);
          s_->set_reg(s_, 0x3404, 0xff, wb >> 8); s_->set_reg(s_, 0x3405, 0xff, wb & 0xff);
          pr_ = wr; pg_ = wg; pb_ = wb;
        }
        if (!manual_) { s_->set_reg(s_, 0x3406, 0x01, 0x01); manual_ = true; }
      }
    }
    // Exposure target. The sensor meters before the white-balance gains, so a green gain above 1.0 makes the
    // picture brighter by that factor. The driver's target for the current ae_level is divided by it.
    int t = ((s_->status.ae_level + 5) * 10 + 5) * 0x400 / pg_, lo = t * 23 / 25, hi = t * 27 / 25;
    if ((s_->get_reg(s_, 0x3A0F, 0xff) & 0xff) != hi) {
      s_->set_reg(s_, 0x3A0F, 0xff, hi); s_->set_reg(s_, 0x3A10, 0xff, lo); s_->set_reg(s_, 0x3A1B, 0xff, hi);
      s_->set_reg(s_, 0x3A1E, 0xff, lo); s_->set_reg(s_, 0x3A11, 0xff, hi * 2 > 255 ? 255 : hi * 2);
      s_->set_reg(s_, 0x3A1F, 0xff, lo >> 1);
    }
  }

  // Limit of the automatic gain in sixteenths: 0xF8 = 15.5x (driver default), 0x3FF = 63.9x (the chip's).
  // A lowered limit alone is ignored while the sensor judges its exposure on target, so the gain is pulled
  // down by hand once.
  void setGainLimit(int sixteenths) {
    if (!ok()) return;
    int lim = clampi(sixteenths, 0x10, 0x3FF);
    s_->set_reg(s_, 0x3A18, 0xff, lim >> 8); s_->set_reg(s_, 0x3A19, 0xff, lim & 0xff);
    if (gain() > lim) {
      s_->set_reg(s_, 0x3503, 0x02, 0x02);
      s_->set_reg(s_, 0x350A, 0xff, lim >> 8); s_->set_reg(s_, 0x350B, 0xff, lim & 0xff);
      vTaskDelay(pdMS_TO_TICKS(120));
      s_->set_reg(s_, 0x3503, 0x02, 0x00);
    }
  }
  // Analog gain in force, in sixteenths, and exposure in lines.
  int gain() { return ok() ? ((s_->get_reg(s_, 0x350A, 0xff) & 3) << 8) | (s_->get_reg(s_, 0x350B, 0xff) & 0xff) : 0; }
  int exposure() {
    return ok() ? ((s_->get_reg(s_, 0x3500, 0xff) & 0x0f) << 12) | ((s_->get_reg(s_, 0x3501, 0xff) & 0xff) << 4) |
                  ((s_->get_reg(s_, 0x3502, 0xff) & 0xff) >> 4) : 0;
  }
  // Black level of the shielded pixels (0x402C/D). It rises with exposure time; the slope at a fixed gain is
  // the dark current, which roughly doubles every 6-8 degrees: a thermometer that needs no hardware.
  int darkLevel() { return ok() ? ((s_->get_reg(s_, 0x402C, 0xff) & 0xff) << 8) | (s_->get_reg(s_, 0x402D, 0xff) & 0xff) : 0; }

  // Software standby (0x3008 bit 6): the sensor stops and keeps its settings. Board current fell from
  // 270 mA to 150 mA. After waking, the first two frames should be thrown away.
  // One sensor stopped answering some minutes after its first standby (cause not established).
  void standby(bool on) { if (ok()) s_->set_reg(s_, 0x3008, 0xff, on ? 0x42 : 0x02); }

  // EXPERIMENTAL, PER BOARD. Take the 1.5 V core supply from the connector's DVDD pin instead of the
  // sensor's internal regulator (0x3031 bit 3). On an ESP32-CAM that pin carries 1.2 V, below the sensor's
  // minimum: 4.5x less dark current, but pictures above 800x600 are corrupt at full clock, the row noise
  // doubles and the picture failed whenever the module was cooled. On a board that does not feed the pin the
  // sensor stops until a power cycle. Returns false, and switches back, when the sensor stops answering.
  // Proper cure: a 1.5 V regulator on the board in place of the 1.2 V one, then this bit.
  bool externalCore(bool on) {
    if (!ok()) return false;
    s_->set_reg(s_, 0x3031, 0x08, on ? 0x08 : 0x00);
    if (!on) return true;
    vTaskDelay(pdMS_TO_TICKS(20));
    if ((s_->get_reg(s_, 0x300A, 0xff) & 0xff) == 0x56 && (s_->get_reg(s_, 0x3031, 0x08) & 0x08)) return true;
    s_->set_reg(s_, 0x3031, 0x08, 0x00);
    return false;
  }

 private:
  sensor_t *s_ = nullptr;
  bool manual_ = false, drive_low_ = false;
  int pr_ = 0, pg_ = 0x400, pb_ = 0;
  int64_t last_poll_ = 0;

  static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
  bool ok() {
    if (!s_) { s_ = esp_camera_sensor_get(); present = s_ && s_->id.PID == OV5640_PID; }
    return s_ && present;
  }
  bool binned() { return (s_->get_reg(s_, 0x3814, 0xff) & 0xff) == 0x31; }

  // The same clock the driver sets up, started before the probe.
  static void xclkOn(const camera_config_t &c) {
    ledc_timer_config_t lt = {};
    lt.speed_mode = LEDC_LOW_SPEED_MODE; lt.duty_resolution = LEDC_TIMER_1_BIT; lt.timer_num = c.ledc_timer;
    lt.freq_hz = (uint32_t)c.xclk_freq_hz; lt.clk_cfg = LEDC_AUTO_CLK;
    ledc_timer_config(&lt);
    ledc_channel_config_t lc = {};
    lc.gpio_num = c.pin_xclk; lc.speed_mode = LEDC_LOW_SPEED_MODE; lc.channel = c.ledc_channel;
    lc.timer_sel = c.ledc_timer; lc.duty = 1; lc.hpoint = 0;
    ledc_channel_config(&lc);
  }

  // Line length of the binned sizes. The driver sets 2060 clocks for sizes up to 920 px wide. Up to 2063 the
  // picture has no real colour (grey with a green tint), from 2064 on it has (2068 with the power-on analog
  // values), on every frame and at any clock multiplier. Shorter lines (1800-1972) flip between the two
  // states frame by frame.
  void lineLength() {
    if (!binned()) return;
    int hts = ((s_->get_reg(s_, 0x380C, 0xff) & 0x1f) << 8) | (s_->get_reg(s_, 0x380D, 0xff) & 0xff);
    if (hts && hts < min_line) { s_->set_reg(s_, 0x380C, 0xff, min_line >> 8); s_->set_reg(s_, 0x380D, 0xff, min_line & 0xff); }
  }

  // Analog block. Values from the Linux driver (drivers/media/i2c/ov5640.c), which carries OmniVision's
  // reference settings; the esp32-camera driver leaves these registers at their power-on values.
  void analogBlock() {
    static const uint16_t ref[][3] = {   // register, reference value, power-on value
      {0x3630, 0x36, 0x3d}, {0x3631, 0x0e, 0x00}, {0x3632, 0xe2, 0x42}, {0x3633, 0x12, 0x23}, {0x3634, 0x40, 0x40},
      {0x3635, 0x13, 0x1a}, {0x3636, 0x03, 0x04}, {0x3620, 0x52, 0x44}, {0x3621, 0xe0, 0x60}, {0x3622, 0x01, 0x00},
      {0x3703, 0x5a, 0x2a}, {0x3704, 0xa0, 0x50}, {0x3705, 0x1a, 0x2a}, {0x370b, 0x60, 0x22}, {0x3715, 0x78, 0xa8},
      {0x3717, 0x01, 0x00}, {0x371b, 0x20, 0x40}, {0x3731, 0x12, 0x2a}, {0x3901, 0x0a, 0x03}, {0x3905, 0x02, 0x04},
      {0x3906, 0x10, 0x78}};
    static const uint16_t mode[][4] = {  // register, binned readout, full readout, power-on value
      {0x3618, 0x00, 0x04, 0x04}, {0x3612, 0x29, 0x29, 0x4b}, {0x3708, 0x64, 0x21, 0x21}, {0x3709, 0x52, 0x12, 0x12},
      // 0x370C stays 0x02 for binned readout, NOT the Linux value 0x03: this driver pairs binning with
      // 0x4520 = 0x0B, and 0x370C = 0x03 with that removes all colour at every binned size.
      {0x370c, 0x02, 0x00, 0x02}};
    bool b = binned();
    for (auto &r : ref) s_->set_reg(s_, r[0], 0xff, analog ? r[1] : r[2]);
    for (auto &r : mode) s_->set_reg(s_, r[0], 0xff, analog ? (b ? r[1] : r[2]) : r[3]);
  }

  // Clock generator and pad drive. The driver runs the multiplier at 160-200 with system divider 4 and the
  // output pads at 4x drive. Half of both gives the same clocks; 1x drive is enough for the short flex.
  void clocks() {
    if (low_power) {
      int mul = s_->get_reg(s_, 0x3036, 0xff) & 0xff, div = (s_->get_reg(s_, 0x3035, 0xf0) >> 4) & 0x0f;
      if (mul >= 128 && !(mul & 3) && div >= 2 && !(div & 1)) {
        s_->set_reg(s_, 0x3036, 0xff, mul / 2);
        s_->set_reg(s_, 0x3035, 0xf0, (div / 2) << 4);
      }
      s_->set_reg(s_, 0x302C, 0xc0, 0x00);
      drive_low_ = true;
    } else if (drive_low_) {            // the driver sets the pad drive once at start, so put it back here
      s_->set_reg(s_, 0x302C, 0xc0, 0xc0);
      drive_low_ = false;
    }
    int hts = ((s_->get_reg(s_, 0x380C, 0xff) & 0x1f) << 8) | (s_->get_reg(s_, 0x380D, 0xff) & 0xff);
    int vts = ((s_->get_reg(s_, 0x380E, 0xff) & 0xff) << 8) | (s_->get_reg(s_, 0x380F, 0xff) & 0xff);
    int sysdiv = (s_->get_reg(s_, 0x3035, 0xf0) >> 4) & 0x0f, pre = s_->get_reg(s_, 0x3037, 0x0f) & 0x0f;
    int rootdiv = 1 << (s_->get_reg(s_, 0x3108, 0x03) & 0x03);
    static const float premap[] = {1, 1, 2, 3, 4, 1.5, 6, 2.5, 8};
    if (!hts || !vts || !sysdiv || pre > 8) return;
    // frames per second for one unit of the multiplier:
    // XCLK / pre-divider / system divider * 2/5 (10-bit mode) / SCLK root divider / (line * lines)
    float per_mul = (float)xclk_hz / premap[pre] / sysdiv * 0.4f / rootdiv / ((float)hts * vts);
    int mul = s_->get_reg(s_, 0x3036, 0xff) & 0xff;
    if (fps > 0 && low_power) {
      int want = clampi((int)ceilf(fps / per_mul), 50, 100);
      if (want != mul) { s_->set_reg(s_, 0x3036, 0xff, want); mul = want; }
    }
    sensor_fps = per_mul * mul;
  }
};
