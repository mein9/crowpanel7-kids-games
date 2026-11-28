// Kids Games - bright, joyful touch games for little ones (age ~3):
// Maze, Draw, Bubbles, Memory, Piano, and Fireworks, picked from a sunny home screen.
// Board: Elecrow CrowPanel 7.0 (basic, ESP32-S3 N4R8, 4 MB flash). Not for the ADVANCE 7.0.
// Display pin and timing settings follow Elecrow's published LovyanGFX setup for this board.

#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <vector>
#include <algorithm>
#include <driver/i2s.h>
#include <soc/lcd_cam_struct.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <lgfx/v1/platforms/esp32s3/Panel_RGB.hpp>
#include <lgfx/v1/platforms/esp32s3/Bus_RGB.hpp>

static const int SCREEN_W = 800;
static const int SCREEN_H = 480;
#define PIN_BL     2
#define TOUCH_SDA  19
#define TOUCH_SCL  20

// ---------------------------------------------------------------- display
class LGFX : public lgfx::LGFX_Device {
 public:
  lgfx::Bus_RGB _bus;
  lgfx::Panel_RGB _panel;
  lgfx::Touch_GT911 _touch;

  void configure(uint8_t touchAddr) {
    {
      auto cfg = _panel.config();
      cfg.memory_width = SCREEN_W;
      cfg.memory_height = SCREEN_H;
      cfg.panel_width = SCREEN_W;
      cfg.panel_height = SCREEN_H;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      _panel.config(cfg);
    }
    {
      auto cfg = _panel.config_detail();
      cfg.use_psram = 1;
      _panel.config_detail(cfg);
    }
    {
      auto cfg = _bus.config();
      cfg.panel = &_panel;
      cfg.pin_d0  = GPIO_NUM_15;  // B0
      cfg.pin_d1  = GPIO_NUM_7;   // B1
      cfg.pin_d2  = GPIO_NUM_6;   // B2
      cfg.pin_d3  = GPIO_NUM_5;   // B3
      cfg.pin_d4  = GPIO_NUM_4;   // B4
      cfg.pin_d5  = GPIO_NUM_9;   // G0
      cfg.pin_d6  = GPIO_NUM_46;  // G1
      cfg.pin_d7  = GPIO_NUM_3;   // G2
      cfg.pin_d8  = GPIO_NUM_8;   // G3
      cfg.pin_d9  = GPIO_NUM_16;  // G4
      cfg.pin_d10 = GPIO_NUM_1;   // G5
      cfg.pin_d11 = GPIO_NUM_14;  // R0
      cfg.pin_d12 = GPIO_NUM_21;  // R1
      cfg.pin_d13 = GPIO_NUM_47;  // R2
      cfg.pin_d14 = GPIO_NUM_48;  // R3
      cfg.pin_d15 = GPIO_NUM_45;  // R4
      cfg.pin_henable = GPIO_NUM_41;
      cfg.pin_vsync = GPIO_NUM_40;
      cfg.pin_hsync = GPIO_NUM_39;
      cfg.pin_pclk = GPIO_NUM_0;
      cfg.freq_write = 15000000;
      cfg.hsync_polarity = 0;
      cfg.hsync_front_porch = 40;
      cfg.hsync_pulse_width = 48;
      cfg.hsync_back_porch = 40;
      cfg.vsync_polarity = 0;
      cfg.vsync_front_porch = 1;
      cfg.vsync_pulse_width = 31;
      cfg.vsync_back_porch = 13;
      cfg.pclk_active_neg = 1;
      cfg.de_idle_high = 0;
      cfg.pclk_idle_high = 0;
      _bus.config(cfg);
    }
    _panel.setBus(&_bus);
    if (touchAddr) {
      auto cfg = _touch.config();
      cfg.x_min = 0;
      cfg.x_max = SCREEN_W - 1;
      cfg.y_min = 0;
      cfg.y_max = SCREEN_H - 1;
      cfg.pin_int = -1;
      cfg.pin_rst = -1;
      cfg.bus_shared = false;
      cfg.offset_rotation = 0;
      cfg.i2c_port = 1;
      cfg.i2c_addr = touchAddr;
      cfg.pin_sda = TOUCH_SDA;
      cfg.pin_scl = TOUCH_SCL;
      cfg.freq = 400000;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
    setPanel(&_panel);
  }
};

static LGFX tft;

// ---------------------------------------------------------------- 5-point multitouch tracker
// GT911 natively tracks up to 5 simultaneous fingers with hardware IDs.
// Tracking per finger lets every game support 5-finger play AND lets buttons
// respond immediately to a new finger even while another finger/palm rests on screen.
static const int MAX_TOUCH = 5;

struct TouchPt {
  int16_t id;
  int32_t x, y;
  int32_t prevX, prevY;
  bool pressed;   // true only on the first frame this finger went down
  bool ignored;   // true while this finger is suppressed until it lifts
};

struct TouchFrame {
  TouchPt pts[MAX_TOUCH];
  int count;
  bool anyTouching() const { return count > 0; }
};

struct TrackedFinger {
  bool active;
  int16_t id;
  int32_t x, y;
  bool ignored;
};

static TrackedFinger trackedFingers[MAX_TOUCH] = {};
static bool suppressNextAll = false;

static void suppressActiveFingers() {
  for (int i = 0; i < MAX_TOUCH; i++) {
    if (trackedFingers[i].active) trackedFingers[i].ignored = true;
  }
  suppressNextAll = true;
}

static void suppressFinger(int16_t id) {
  for (int i = 0; i < MAX_TOUCH; i++) {
    if (trackedFingers[i].active && trackedFingers[i].id == id) {
      trackedFingers[i].ignored = true;
    }
  }
}

static void pollTouches(TouchFrame &tf) {
  lgfx::touch_point_t raw[MAX_TOUCH];
  uint_fast8_t n = tft.getTouch(raw, MAX_TOUCH);
  if (n > MAX_TOUCH) n = MAX_TOUCH;

  bool seen[MAX_TOUCH] = {};
  tf.count = 0;
  for (int i = 0; i < (int)n; i++) {
    int16_t id = (int16_t)raw[i].id;
    int32_t rx = raw[i].x, ry = raw[i].y;

    int slot = -1;
    for (int s = 0; s < MAX_TOUCH; s++) {
      if (trackedFingers[s].active && !seen[s] && trackedFingers[s].id == id) {
        slot = s;
        break;
      }
    }

    bool isNew = (slot < 0);
    int32_t px = rx, py = ry;
    bool ign = false;
    if (isNew) {
      for (int s = 0; s < MAX_TOUCH; s++) {
        if (!trackedFingers[s].active) { slot = s; break; }
      }
      if (slot < 0) continue;
      trackedFingers[slot] = {true, id, rx, ry, false};
    } else {
      px = trackedFingers[slot].x;
      py = trackedFingers[slot].y;
      ign = trackedFingers[slot].ignored;
      trackedFingers[slot].x = rx;
      trackedFingers[slot].y = ry;
    }
    seen[slot] = true;

    if (suppressNextAll) {
      trackedFingers[slot].ignored = true;
      ign = true;
    }
    tf.pts[tf.count++] = {id, rx, ry, px, py, isNew && !ign, ign};
  }
  suppressNextAll = false;

  for (int s = 0; s < MAX_TOUCH; s++) {
    if (trackedFingers[s].active && !seen[s]) {
      trackedFingers[s].active = false;
      trackedFingers[s].ignored = false;
    }
  }
}
// The shape helpers (stars, characters) draw onto *gfx: normally the screen,
// or briefly an off-screen sprite so moving pieces can be drawn without blinking.
static lgfx::LovyanGFX *gfx = &tft;
static LGFX_Sprite mazePatch(&tft);
// Whole-screen off-screen copy (PSRAM) for the Draw app and its gallery: screens
// are drawn here first, then shown in one go, so nothing visibly redraws.
static LGFX_Sprite screenSpr(&tft);

// start drawing off-screen (if there's memory for it; otherwise straight to the screen)
static bool offscreenBegin() {
  if (!screenSpr.getBuffer()) return false;
  gfx = &screenSpr;
  return true;
}
// show rows y0..y0+h of the off-screen copy, and go back to drawing on the screen
static void offscreenShow(int y0, int h) {
  gfx = &tft;
  tft.pushImage(0, y0, SCREEN_W, h, (lgfx::swap565_t *)screenSpr.getBuffer() + y0 * SCREEN_W);
}
static Preferences prefs;  // settings kept in flash (sound, brightness, difficulty)

// ---------------------------------------------------------------- colors
// Bare RGB565 TFT panels on the basic CrowPanel 7.0 have a low native gamma
// (~1.3-1.4) that lifts shadows to slate-blue and crushes bright pastels toward
// flat white. Pre-compensating with a ~2.05 gamma LUT restores deep darks,
// true reds/purples, and lush jewel-toned saturation across every game.
static uint8_t GAMMA_LUT[256];
static uint16_t C_BG, C_BAR, C_FLOOR, C_WALL, C_FACE, C_FACE_EDGE, C_DARK, C_STAR, C_STAR_EDGE;
static uint16_t RAINBOW[7];

static uint16_t pcol(uint8_t r, uint8_t g, uint8_t b) {
  return tft.color565(GAMMA_LUT[r], GAMMA_LUT[g], GAMMA_LUT[b]);
}

static void initColors() {
  for (int i = 0; i < 256; i++) {
    float v = powf(i / 255.0f, 2.05f) * 255.0f;
    GAMMA_LUT[i] = (uint8_t)constrain((int)lroundf(v), 0, 255);
  }
  C_BG        = pcol(108, 206, 255);  // rich sunny Mario-sky blue
  C_BAR       = pcol(56, 152, 255);   // deep vibrant azure top bar
  C_FLOOR     = pcol(255, 250, 232);  // warm bright ivory
  C_WALL      = pcol(152, 34, 248);   // true deep royal purple (not washed blue)
  C_FACE      = pcol(255, 224, 0);    // electric sunshine gold
  C_FACE_EDGE = pcol(245, 138, 0);    // rich tangerine edge
  C_DARK      = pcol(36, 20, 56);     // crisp deep ink black
  C_STAR      = pcol(255, 58, 172);   // vivid candy pink star
  C_STAR_EDGE = pcol(215, 16, 118);   // deep berry pink edge
  RAINBOW[0] = pcol(255, 32, 46);     // pure fiery candy red
  RAINBOW[1] = pcol(255, 142, 0);     // vivid tangerine orange
  RAINBOW[2] = pcol(255, 226, 0);     // bright sunshine yellow
  RAINBOW[3] = pcol(26, 224, 72);     // lush emerald spring green
  RAINBOW[4] = pcol(0, 168, 255);     // electric sky blue
  RAINBOW[5] = pcol(166, 56, 255);    // true vibrant violet
  RAINBOW[6] = pcol(255, 44, 196);    // hot neon magenta
}

// ---------------------------------------------------------------- sound
// Speaker connector on the basic CrowPanel 7.0: NS4168 I2S amplifier.
// Sounds are synthesized on the fly (no audio files) by a background task,
// so games never wait for a sound to finish. Harmless with no speaker plugged in.
#define I2S_BCLK 42
#define I2S_LRC  18
#define I2S_DOUT 17
static const int SAMPLE_RATE = 22050;

enum Snd : uint8_t { SND_STEP, SND_WIN, SND_POP, SND_FLIP, SND_MATCH, SND_NOPE,
                     SND_TAP, SND_COLOR, SND_CLEAR, SND_START,
                     SND_XYLO, SND_BOING, SND_SILLY, SND_ROCKET, SND_BOOM };
struct Tone { uint16_t f0, f1, ms; uint8_t vol; };  // glide f0 -> f1, f0 = 0 is a rest
struct SoundReq { uint8_t id; uint16_t pitch; };    // pitch in percent (100 = as written)

static const Tone T_STEP[]   = {{660, 660, 70, 35}};
static const Tone T_WIN[]    = {{523, 523, 110, 70}, {659, 659, 110, 70}, {784, 784, 110, 70},
                                {1047, 1047, 160, 75}, {0, 0, 60, 0}, {784, 784, 90, 60}, {1047, 1047, 320, 80}};
static const Tone T_POP[]    = {{900, 280, 70, 70}};
static const Tone T_FLIP[]   = {{1100, 1500, 45, 40}};
static const Tone T_MATCH[]  = {{784, 784, 100, 65}, {1047, 1047, 200, 70}};
static const Tone T_NOPE[]   = {{440, 440, 120, 45}, {370, 370, 180, 45}};
static const Tone T_TAP[]    = {{880, 880, 50, 45}};
static const Tone T_COLOR[]  = {{1000, 1200, 50, 40}};
static const Tone T_CLEAR[]  = {{300, 1300, 220, 45}};
static const Tone T_START[]  = {{523, 523, 90, 55}, {659, 659, 90, 58}, {784, 784, 160, 65}};
static const Tone T_XYLO[]   = {{523, 523, 340, 78}};
static const Tone T_BOING[]  = {{340, 760, 95, 70}, {760, 480, 110, 65}};
static const Tone T_SILLY[]  = {{620, 1150, 65, 68}, {1150, 780, 85, 65}};
static const Tone T_ROCKET[] = {{360, 1380, 190, 48}};
static const Tone T_BOOM[]   = {{260, 72, 170, 82}, {1250, 680, 90, 42}};

struct Melody { const Tone *tones; uint8_t count; bool interruptible; };
static const Melody MELODIES[] = {
  {T_STEP, 1, true}, {T_WIN, 7, false}, {T_POP, 1, true}, {T_FLIP, 1, true},
  {T_MATCH, 2, false}, {T_NOPE, 2, true}, {T_TAP, 1, true}, {T_COLOR, 1, true},
  {T_CLEAR, 1, true}, {T_START, 3, false},
  {T_XYLO, 1, true}, {T_BOING, 2, true}, {T_SILLY, 2, true}, {T_ROCKET, 1, true}, {T_BOOM, 2, true},
};

static QueueHandle_t soundQ = nullptr;
static volatile bool muted = false;
// peak sample value (of 32767) for Low / Medium / High
static const int VOLUME_LEVELS[3] = {3500, 9000, 20000};
static int volumeLevel = 1;  // 0 L, 1 M, 2 H
static volatile int masterVolume = 9000;

static void playSound(Snd id, uint16_t pitch = 100) {
  if (muted || !soundQ) return;
  SoundReq r = {id, pitch};
  xQueueSend(soundQ, &r, 0);  // drop it if the queue is full rather than wait
}

// 6-voice polyphonic synth mixer so multi-finger piano chords, rapid bubble pops,
// and multi-rocket fireworks all ring out cleanly together without cutting off.
static void audioTask(void *) {
  static const int MAX_VOICES = 6;
  static const int CHUNK = 128;  // ~5.8 ms latency per mix buffer at 22050 Hz
  struct Voice {
    bool active;
    uint8_t sndId;
    uint16_t pitch;
    uint8_t toneIdx;
    int samplePos;
    int totalSamples;
    float phase;
    uint32_t seq;
  };
  static int16_t buf[CHUNK * 2];  // stereo frames
  Voice voices[MAX_VOICES] = {};
  uint32_t seqCounter = 0;
  uint32_t noiseRng = 0x13579BDF;
  const int attackSamples = SAMPLE_RATE * 5 / 1000;

  auto startVoice = [&](const SoundReq &req) {
    if (muted || req.id >= sizeof(MELODIES) / sizeof(MELODIES[0])) return;
    const Melody &m = MELODIES[req.id];
    int slot = -1;
    // If the exact same interruptible sound+pitch is already playing, retrigger it cleanly
    if (m.interruptible) {
      for (int v = 0; v < MAX_VOICES; v++) {
        if (voices[v].active && voices[v].sndId == req.id && voices[v].pitch == req.pitch) {
          slot = v;
          break;
        }
      }
    }
    if (slot < 0) {
      for (int v = 0; v < MAX_VOICES; v++) {
        if (!voices[v].active) { slot = v; break; }
      }
    }
    if (slot < 0) {
      // Steal oldest interruptible voice (or oldest overall as fallback)
      uint32_t bestSeq = 0xFFFFFFFFUL;
      for (int v = 0; v < MAX_VOICES; v++) {
        if (MELODIES[voices[v].sndId].interruptible && voices[v].seq < bestSeq) {
          bestSeq = voices[v].seq;
          slot = v;
        }
      }
      if (slot < 0) {
        for (int v = 0; v < MAX_VOICES; v++) {
          if (voices[v].seq < bestSeq) { bestSeq = voices[v].seq; slot = v; }
        }
      }
    }
    Voice &vc = voices[slot];
    vc.active = true;
    vc.sndId = req.id;
    vc.pitch = req.pitch;
    vc.toneIdx = 0;
    vc.samplePos = 0;
    vc.totalSamples = max(1, SAMPLE_RATE * (int)m.tones[0].ms / 1000);
    vc.phase = 0.0f;
    vc.seq = ++seqCounter;
  };

  for (;;) {
    bool anyActive = false;
    for (int v = 0; v < MAX_VOICES; v++) if (voices[v].active) { anyActive = true; break; }

    SoundReq req;
    if (!anyActive) {
      // Idle: block with zero CPU usage until a sound arrives
      if (xQueueReceive(soundQ, &req, portMAX_DELAY) != pdTRUE) continue;
      if (muted) continue;
      startVoice(req);
    }

    // Drain any simultaneous sounds queued (e.g. a 5-finger piano chord!)
    while (xQueueReceive(soundQ, &req, 0) == pdTRUE) {
      startVoice(req);
    }

    if (muted) {
      for (int v = 0; v < MAX_VOICES; v++) voices[v].active = false;
      i2s_zero_dma_buffer(I2S_NUM_0);
      continue;
    }

    int vol = masterVolume;
    for (int k = 0; k < CHUNK; k++) {
      float mix = 0.0f;
      for (int v = 0; v < MAX_VOICES; v++) {
        Voice &vc = voices[v];
        if (!vc.active) continue;
        const Melody &m = MELODIES[vc.sndId];
        const Tone &tn = m.tones[vc.toneIdx];
        if (tn.f0) {
          float pos = (float)vc.samplePos / vc.totalSamples;
          float f0 = tn.f0 * vc.pitch / 100.0f;
          float f1 = tn.f1 * vc.pitch / 100.0f;
          float f = f0 + (f1 - f0) * pos;
          vc.phase += 2.0f * PI * f / SAMPLE_RATE;
          if (vc.phase > 2.0f * PI) vc.phase -= 2.0f * PI;
          float env = vc.samplePos < attackSamples
                          ? (float)vc.samplePos / attackSamples
                          : (1.0f - pos) * (1.0f - pos) * 0.6f + (1.0f - pos) * 0.4f;
          float s = (sinf(vc.phase) + 0.2f * sinf(2.0f * vc.phase)) * env * tn.vol / 100.0f;
          if (vc.sndId == SND_BOOM) {
            noiseRng = noiseRng * 1664525UL + 1013904223UL;
            float crack = ((int32_t)(noiseRng >> 16) / 32768.0f) * env * 0.42f * tn.vol / 100.0f;
            s = s * 0.65f + crack;
          }
          mix += s;
        }
        vc.samplePos++;
        if (vc.samplePos >= vc.totalSamples) {
          vc.toneIdx++;
          if (vc.toneIdx >= m.count) {
            vc.active = false;
          } else {
            vc.samplePos = 0;
            vc.totalSamples = max(1, SAMPLE_RATE * (int)m.tones[vc.toneIdx].ms / 1000);
          }
        }
      }
      // Smooth soft-limiter so 5 simultaneous notes sound warm & loud without clipping
      float limited = mix / (1.0f + fabsf(mix) * 0.35f);
      int32_t iv = (int32_t)(limited * vol);
      if (iv > 32767) iv = 32767;
      else if (iv < -32768) iv = -32768;
      buf[2 * k] = (int16_t)iv;
      buf[2 * k + 1] = (int16_t)iv;
    }
    size_t written;
    i2s_write(I2S_NUM_0, buf, CHUNK * 4, &written, portMAX_DELAY);
  }
}

static void initSound() {
  prefs.begin("kidgames", false);
  muted = prefs.getBool("muted", false);
  volumeLevel = constrain(prefs.getUChar("vol", 1), 0, 2);
  masterVolume = VOLUME_LEVELS[volumeLevel];

  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 6;
  cfg.dma_buf_len = 256;
  cfg.tx_desc_auto_clear = true;  // silence, not a buzz, when nothing is playing
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, nullptr) != ESP_OK) {
    Serial.println("Sound: I2S init failed");
    return;
  }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = I2S_BCLK;
  pins.ws_io_num = I2S_LRC;
  pins.data_out_num = I2S_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK) {
    Serial.println("Sound: I2S pin config failed");
    i2s_driver_uninstall(I2S_NUM_0);
    return;
  }
  i2s_zero_dma_buffer(I2S_NUM_0);

  soundQ = xQueueCreate(16, sizeof(SoundReq));
  if (!soundQ) {
    Serial.println("Sound: queue create failed");
    i2s_driver_uninstall(I2S_NUM_0);
    return;
  }
  if (xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 2, nullptr, 0) != pdPASS) {
    Serial.println("Sound: task create failed");
    vQueueDelete(soundQ);
    soundQ = nullptr;
    i2s_driver_uninstall(I2S_NUM_0);
    return;
  }
  Serial.printf("Sound ready (%s, volume %c)\n", muted ? "muted" : "on", "LMH"[volumeLevel]);
}

// Deferred, RGB-safe NVS persistence: writing internal SPI Flash on ESP32-S3
// disables the shared Flash/PSRAM cache briefly, which starves RGB LCD GDMA and
// causes horizontal tearing if done on every button tap. We coalesce changes and
// pause LCD PCLK during the brief flush after the user stops tapping.
static bool prefsDirty = false;
static uint32_t prefsDirtyAt = 0;
static int savedVol = 1, savedBright = 2, savedMazeDiff = 0, savedMemDiff = 1;
static bool savedMuted = false;
static void markPrefsDirty() {
  prefsDirty = true;
  prefsDirtyAt = millis();
}

static void setVolumeLevel(int level) {
  if (level == volumeLevel) return;
  volumeLevel = level;
  masterVolume = VOLUME_LEVELS[level];
  markPrefsDirty();
}

static void setMuted(bool m) {
  if (m == muted) return;
  muted = m;
  if (m && soundQ) xQueueReset(soundQ);
  markPrefsDirty();
}

// ---------------------------------------------------------------- backlight
// Brightness via PWM on the backlight pin, plus screen sleep:
// dims after DIM_AFTER_MS without a touch, turns off after OFF_AFTER_MS.
static const int BL_CHANNEL = 0;
static const uint8_t BRIGHT_LEVELS[3] = {115, 190, 255};  // Low / Medium / High (vivid & bright!)
static int brightLevel = 2;
enum ScreenState { SCREEN_AWAKE, SCREEN_DIM, SCREEN_OFF };
static ScreenState screenState = SCREEN_AWAKE;
static uint32_t lastActivity = 0;
static const uint32_t DIM_AFTER_MS = 2UL * 60 * 1000;
static const uint32_t OFF_AFTER_MS = 5UL * 60 * 1000;

static void setBacklight(uint8_t duty) { ledcWrite(BL_CHANNEL, duty); }

static void initBacklight() {
  brightLevel = constrain(prefs.getUChar("bright", 2), 0, 2);
  ledcSetup(BL_CHANNEL, 5000, 8);
  ledcAttachPin(PIN_BL, BL_CHANNEL);
  setBacklight(BRIGHT_LEVELS[brightLevel]);
  lastActivity = millis();
}

static void setBrightLevel(int level) {
  if (level == brightLevel) return;
  brightLevel = level;
  setBacklight(BRIGHT_LEVELS[level]);
  markPrefsDirty();
}

// ---------------------------------------------------------------- maze
struct Level { uint8_t cols, rows; };
static const Level LEVELS[] = {{3, 2}, {4, 2}, {4, 3}, {5, 3}, {5, 4}, {6, 4}, {7, 4}, {7, 5}, {8, 5}};
// Difficulty L / M / H picks a range of maze sizes; each win moves one size up
// within the range: L 3x2 to 4x3, M 4x3 to 6x4, H 6x4 to 8x5.
static const uint8_t BAND_FIRST[3] = {0, 2, 5}, BAND_LAST[3] = {2, 5, 8};
static int mazeDiff = 0;  // 0 L, 1 M, 2 H (remembered)
#define MAXC 8
#define MAXR 5

static const int8_t DX[4] = {0, 1, 0, -1};
static const int8_t DY[4] = {-1, 0, 1, 0};
static const uint8_t BIT[4] = {1, 2, 4, 8};  // N E S W
static const uint8_t OPP[4] = {4, 8, 1, 2};

static uint8_t walls[MAXR][MAXC];  // bit set = wall present
static uint8_t trailCol[MAXR][MAXC];  // rainbow trail color index, 255 = no trail
static int cols, rows;
static int level = 0;
static int starsEarned = 0;
static int px, py;          // player cell
static int gx, gy;          // goal cell
static int steps = 0;

// layout
static const int TOP = 64;
static int cell, ox, oy, wallT;

static void generateMaze() {
  cols = LEVELS[level].cols;
  rows = LEVELS[level].rows;
  bool seen[MAXR][MAXC] = {};
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < cols; x++) { walls[y][x] = 15; trailCol[y][x] = 255; }

  int sx[MAXC * MAXR], sy[MAXC * MAXR], sp = 0;
  sx[sp] = 0; sy[sp] = 0; sp++;
  seen[0][0] = true;
  while (sp > 0) {
    int cx = sx[sp - 1], cy = sy[sp - 1];
    int opts[4], n = 0;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx >= 0 && ny >= 0 && nx < cols && ny < rows && !seen[ny][nx]) opts[n++] = d;
    }
    if (n == 0) { sp--; continue; }
    int d = opts[esp_random() % n];
    int nx = cx + DX[d], ny = cy + DY[d];
    walls[cy][cx] &= ~BIT[d];
    walls[ny][nx] &= ~OPP[d];
    seen[ny][nx] = true;
    sx[sp] = nx; sy[sp] = ny; sp++;
  }

  px = 0; py = 0;
  gx = cols - 1; gy = rows - 1;
  steps = 0;

  int availW = SCREEN_W - 2 * 24;
  int availH = SCREEN_H - TOP - 24;
  cell = min(availW / cols, availH / rows);
  ox = (SCREEN_W - cell * cols) / 2;
  oy = TOP + (SCREEN_H - TOP - cell * rows) / 2;
  wallT = max(10, cell / 9);
}

// BFS distance-limited path step: returns direction of first step toward target, or -1.
static int firstStepToward(int tx, int ty, int maxDist) {
  int dist[MAXR][MAXC];
  int8_t firstDir[MAXR][MAXC];
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < cols; x++) { dist[y][x] = -1; firstDir[y][x] = -1; }
  int qx[MAXC * MAXR], qy[MAXC * MAXR], qh = 0, qt = 0;
  dist[py][px] = 0;
  qx[qt] = px; qy[qt] = py; qt++;
  while (qh < qt) {
    int cx = qx[qh], cy = qy[qh]; qh++;
    if (cx == tx && cy == ty) break;
    for (int d = 0; d < 4; d++) {
      if (walls[cy][cx] & BIT[d]) continue;
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= cols || ny >= rows || dist[ny][nx] >= 0) continue;
      dist[ny][nx] = dist[cy][cx] + 1;
      firstDir[ny][nx] = (cx == px && cy == py) ? d : firstDir[cy][cx];
      qx[qt] = nx; qy[qt] = ny; qt++;
    }
  }
  if (dist[ty][tx] <= 0 || dist[ty][tx] > maxDist) return -1;
  return firstDir[ty][tx];
}

// ---------------------------------------------------------------- drawing
static void drawStar(int cx, int cy, int r, uint16_t fill, uint16_t edge) {
  int xs[10], ys[10];
  for (int pass = 0; pass < 2; pass++) {
    int rr = pass == 0 ? r : r - max(3, r / 8);
    uint16_t col = pass == 0 ? edge : fill;
    for (int i = 0; i < 10; i++) {
      float a = -PI / 2 + i * PI / 5;
      float rad = (i % 2) ? rr * 0.45f : rr;
      xs[i] = cx + (int)(cosf(a) * rad);
      ys[i] = cy + (int)(sinf(a) * rad);
    }
    for (int i = 0; i < 10; i++)
      gfx->fillTriangle(cx, cy, xs[i], ys[i], xs[(i + 1) % 10], ys[(i + 1) % 10], col);
  }
}

static void glintEye(int x, int y, int er) {
  gfx->fillCircle(x, y, er, C_DARK);
  gfx->fillCircle(x + er / 3, y - er / 3, max(1, er / 3), TFT_WHITE);
}

static void drawCat(int cx, int cy, int r) {
  uint16_t fur = pcol(255, 156, 36), edge = pcol(210, 96, 16);
  uint16_t pink = pcol(255, 118, 168);
  int hr = r * 0.78f, hy = cy + r * 0.12f;
  // ears (outer, then pink inside)
  for (int s = -1; s <= 1; s += 2) {
    gfx->fillTriangle(cx + s * hr * 0.9f, hy - hr * 0.2f, cx + s * hr * 0.2f, hy - hr * 0.75f,
                     cx + s * hr * 0.75f, hy - hr * 1.25f, edge);
    gfx->fillTriangle(cx + s * hr * 0.75f, hy - hr * 0.35f, cx + s * hr * 0.35f, hy - hr * 0.7f,
                     cx + s * hr * 0.68f, hy - hr * 1.0f, pink);
  }
  gfx->fillCircle(cx, hy, hr, edge);
  gfx->fillCircle(cx, hy, hr - max(3, r / 12), fur);
  int er = max(3, (int)(hr * 0.14f));
  glintEye(cx - hr * 0.38f, hy - hr * 0.12f, er);
  glintEye(cx + hr * 0.38f, hy - hr * 0.12f, er);
  gfx->fillTriangle(cx - hr * 0.12f, hy + hr * 0.12f, cx + hr * 0.12f, hy + hr * 0.12f, cx, hy + hr * 0.26f, pink);
  gfx->fillArc(cx - hr * 0.11f, hy + hr * 0.26f, hr * 0.13f, hr * 0.07f, 0, 180, C_DARK);
  gfx->fillArc(cx + hr * 0.11f, hy + hr * 0.26f, hr * 0.13f, hr * 0.07f, 0, 180, C_DARK);
  float wt = max(1.0f, r / 30.0f);
  for (int s = -1; s <= 1; s += 2) {
    gfx->drawWideLine(cx + s * hr * 0.3f, hy + hr * 0.2f, cx + s * hr * 1.08f, hy + hr * 0.08f, wt, C_DARK);
    gfx->drawWideLine(cx + s * hr * 0.3f, hy + hr * 0.26f, cx + s * hr * 1.08f, hy + hr * 0.36f, wt, C_DARK);
  }
}

static void drawCar(int cx, int cy, int r) {
  uint16_t red = pcol(252, 34, 44), glass = pcol(162, 228, 255);
  uint16_t gray = pcol(196, 198, 212), yellow = pcol(255, 232, 48);
  int bw = r * 1.8f, bh = r * 0.55f;
  int bx = cx - bw / 2, by = cy - bh / 2 + r * 0.15f;
  int cw = r * 1.0f, ch = r * 0.5f;
  int cl = cx - cw / 2 - r * 0.1f, ct = by - ch + r * 0.1f;
  gfx->fillRoundRect(cl, ct, cw, ch + bh / 3, ch / 2, red);          // cabin
  gfx->fillRoundRect(bx, by, bw, bh, bh / 3, red);                   // body
  gfx->fillRoundRect(cl + r * 0.1f, ct + r * 0.1f, cw * 0.38f, ch * 0.55f, 4, glass);
  gfx->fillRoundRect(cl + cw * 0.54f, ct + r * 0.1f, cw * 0.38f, ch * 0.55f, 4, glass);
  gfx->fillCircle(bx + bw - r * 0.12f, by + bh * 0.35f, max(3, (int)(r * 0.08f)), yellow);  // headlight
  // happy face on the front door
  gfx->fillArc(cx + r * 0.1f, by + bh * 0.35f, r * 0.16f, r * 0.1f, 20, 160, C_DARK);
  int wr = r * 0.27f;
  for (int s = -1; s <= 1; s += 2) {
    gfx->fillCircle(cx + s * r * 0.5f, by + bh, wr, C_DARK);
    gfx->fillCircle(cx + s * r * 0.5f, by + bh, wr * 0.45f, gray);
  }
}

static void drawDino(int cx, int cy, int r) {
  uint16_t g = pcol(52, 214, 72), gd = pcol(24, 152, 48);
  uint16_t belly = pcol(196, 246, 150);
  // back spikes first, body covers their bases
  for (int i = 0; i < 3; i++) {
    int x = cx - r * 0.5f + i * r * 0.22f;
    gfx->fillTriangle(x, cy - r * 0.08f, x + r * 0.2f, cy - r * 0.08f, x + r * 0.1f, cy - r * 0.38f, gd);
  }
  gfx->fillTriangle(cx - r * 0.5f, cy + r * 0.05f, cx - r * 0.5f, cy + r * 0.45f, cx - r * 0.97f, cy - r * 0.05f, g);  // tail
  gfx->fillRoundRect(cx - r * 0.4f, cy + r * 0.45f, r * 0.2f, r * 0.35f, 4, g);   // legs
  gfx->fillRoundRect(cx + r * 0.05f, cy + r * 0.45f, r * 0.2f, r * 0.35f, 4, g);
  gfx->fillEllipse(cx - r * 0.1f, cy + r * 0.2f, r * 0.55f, r * 0.4f, g);         // body
  gfx->fillEllipse(cx - r * 0.05f, cy + r * 0.3f, r * 0.32f, r * 0.2f, belly);
  gfx->fillRoundRect(cx + r * 0.15f, cy - r * 0.35f, r * 0.3f, r * 0.6f, r * 0.12f, g);  // neck
  gfx->fillEllipse(cx + r * 0.45f, cy - r * 0.45f, r * 0.38f, r * 0.26f, g);      // head
  glintEye(cx + r * 0.48f, cy - r * 0.54f, max(3, (int)(r * 0.08f)));
  gfx->fillArc(cx + r * 0.55f, cy - r * 0.48f, r * 0.22f, r * 0.16f, 20, 110, C_DARK);
  gfx->fillCircle(cx + r * 0.76f, cy - r * 0.52f, max(1, (int)(r * 0.03f)), gd);
}

static int character = 0;   // 0 cat, 1 car, 2 dino
static int mazeCount = 0;

static void drawPlayer(int cx, int cy, int r) {
  switch (character) {
    case 0: drawCat(cx, cy, r); break;
    case 1: drawCar(cx, cy, r); break;
    default: drawDino(cx, cy, r); break;
  }
}

static void cellCenter(int x, int y, int &cx, int &cy) {
  cx = ox + x * cell + cell / 2;
  cy = oy + y * cell + cell / 2;
}

static int pieceRadius() { return (cell - wallT) / 2 - 6; }

// house icon, top left: back to the home screen
static void drawHomeButton() {
  int bx = 40, by = (TOP - 8) / 2;
  gfx->fillCircle(bx, by, 24, TFT_WHITE);
  gfx->fillTriangle(bx - 17, by - 1, bx + 17, by - 1, bx, by - 17, C_WALL);
  gfx->fillRect(bx - 11, by - 2, 22, 16, C_WALL);
  gfx->fillRect(bx - 4, by + 5, 8, 9, TFT_WHITE);
}

// round-arrow icon, top right: start over
static void drawNewButton(bool armed = false) {
  int bx = SCREEN_W - 40, by = (TOP - 8) / 2;
  uint16_t bg = armed ? RAINBOW[0] : TFT_WHITE;
  uint16_t fg = armed ? TFT_WHITE : C_WALL;
  gfx->fillCircle(bx, by, 24, bg);
  // ring going clockwise from 3 o'clock round to the upper right, gap at the top right
  const float endDeg = 300;
  gfx->fillArc(bx, by, 16, 10, 0, endDeg, fg);
  // arrowhead sits on the end of the ring and points along it (clockwise)
  float a = endDeg * DEG_TO_RAD;
  float rm = 13;                         // middle of the ring
  float ex = bx + cosf(a) * rm, ey = by + sinf(a) * rm;
  float tx = -sinf(a), ty = cosf(a);     // direction of travel
  float nx = cosf(a), ny = sinf(a);      // outward from the center
  gfx->fillTriangle(ex + tx * 10, ey + ty * 10,
                   ex + nx * 9 - tx * 2, ey + ny * 9 - ty * 2,
                   ex - nx * 9 - tx * 2, ey - ny * 9 - ty * 2, fg);
}

// L / M / H difficulty buttons, toward the right of the Maze and Memory top bars
static int diffBtnX(int l) { return 560 + l * 56; }

static void drawDiffButtons(int sel) {
  int y = (TOP - 8) / 2;
  tft.setFont(&fonts::FreeSansBold12pt7b);
  tft.setTextDatum(textdatum_t::middle_center);
  for (int l = 0; l < 3; l++) {
    int x = diffBtnX(l);
    tft.fillCircle(x, y, 22, l == sel ? C_WALL : TFT_WHITE);
    tft.setTextColor(l == sel ? TFT_WHITE : C_WALL);
    tft.drawString(l == 0 ? "L" : l == 1 ? "M" : "H", x, y + 1);
  }
}

// which difficulty button was tapped, or -1 (works even with another finger on screen)
static int diffPressed(const TouchFrame &tf) {
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (!p.pressed || p.ignored || p.y >= TOP - 8) continue;
    for (int l = 0; l < 3; l++) {
      if (abs(p.x - diffBtnX(l)) < 28) {
        suppressFinger(p.id);
        return l;
      }
    }
  }
  return -1;
}

static void drawTopBar() {
  tft.fillRect(0, 0, SCREEN_W, TOP - 8, C_BAR);
  drawHomeButton();
  // earned stars (up to 8 shown)
  int shown = starsEarned % 9;
  for (int i = 0; i < 8; i++) {
    int cx = 116 + i * 50, cy = (TOP - 8) / 2;
    if (i < shown) drawStar(cx, cy, 22, C_FACE, C_FACE_EDGE);
    else tft.fillCircle(cx, cy, 6, tft.color565(200, 230, 255));
  }
  drawDiffButtons(mazeDiff);
  drawNewButton();
}

static void drawMaze() {
  tft.startWrite();
  tft.fillScreen(C_BG);
  drawTopBar();
  int pad = wallT;
  tft.fillRoundRect(ox - pad, oy - pad, cell * cols + 2 * pad, cell * rows + 2 * pad, 18, C_FLOOR);
  int h = wallT / 2;
  for (int y = 0; y < rows; y++) {
    for (int x = 0; x < cols; x++) {
      int x0 = ox + x * cell, y0 = oy + y * cell;
      uint8_t w = walls[y][x];
      if (w & 1) tft.fillRoundRect(x0 - h, y0 - h, cell + wallT, wallT, h, C_WALL);
      if (w & 4) tft.fillRoundRect(x0 - h, y0 + cell - h, cell + wallT, wallT, h, C_WALL);
      if (w & 8) tft.fillRoundRect(x0 - h, y0 - h, wallT, cell + wallT, h, C_WALL);
      if (w & 2) tft.fillRoundRect(x0 + cell - h, y0 - h, wallT, cell + wallT, h, C_WALL);
    }
  }
  int cx, cy;
  cellCenter(gx, gy, cx, cy);
  drawStar(cx, cy, pieceRadius(), C_STAR, C_STAR_EDGE);
  cellCenter(px, py, cx, cy);
  drawPlayer(cx, cy, pieceRadius());
  tft.endWrite();
}

// Redraw a rectangle inside the maze (it must stay clear of the walls): floor,
// trail dots, the goal star (optional) and the character at (pcx, pcy).
// Everything is drawn off-screen and copied in one go, so nothing blinks.
static void renderPatch(int x0, int y0, int w, int h, int pcx, int pcy, int pr, bool showStar) {
  mazePatch.setPsram(true);
  mazePatch.setColorDepth(16);
  bool offscreen = mazePatch.createSprite(w, h);
  int dx = 0, dy = 0;
  if (offscreen) {
    gfx = &mazePatch;
    dx = -x0; dy = -y0;
    mazePatch.fillScreen(C_FLOOR);
  } else {  // out of memory: fall back to drawing straight on the screen
    tft.setClipRect(x0, y0, w, h);
    tft.fillRect(x0, y0, w, h, C_FLOOR);
  }
  int cx, cy;
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < cols; x++)
      if (trailCol[y][x] != 255) {
        cellCenter(x, y, cx, cy);
        gfx->fillCircle(cx + dx, cy + dy, max(6, cell / 9), RAINBOW[trailCol[y][x]]);
      }
  if (showStar) {
    cellCenter(gx, gy, cx, cy);
    drawStar(cx + dx, cy + dy, pieceRadius(), C_STAR, C_STAR_EDGE);
  }
  drawPlayer(pcx + dx, pcy + dy, pr);
  gfx = &tft;
  if (offscreen) {
    mazePatch.pushSprite(x0, y0);
    mazePatch.deleteSprite();
  } else {
    tft.clearClipRect();
  }
}

static void movePlayer(int d) {
  int ax, ay, bx, by;
  cellCenter(px, py, ax, ay);
  trailCol[py][px] = steps % 7;  // leave a rainbow dot behind
  int nx = px + DX[d], ny = py + DY[d];
  cellCenter(nx, ny, bx, by);
  // the patch covers both squares (minus their walls) so the glide fits inside it
  int in = wallT / 2 + 2;
  int x0 = ox + min(px, nx) * cell + in, y0 = oy + min(py, ny) * cell + in;
  int w = (abs(nx - px) + 1) * cell - 2 * in, h = (abs(ny - py) + 1) * cell - 2 * in;
  px = nx;
  py = ny;
  steps++;
  bool intoGoal = (px == gx && py == gy);
  // glide speed: about a quarter second per square (FRAMES x ~20 ms)
  const int FRAMES = 12;
  tft.startWrite();
  for (int f = 1; f <= FRAMES; f++) {
    float t = (float)f / FRAMES;
    float e = t * t * (3 - 2 * t);  // ease in and out
    renderPatch(x0, y0, w, h, ax + (bx - ax) * e, ay + (by - ay) * e, pieceRadius(),
                !(intoGoal && f == FRAMES));
    delay(16);
  }
  tft.endWrite();
}

// confetti burst of little stars and dots
static void confetti(int count) {
  for (int i = 0; i < count; i++) {
    int x = 20 + esp_random() % (SCREEN_W - 40);
    int y = TOP + esp_random() % (SCREEN_H - TOP - 20);
    uint16_t col = RAINBOW[esp_random() % 7];
    tft.startWrite();
    if (i % 4 == 0) drawStar(x, y, 14 + esp_random() % 14, col, col);
    else tft.fillCircle(x, y, 5 + esp_random() % 8, col);
    tft.endWrite();
    delay(10);
  }
}

static void celebrate() {
  int cx, cy;
  cellCenter(gx, gy, cx, cy);
  // character does a little happy bounce: grows and shrinks smoothly, 3 times
  int in = wallT / 2 + 2;
  int x0 = ox + gx * cell + in, y0 = oy + gy * cell + in, sz = cell - 2 * in;
  tft.startWrite();
  for (int i = 0; i < 3 * 12; i++) {
    float s = sinf((i % 12) * PI / 12);  // 0 -> 1 -> 0
    renderPatch(x0, y0, sz, sz, cx, cy, pieceRadius() + (int)(s * 5), false);
    delay(20);
  }
  tft.endWrite();
  confetti(140);
  // big happy face in the middle
  tft.startWrite();
  tft.fillCircle(SCREEN_W / 2, (SCREEN_H + TOP) / 2, 140, TFT_WHITE);
  drawPlayer(SCREEN_W / 2, (SCREEN_H + TOP) / 2, 125);
  tft.endWrite();
  starsEarned++;
  tft.startWrite();
  drawTopBar();
  tft.endWrite();
  delay(1800);
}

// ---------------------------------------------------------------- touch setup
// Some board revisions (V3.x) hold the GT911 reset/INT on a PCA9557 I/O expander at 0x18.
// Pulse it if present; harmless otherwise. Then find which address the GT911 answers on.
static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static void writeReg(uint8_t addr, uint8_t reg, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

static uint8_t findTouch() {
  Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000);
  delay(10);
  if (i2cPresent(0x18)) {
    Serial.println("PCA9557 found, resetting touch");
    writeReg(0x18, 0x01, 0x00);  // outputs low (RST=IO0, INT=IO1)
    writeReg(0x18, 0x03, 0xFC);  // IO0, IO1 as outputs
    delay(20);
    writeReg(0x18, 0x01, 0x01);  // release reset
    delay(100);
    writeReg(0x18, 0x03, 0xFE);  // IO1 (INT) back to input
    delay(50);
  }
  uint8_t addr = 0;
  for (int tries = 0; tries < 40 && !addr; tries++) {  // GT911 can take a while to wake
    if (i2cPresent(0x5D)) addr = 0x5D;
    else if (i2cPresent(0x14)) addr = 0x14;
    else delay(25);
  }
  Serial.print("I2C devices:");
  for (uint8_t a = 1; a < 127; a++)
    if (i2cPresent(a)) Serial.printf(" 0x%02X", a);
  Serial.println();
  Serial.printf("GT911 touch at 0x%02X\n", addr);
  Wire.end();
  return addr;
}

// ---------------------------------------------------------------- shared
enum App { APP_HOME, APP_MAZE, APP_DRAW, APP_BUBBLES, APP_MEMORY, APP_PIANO, APP_FIREWORKS, APP_GALLERY };
static App app = APP_HOME;
static const int BAR = TOP - 8;  // height of the top bar
static bool homePressed(const TouchFrame &tf) {
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (p.pressed && !p.ignored && p.y < BAR && p.x < 74) {
      suppressFinger(p.id);
      return true;
    }
  }
  return false;
}
static bool newPressed(const TouchFrame &tf) {
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (p.pressed && !p.ignored && p.y < BAR && p.x > SCREEN_W - 72) {
      suppressFinger(p.id);
      return true;
    }
  }
  return false;
}

static void drawHeart(int cx, int cy, int r) {
  uint16_t col = pcol(255, 36, 98);
  gfx->fillCircle(cx - r * 0.45f, cy - r * 0.2f, r * 0.5f, col);
  gfx->fillCircle(cx + r * 0.45f, cy - r * 0.2f, r * 0.5f, col);
  gfx->fillTriangle(cx - r * 0.93f, cy - r * 0.02f, cx + r * 0.93f, cy - r * 0.02f, cx, cy + r * 0.9f, col);
  gfx->fillCircle(cx - r * 0.5f, cy - r * 0.35f, max(2, (int)(r * 0.12f)), TFT_WHITE);
}

static void drawBall(int cx, int cy, int r) {
  gfx->fillArc(cx, cy, r, 0, 0, 120, RAINBOW[0]);
  gfx->fillArc(cx, cy, r, 0, 120, 240, RAINBOW[2]);
  gfx->fillArc(cx, cy, r, 0, 240, 360, RAINBOW[4]);
  gfx->fillCircle(cx, cy, r * 0.18f, TFT_WHITE);
}

// draws on any target: the screen, or an off-screen sprite
static void drawBubble(lgfx::LovyanGFX &g, int x, int y, int r, uint16_t col) {
  g.fillCircle(x, y, r, col);
  g.drawCircle(x, y, r, TFT_WHITE);
  g.drawCircle(x, y, r - 1, TFT_WHITE);
  g.fillCircle(x - r * 0.35f, y - r * 0.35f, max(3, (int)(r * 0.2f)), TFT_WHITE);
  g.fillCircle(x - r * 0.1f, y - r * 0.55f, max(2, (int)(r * 0.08f)), TFT_WHITE);
}

// 0 star, 1 cat, 2 car, 3 dino, 4 heart, 5 ball
static void drawSymbol(int s, int cx, int cy, int r) {
  switch (s) {
    case 0: drawStar(cx, cy, r, C_FACE, C_FACE_EDGE); break;
    case 1: drawCat(cx, cy, r); break;
    case 2: drawCar(cx, cy, r); break;
    case 3: drawDino(cx, cy, r); break;
    case 4: drawHeart(cx, cy, r); break;
    default: drawBall(cx, cy, r); break;
  }
}

static void drawPlainBar() {
  gfx->fillRect(0, 0, SCREEN_W, BAR, C_BAR);
  drawHomeButton();
}

// ---------------------------------------------------------------- home screen
static const int HOME_N = 6;
static const int TILE_W = 246, TILE_H = 192;
static int tileX(int i) { return 16 + (i % 3) * 261; }
static int tileY(int i) { return 68 + (i / 3) * 204; }

// Top right of the home screen: L / M / H volume buttons, then a speaker icon
// that turns sound on/off.
static const int SOUND_BX = SCREEN_W - 40, SOUND_BY = 32;
static int volBtnX(int level) { return SCREEN_W - 208 + level * 56; }

static void drawSoundButton() {
  tft.setFont(&fonts::FreeSansBold12pt7b);
  tft.setTextDatum(textdatum_t::middle_center);
  for (int l = 0; l < 3; l++) {
    bool on = (l == volumeLevel) && !muted;
    int x = volBtnX(l);
    tft.fillCircle(x, SOUND_BY, 22, on ? C_WALL : TFT_WHITE);
    tft.setTextColor(on ? TFT_WHITE : C_WALL);
    tft.drawString(l == 0 ? "L" : l == 1 ? "M" : "H", x, SOUND_BY + 1);
  }
  int bx = SOUND_BX, by = SOUND_BY;
  tft.fillCircle(bx, by, 24, TFT_WHITE);
  tft.fillRect(bx - 14, by - 6, 8, 12, C_WALL);                                // speaker body
  tft.fillTriangle(bx - 7, by - 6, bx - 7, by + 6, bx + 3, by - 13, C_WALL);   // cone
  tft.fillTriangle(bx - 7, by + 6, bx + 3, by + 13, bx + 3, by - 13, C_WALL);
  if (muted) {
    uint16_t red = tft.color565(245, 52, 68);
    tft.drawWideLine(bx + 7, by - 7, bx + 17, by + 7, 2.5f, red);
    tft.drawWideLine(bx + 7, by + 7, bx + 17, by - 7, 2.5f, red);
  } else {
    tft.fillArc(bx + 1, by, 11, 8, 315, 360, C_WALL);  // sound waves
    tft.fillArc(bx + 1, by, 11, 8, 0, 45, C_WALL);
    tft.fillArc(bx + 1, by, 18, 15, 315, 360, C_WALL);
    tft.fillArc(bx + 1, by, 18, 15, 0, 45, C_WALL);
  }
}

// Top left of the home screen: a sun icon, then L / M / H brightness buttons
// (mirrors the sound controls on the right).
static const int BRIGHT_BY = 32;
static int brightBtnX(int level) { return 96 + level * 56; }

static void drawBrightButtons() {
  int sx = 40, sy = BRIGHT_BY;
  tft.fillCircle(sx, sy, 24, TFT_WHITE);
  for (int k = 0; k < 8; k++) {  // sun rays
    float a = k * PI / 4;
    tft.drawWideLine(sx + cosf(a) * 12, sy + sinf(a) * 12, sx + cosf(a) * 18, sy + sinf(a) * 18, 2, C_FACE_EDGE);
  }
  tft.fillCircle(sx, sy, 9, C_FACE);
  tft.setFont(&fonts::FreeSansBold12pt7b);
  tft.setTextDatum(textdatum_t::middle_center);
  for (int l = 0; l < 3; l++) {
    bool on = (l == brightLevel);
    int x = brightBtnX(l);
    tft.fillCircle(x, BRIGHT_BY, 22, on ? C_WALL : TFT_WHITE);
    tft.setTextColor(on ? TFT_WHITE : C_WALL);
    tft.drawString(l == 0 ? "L" : l == 1 ? "M" : "H", x, BRIGHT_BY + 1);
  }
}

static void drawCloud(int cx, int cy, int s, uint16_t col) {
  tft.fillCircle(cx - s, cy + s / 4, s * 2 / 3, col);
  tft.fillCircle(cx, cy - s / 5, s, col);
  tft.fillCircle(cx + s, cy + s / 4, s * 3 / 4, col);
  tft.fillRoundRect(cx - s * 3 / 2, cy + s / 4, s * 3, s * 2 / 3, s / 3, col);
}

static void drawHome() {
  static const char *labels[HOME_N] = {"Maze", "Draw", "Bubbles", "Memory", "Piano", "Fireworks"};
  uint16_t fills[HOME_N] = {
    pcol(224, 194, 255),  // Maze: lush candy lavender
    pcol(255, 220, 156),  // Draw: warm sunny peach-gold
    pcol(174, 236, 255),  // Bubbles: crisp vivid aqua
    pcol(255, 196, 230),  // Memory: juicy cotton-candy pink
    pcol(196, 250, 168),  // Piano: bright fresh spring-mint
    pcol(20, 18, 66)      // Fireworks: deep velvety night indigo
  };
  uint16_t borders[HOME_N] = {C_WALL, RAINBOW[1], RAINBOW[4], RAINBOW[6], RAINBOW[3], RAINBOW[0]};
  uint16_t skyCloud = pcol(188, 236, 255);
  uint16_t tileShadow = pcol(48, 134, 218);

  tft.startWrite();
  // Smooth sunny sky gradient from rich azure top to crisp bright horizon
  for (int y = 0; y < SCREEN_H; y += 4) {
    uint8_t r = 74 + (y * 62) / SCREEN_H;
    uint8_t g = 178 + (y * 46) / SCREEN_H;
    tft.fillRect(0, y, SCREEN_W, 4, pcol(r, g, 255));
  }
  // Cheerful fluffy clouds in the sunny sky background
  drawCloud(135, 58, 24, skyCloud);
  drawCloud(400, 62, 26, skyCloud);
  drawCloud(665, 58, 24, skyCloud);
  drawCloud(268, 266, 22, skyCloud);
  drawCloud(532, 266, 22, skyCloud);

  // Header title with crisp white outline glow
  tft.setTextDatum(textdatum_t::middle_center);
  tft.setFont(&fonts::FreeSansBold24pt7b);
  tft.setTextColor(TFT_WHITE);
  tft.drawString("Let's Play!", SCREEN_W / 2 + 2, 34);
  tft.drawString("Let's Play!", SCREEN_W / 2 - 1, 31);
  tft.setTextColor(C_WALL);
  tft.drawString("Let's Play!", SCREEN_W / 2, 32);

  drawBrightButtons();
  drawSoundButton();

  for (int i = 0; i < HOME_N; i++) {
    int x = tileX(i), y = tileY(i);
    // Soft 3D drop shadow + candy frame + crisp white inner rim + bright fill
    tft.fillRoundRect(x + 4, y + 6, TILE_W, TILE_H, 26, tileShadow);
    tft.fillRoundRect(x, y, TILE_W, TILE_H, 26, borders[i]);
    tft.fillRoundRect(x + 5, y + 5, TILE_W - 10, TILE_H - 10, 22, TFT_WHITE);
    tft.fillRoundRect(x + 8, y + 8, TILE_W - 16, TILE_H - 16, 19, fills[i]);
    // Subtle glossy top highlight bar on light tiles
    if (i != 5) {
      tft.fillRoundRect(x + 24, y + 12, TILE_W - 48, 8, 4, TFT_WHITE);
    }

    int icx = x + TILE_W / 2, icy = y + 76;
    switch (i) {
      case 0:  // maze: cat goes to the pink star
        drawCat(icx - 62, icy, 38);
        for (int k = 0; k < 3; k++) tft.fillCircle(icx - 16 + k * 16, icy, 6, RAINBOW[k * 2]);
        drawStar(icx + 62, icy, 36, C_STAR, C_STAR_EDGE);
        break;
      case 1:  // draw: bright rainbow squiggles
        for (int k = 0; k < 3; k++) {
          uint16_t sc = k == 0 ? RAINBOW[0] : (k == 1 ? RAINBOW[3] : RAINBOW[4]);
          for (int j = 0; j < 8; j++) {
            float x0 = icx - 76 + j * 19, x1 = x0 + 19;
            float y0 = icy - 30 + k * 30 + sinf(j * 0.95f) * 10;
            float y1 = icy - 30 + k * 30 + sinf((j + 1) * 0.95f) * 10;
            tft.drawWideLine(x0, y0, x1, y1, 7, sc);
          }
        }
        break;
      case 2:  // bubbles
        drawBubble(tft, icx - 54, icy + 12, 30, RAINBOW[4]);
        drawBubble(tft, icx, icy - 18, 25, RAINBOW[6]);
        drawBubble(tft, icx + 54, icy + 10, 32, RAINBOW[3]);
        drawBubble(tft, icx + 6, icy + 32, 16, RAINBOW[1]);
        break;
      case 3:  // memory: one card face down, one showing a gold star
        tft.fillRoundRect(icx - 84, icy - 48, 74, 96, 13, C_WALL);
        tft.setFont(&fonts::FreeSansBold24pt7b);
        tft.setTextColor(TFT_WHITE);
        tft.drawString("?", icx - 47, icy + 2);
        tft.fillRoundRect(icx + 10, icy - 48, 74, 96, 13, C_WALL);
        tft.fillRoundRect(icx + 15, icy - 43, 64, 86, 10, TFT_WHITE);
        drawStar(icx + 47, icy, 28, C_FACE, C_FACE_EDGE);
        break;
      case 4: {  // piano: 6 bright stepped xylophone bars
        const int bw = 26, gap = 4, totalW = 6 * bw + 5 * gap;
        int sx = icx - totalW / 2;
        for (int k = 0; k < 6; k++) {
          int bh = 96 - k * 8;
          int bx = sx + k * (bw + gap);
          int by = icy - bh / 2 + 2;
          tft.fillRoundRect(bx, by, bw, bh, 8, RAINBOW[k]);
          tft.fillRoundRect(bx + 4, by + 5, 5, bh - 10, 2, TFT_WHITE);
          tft.fillCircle(bx + bw / 2, by + 11, 3, TFT_WHITE);
          tft.fillCircle(bx + bw / 2, by + bh - 11, 3, TFT_WHITE);
        }
        break;
      }
      case 5: {  // fireworks: glowing neon bursts in a starry night sky
        static const int sx[7] = {-82, -55, 8, 68, 86, -78, 20};
        static const int sy[7] = {-36, 36, -42, -34, 24, 6, 34};
        for (int k = 0; k < 7; k++) tft.fillCircle(icx + sx[k], icy + sy[k], 2, TFT_WHITE);
        // Primary rainbow chrysanthemum burst
        int b1x = icx - 32, b1y = icy - 6;
        for (int k = 0; k < 12; k++) {
          float a = k * PI / 6.0f;
          uint16_t rc = RAINBOW[k % 7];
          int ex = b1x + (int)(cosf(a) * 38), ey = b1y + (int)(sinf(a) * 38);
          tft.drawWideLine(b1x + (int)(cosf(a) * 8), b1y + (int)(sinf(a) * 8), ex, ey, 3, rc);
          tft.fillCircle(ex, ey, 4, (k & 1) ? TFT_WHITE : rc);
        }
        tft.fillCircle(b1x, b1y, 7, C_FACE);
        // Secondary gold & pink star burst
        int b2x = icx + 44, b2y = icy + 10;
        for (int k = 0; k < 10; k++) {
          float a = k * PI / 5.0f;
          uint16_t rc = (k & 1) ? C_STAR : C_FACE;
          int ex = b2x + (int)(cosf(a) * 26), ey = b2y + (int)(sinf(a) * 26);
          tft.drawWideLine(b2x + (int)(cosf(a) * 6), b2y + (int)(sinf(a) * 6), ex, ey, 2.5f, rc);
          tft.fillCircle(ex, ey, 3, TFT_WHITE);
        }
        tft.fillCircle(b2x, b2y, 5, TFT_WHITE);
        break;
      }
    }
    tft.setFont(&fonts::FreeSansBold18pt7b);
    tft.setTextColor(i == 5 ? C_FACE : C_WALL);
    tft.drawString(labels[i], x + TILE_W / 2, y + TILE_H - 28);
  }
  tft.endWrite();
}

static void startMaze();
static void startDraw();
static void startBubbles();
static void startMemory();
static void startPiano();
static void startFireworks();

static void enterApp(App a) {
  app = a;
  suppressActiveFingers();
  switch (a) {
    case APP_HOME: drawHome(); break;
    case APP_MAZE: startMaze(); break;
    case APP_DRAW: startDraw(); break;
    case APP_BUBBLES: startBubbles(); break;
    case APP_MEMORY: startMemory(); break;
    case APP_PIANO: startPiano(); break;
    case APP_FIREWORKS: startFireworks(); break;
    case APP_GALLERY: break;  // opened from Draw
  }
}

static void homeTick(const TouchFrame &tf) {
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (!p.pressed || p.ignored) continue;
    int32_t tx = p.x, ty = p.y;
    int sx = tx - SOUND_BX, sy = ty - SOUND_BY;
    if (sx * sx + sy * sy < 34 * 34) {
      suppressFinger(p.id);
      setMuted(!muted);
      tft.startWrite();
      drawSoundButton();
      tft.endWrite();
      playSound(SND_TAP);  // only heard when sound was just turned on
      return;
    }
    for (int l = 0; l < 3; l++) {
      int bx = tx - brightBtnX(l), by = ty - BRIGHT_BY;
      if (bx * bx + by * by < 27 * 27) {  // pick a brightness
        suppressFinger(p.id);
        if (l != brightLevel) {
          setBrightLevel(l);
          tft.startWrite();
          drawBrightButtons();
          tft.endWrite();
        }
        playSound(SND_TAP);
        return;
      }
    }
    for (int l = 0; l < 3; l++) {
      int vx = tx - volBtnX(l), vy = ty - SOUND_BY;
      if (vx * vx + vy * vy < 27 * 27) {  // pick a volume (also un-mutes)
        suppressFinger(p.id);
        bool changed = (l != volumeLevel) || muted;
        if (l != volumeLevel) setVolumeLevel(l);
        if (muted) setMuted(false);
        if (changed) {
          tft.startWrite();
          drawSoundButton();
          tft.endWrite();
        }
        playSound(SND_TAP);  // test blip at the new volume
        return;
      }
    }
    for (int t = 0; t < HOME_N; t++) {
      if (tx >= tileX(t) && tx < tileX(t) + TILE_W && ty >= tileY(t) && ty < tileY(t) + TILE_H) {
        static const App apps[HOME_N] = {APP_MAZE, APP_DRAW, APP_BUBBLES, APP_MEMORY, APP_PIANO, APP_FIREWORKS};
        playSound(SND_TAP);
        enterApp(apps[t]);
        return;
      }
    }
  }
}

// ---------------------------------------------------------------- maze app
static uint32_t lastStep = 0;

static void startMaze() {
  character = mazeCount++ % 3;  // cat, car, dino take turns
  generateMaze();
  drawMaze();
}

static void mazeTick(const TouchFrame &tf) {
  if (homePressed(tf)) { playSound(SND_TAP); enterApp(APP_HOME); return; }
  if (newPressed(tf)) { playSound(SND_TAP); startMaze(); return; }
  int dl = diffPressed(tf);
  if (dl >= 0) {
    playSound(SND_TAP);
    if (dl != mazeDiff) {  // new difficulty: a new maze at the smallest size of that range
      mazeDiff = dl;
      markPrefsDirty();
      level = BAND_FIRST[mazeDiff];
      startMaze();
    }
    return;
  }
  if (millis() - lastStep < 70) return;
  // Check all active non-ignored fingers so a resting hand on a wall never blocks steering
  int moveDir = -1;
  for (int i = tf.count - 1; i >= 0; i--) {
    const TouchPt &p = tf.pts[i];
    if (p.ignored || p.y < oy || p.x < ox) continue;
    int cx = (p.x - ox) / cell;
    int cy = (p.y - oy) / cell;
    if (cx < 0 || cy < 0 || cx >= cols || cy >= rows || (cx == px && cy == py)) continue;
    int d = firstStepToward(cx, cy, 2);
    if (d >= 0) { moveDir = d; break; }
  }
  if (moveDir < 0) return;
  // each step plays the next note of a little pentatonic tune
  static const uint8_t STEP_PITCH[5] = {100, 112, 126, 150, 168};
  playSound(SND_STEP, STEP_PITCH[steps % 5]);
  movePlayer(moveDir);
  lastStep = millis();
  if (px == gx && py == gy) {
    playSound(SND_WIN);
    celebrate();
    if (level < BAND_LAST[mazeDiff]) level++;
    startMaze();
    suppressActiveFingers();
  }
}

// ---------------------------------------------------------------- draw app
static const int NSW = 9;  // 7 rainbow, dark, eraser (white = the paper)
static const int PAPER = NSW - 1;
static int drawCol = 0;
struct DrawStroke { bool active; int16_t id; int32_t lastX, lastY; };
static DrawStroke drawStrokes[MAX_TOUCH] = {};
static void resetDrawStrokes() {
  for (int i = 0; i < MAX_TOUCH; i++) drawStrokes[i].active = false;
}

static uint16_t swatchColor(int i) {
  if (i < 7) return RAINBOW[i];
  if (i == 7) return C_DARK;
  return TFT_WHITE;
}
static int swatchX(int i) { return 108 + i * 52; }
static const int SAVE_BX = 600, GALLERY_BX = 680;

// camera: "take a picture" of the drawing
static void drawSaveIcon(int cx, int cy) {
  gfx->fillCircle(cx, cy, 24, TFT_WHITE);
  gfx->fillRoundRect(cx - 16, cy - 8, 32, 21, 5, C_WALL);
  gfx->fillRoundRect(cx - 7, cy - 13, 14, 7, 2, C_WALL);
  gfx->fillCircle(cx, cy + 2, 8, TFT_WHITE);
  gfx->fillCircle(cx, cy + 2, 5, RAINBOW[4]);
  gfx->fillCircle(cx + 11, cy - 4, 2, C_FACE);
}

// a framed picture: the saved drawings
static void drawGalleryIcon(int cx, int cy) {
  gfx->fillCircle(cx, cy, 24, TFT_WHITE);
  gfx->fillRoundRect(cx - 16, cy - 13, 32, 26, 4, C_WALL);
  gfx->fillRect(cx - 12, cy - 9, 24, 18, C_BG);
  gfx->fillTriangle(cx - 12, cy + 9, cx - 3, cy - 3, cx + 6, cy + 9, RAINBOW[3]);
  gfx->fillTriangle(cx - 1, cy + 9, cx + 5, cy + 1, cx + 12, cy + 9, gfx->color565(40, 150, 60));
  gfx->fillCircle(cx + 6, cy - 4, 3, C_FACE);
}

static void renderDrawBar() {
  gfx->startWrite();
  drawPlainBar();
  int y = BAR / 2;
  for (int i = 0; i < NSW; i++) {
    int x = swatchX(i);
    gfx->fillCircle(x, y, 25, i == drawCol ? C_DARK : C_BAR);
    gfx->fillCircle(x, y, 20, swatchColor(i));
    if (i == NSW - 1) {  // eraser: white with a little pink band
      gfx->fillRoundRect(x - 13, y - 5, 26, 10, 4, C_STAR);
    }
  }
  drawSaveIcon(SAVE_BX, y);
  drawGalleryIcon(GALLERY_BX, y);
  drawNewButton();
  gfx->endWrite();
}

static void drawDrawBar() {
  bool off = offscreenBegin();
  renderDrawBar();
  if (off) offscreenShow(0, BAR);
}

// ---- saved drawings
// A drawing is kept as one palette index per pixel (the 9 paint colors), and
// saved run-length packed, so mostly-white pictures stay small (a few KB).
// Files are /kidsdraw/<number>.kd; a higher number is newer.
// With a microSD card in the slot, drawings go on the card (up to 1000). Without
// one they go in the board's own flash (up to 6). Either way, saving past the
// limit drops the oldest. Drawings already in flash move to the card when one
// is put in.
static const int CANVAS_H = SCREEN_H - BAR;
static const int CANVAS_PX = SCREEN_W * CANVAS_H;
static const char *SAVE_DIR = "/kidsdraw";
// A drawing is a few KB, so a card could hold far more than 1000; the cap keeps
// the gallery quick to open (it reads the whole folder).
static const int FLASH_MAX_SAVES = 6, SD_MAX_SAVES = 1000;
#define SD_CS   10  // microSD slot (SPI)
#define SD_MOSI 11
#define SD_SCK  12
#define SD_MISO 13

static uint8_t *canvasIdx = nullptr;  // the drawing on screen (PSRAM)
static uint8_t *loadIdx = nullptr;    // scratch for reading saves (PSRAM)
static uint16_t *canvasBackup = nullptr;  // exact copy of the drawing while the gallery is open
static bool haveBackup = false;
static bool flashReady = false, sdReady = false;
static uint32_t lastSdTry = 0;
static fs::FS *store = nullptr;       // where drawings go right now
static int maxSaves = 0;
static std::vector<int> saveIds;      // drawings in the store, newest first
static fs::FS *listedStore = nullptr; // which store saveIds was read from
static uint32_t storeGen = 0;         // incremented whenever saveIds is re-listed
static uint16_t pal565[NSW];

static String savePath(int id) { return String(SAVE_DIR) + "/" + id + ".kd"; }

static void listIds(fs::FS &fs, std::vector<int> &ids) {
  ids.clear();
  File dir = fs.open(SAVE_DIR);
  if (!dir || !dir.isDirectory()) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    bool isDir = f.isDirectory();
    String n = f.name();
    f.close();
    if (isDir || !n.endsWith(".kd")) continue;
    int slash = n.lastIndexOf('/');
    if (slash >= 0) n = n.substring(slash + 1);
    String stem = n.substring(0, n.length() - 3);
    if (stem.length() == 0 || stem.length() > 9 || stem[0] == '0') continue;
    bool allDigits = true;
    for (unsigned int i = 0; i < stem.length(); i++) {
      if (stem[i] < '0' || stem[i] > '9') { allDigits = false; break; }
    }
    if (!allDigits) continue;
    int id = stem.toInt();
    if (id > 0) ids.push_back(id);
  }
  dir.close();
  std::sort(ids.begin(), ids.end(), std::greater<int>());
}

static bool mountSD() {
  static bool spiStarted = false;
  if (!spiStarted) { SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS); spiStarted = true; }
  lastSdTry = millis();
  if (!SD.begin(SD_CS, SPI, 10000000) || SD.cardType() == CARD_NONE ||
      (!SD.exists(SAVE_DIR) && !SD.mkdir(SAVE_DIR))) {
    SD.end();
    return false;
  }
  Serial.printf("SD card: %u MB\n", (unsigned)(SD.cardSize() / (1024 * 1024)));
  return true;
}

static bool copyFile(fs::FS &from, const String &src, fs::FS &to, const String &dst) {
  File in = from.open(src, "r");
  if (!in) return false;
  File out = to.open(dst, "w");
  if (!out) { in.close(); return false; }
  static uint8_t buf[1024];
  bool ok = true;
  size_t n;
  while (ok && (n = in.read(buf, sizeof(buf))) > 0) ok = out.write(buf, n) == n;
  in.close();
  out.close();
  if (!ok) to.remove(dst);
  return ok;
}

// drawings saved in flash while there was no card: move them onto the card, oldest first
static bool moveFlashToSD() {
  if (!flashReady) return false;
  std::vector<int> fromFlash, onCard;
  listIds(LittleFS, fromFlash);
  if (fromFlash.empty()) return false;
  listIds(SD, onCard);
  int next = onCard.empty() ? 1 : onCard[0] + 1;
  int movedCount = 0;
  for (int i = (int)fromFlash.size() - 1; i >= 0; i--) {
    if (copyFile(LittleFS, savePath(fromFlash[i]), SD, savePath(next))) {
      LittleFS.remove(savePath(fromFlash[i]));
      next++;
      movedCount++;
    }
  }
  if (movedCount > 0) Serial.printf("Moved %d drawings to the SD card\n", movedCount);
  return movedCount > 0;
}

// pick the card if there is one (it can be put in or taken out any time), else flash
static void chooseStore() {
  if (sdReady && !SD.exists(SAVE_DIR)) {
    SD.end();
    sdReady = false;
    listedStore = nullptr;  // force re-list if another card is inserted
  }
  if (!sdReady && (store != &LittleFS || millis() - lastSdTry > 3000)) {
    sdReady = mountSD();
    if (sdReady) listedStore = nullptr;
  }
  bool moved = false;
  if (sdReady) { store = &SD; maxSaves = SD_MAX_SAVES; moved = moveFlashToSD(); }
  else if (flashReady) { store = &LittleFS; maxSaves = FLASH_MAX_SAVES; }
  else store = nullptr;
  // re-read the folder only when the store changed (it can hold up to 1000 files)
  if (store != listedStore || moved) {
    if (store) listIds(*store, saveIds);
    else saveIds.clear();
    listedStore = store;
    storeGen++;
  }
}

static void initDrawStorage() {
  for (int i = 0; i < NSW; i++) pal565[i] = swatchColor(i);
  canvasIdx = (uint8_t *)ps_malloc(CANVAS_PX);
  loadIdx = (uint8_t *)ps_malloc(CANVAS_PX);
  canvasBackup = (uint16_t *)ps_malloc(CANVAS_PX * 2);
  if (canvasIdx) memset(canvasIdx, PAPER, CANVAS_PX);
  screenSpr.setPsram(true);
  screenSpr.setColorDepth(16);
  if (!screenSpr.createSprite(SCREEN_W, SCREEN_H)) Serial.println("No memory for off-screen drawing");
  if (!canvasIdx || !loadIdx) { Serial.println("Drawing storage not available"); return; }
  flashReady = LittleFS.begin(true);  // formats on first use
  if (flashReady && !LittleFS.exists(SAVE_DIR)) LittleFS.mkdir(SAVE_DIR);
  chooseStore();
  Serial.printf("Drawings: %u saved on %s\n", (unsigned)saveIds.size(),
                store == &SD ? "the SD card" : store ? "flash" : "nothing (no storage)");
}

// keep canvasIdx in sync with brush strokes directly (exact palette indices, no AA halos)
static void idxFillCircle(int cx, int cy, int r, uint8_t col) {
  if (!canvasIdx) return;
  int y0 = max(BAR, cy - r), y1 = min(SCREEN_H - 1, cy + r);
  int r2 = r * r;
  for (int y = y0; y <= y1; y++) {
    int dy = y - cy;
    int dx = (int)sqrtf((float)(r2 - dy * dy));
    int x0 = max(0, cx - dx), x1 = min(SCREEN_W - 1, cx + dx);
    if (x0 <= x1) memset(canvasIdx + (y - BAR) * SCREEN_W + x0, col, x1 - x0 + 1);
  }
}

static void idxFillLine(int x0, int y0, int x1, int y1, int r, uint8_t col) {
  if (!canvasIdx) return;
  float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
  float dist = sqrtf(dx * dx + dy * dy);
  int nsteps = max(1, (int)ceilf(dist / max(1, r / 4)));
  for (int s = 0; s <= nsteps; s++) {
    float t = (float)s / nsteps;
    idxFillCircle((int)(x0 + dx * t + 0.5f), (int)(y0 + dy * t + 0.5f), r, col);
  }
}

static void paintCanvas(const uint8_t *src) {
  gfx->startWrite();
  for (int y = 0; y < CANVAS_H; y++) {
    const uint8_t *row = src + y * SCREEN_W;
    int x = 0;
    while (x < SCREEN_W) {
      int len = 1;
      while (x + len < SCREEN_W && row[x + len] == row[x]) len++;
      gfx->writeFastHLine(x, BAR + y, len, pal565[row[x]]);
      x += len;
    }
  }
  gfx->endWrite();
}

static bool canvasBlank(const uint8_t *src) {
  for (int i = 0; i < CANVAS_PX; i++) if (src[i] != PAPER) return false;
  return true;
}

// file: "KD", version 1, canvas height (2 bytes), then (color, run length) pairs
static bool writeDrawing(fs::FS &fs, const String &path, const uint8_t *src) {
  File f = fs.open(path, "w");
  if (!f) return false;
  uint8_t hdr[5] = {'K', 'D', 1, (uint8_t)(CANVAS_H & 0xFF), (uint8_t)(CANVAS_H >> 8)};
  bool ok = f.write(hdr, 5) == 5;
  static uint8_t buf[512];
  int n = 0;
  for (int y = 0; y < CANVAS_H && ok; y++) {
    const uint8_t *row = src + y * SCREEN_W;
    int x = 0;
    while (x < SCREEN_W) {
      int len = 1;
      while (x + len < SCREEN_W && len < 255 && row[x + len] == row[x]) len++;
      buf[n++] = row[x];
      buf[n++] = len;
      x += len;
      if (n >= (int)sizeof(buf)) { ok = ok && f.write(buf, n) == (size_t)n; n = 0; }
    }
  }
  if (n && ok) ok = f.write(buf, n) == (size_t)n;
  f.close();
  return ok;
}

static bool readDrawing(fs::FS &fs, const String &path, uint8_t *dst) {
  File f = fs.open(path, "r");
  if (!f) return false;
  size_t sz = f.size();
  if (sz < 7 || sz > 5 + 2 * (size_t)CANVAS_PX) { f.close(); return false; }
  uint8_t *data = (uint8_t *)ps_malloc(sz);
  if (!data) { f.close(); return false; }
  bool ok = f.read(data, sz) == sz;
  f.close();
  ok = ok && data[0] == 'K' && data[1] == 'D' && data[2] == 1 &&
       (data[3] | (data[4] << 8)) == CANVAS_H;
  size_t p = 5;
  int out = 0;
  while (ok && p + 1 < sz && out < CANVAS_PX) {
    uint8_t c = data[p], len = data[p + 1];
    p += 2;
    if (c >= NSW || len == 0 || out + len > CANVAS_PX) { ok = false; break; }
    memset(dst + out, c, len);
    out += len;
  }
  free(data);
  return ok && out == CANVAS_PX;
}

static size_t drawingEncodedSize(const uint8_t *src) {
  size_t sz = 5;
  for (int y = 0; y < CANVAS_H; y++) {
    const uint8_t *row = src + y * SCREEN_W;
    int x = 0;
    while (x < SCREEN_W) {
      int len = 1;
      while (x + len < SCREEN_W && len < 255 && row[x + len] == row[x]) len++;
      sz += 2;
      x += len;
    }
  }
  return sz;
}

static bool writeDrawingAtomic(fs::FS &fs, const String &dstPath, const uint8_t *src) {
  String tmpPath = String(SAVE_DIR) + "/save.tmp";
  fs.remove(tmpPath);
  bool ok = writeDrawing(fs, tmpPath, src);
  if (ok) {
    if (fs.exists(dstPath)) fs.remove(dstPath);
    ok = fs.rename(tmpPath, dstPath);
  }
  if (!ok) fs.remove(tmpPath);
  return ok;
}

static bool saveDrawing(const uint8_t *src) {
  chooseStore();
  if (!store) return false;
  if (store == &SD && !SD.exists(SAVE_DIR)) {
    SD.end();
    sdReady = false;
    listedStore = nullptr;
    return false;
  }
  int id = saveIds.empty() ? 1 : saveIds[0] + 1;
  size_t need = drawingEncodedSize(src) + 8192;
  auto flashFree = []() -> uint64_t {
    uint64_t tot = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    return tot > used ? tot - used : 0;
  };
  if (store == &LittleFS) {
    while (!saveIds.empty() && flashFree() < need) {
      if (!LittleFS.remove(savePath(saveIds.back()))) break;
      saveIds.pop_back();
    }
  }
  String dstPath = savePath(id);
  bool ok = writeDrawingAtomic(*store, dstPath, src);
  if (!ok) {
    if (store == &SD) {
      if (!SD.exists(SAVE_DIR)) {  // card was removed: never delete anything
        SD.end();
        sdReady = false;
        listedStore = nullptr;
        return false;
      }
      uint64_t tot = SD.totalBytes(), used = SD.usedBytes();
      bool lowSpace = tot > 0 && (tot <= used || tot - used < need);
      for (int tries = 0; !ok && lowSpace && tries < 3 && !saveIds.empty(); tries++) {
        if (!SD.remove(savePath(saveIds.back()))) break;
        saveIds.pop_back();
        ok = writeDrawingAtomic(*store, dstPath, src);
      }
    } else if (store == &LittleFS && !saveIds.empty() && flashFree() < need + 16384) {
      if (LittleFS.remove(savePath(saveIds.back()))) {
        saveIds.pop_back();
        ok = writeDrawingAtomic(*store, dstPath, src);
      }
    }
  }
  if (!ok) return false;
  saveIds.insert(saveIds.begin(), id);
  while ((int)saveIds.size() > maxSaves) {
    if (!store->remove(savePath(saveIds.back()))) break;
    saveIds.pop_back();
  }
  return true;
}

static bool clearArmed = false;
static uint32_t clearArmedAt = 0;
static const uint32_t CLEAR_ARM_MS = 3000;

static void disarmClear() {
  if (!clearArmed) return;
  clearArmed = false;
  tft.startWrite();
  drawNewButton(false);
  tft.endWrite();
}

static void startDraw() {
  clearArmed = false;
  if (canvasIdx) memset(canvasIdx, PAPER, CANVAS_PX);
  bool off = offscreenBegin();
  gfx->fillScreen(TFT_WHITE);
  renderDrawBar();
  if (off) offscreenShow(0, SCREEN_H);
  resetDrawStrokes();
}

// keep an exact copy of the drawing on screen before the gallery covers it
static void backupCanvas() {
  haveBackup = canvasBackup != nullptr;
  if (haveBackup) tft.readRect(0, BAR, SCREEN_W, CANVAS_H, (lgfx::swap565_t *)canvasBackup);
}

// back to drawing: the picture from before the gallery (fromBackup), or the one
// just opened from it (in canvasIdx). Built off-screen, then shown in one go.
static void resumeDraw(bool fromBackup) {
  app = APP_DRAW;
  suppressActiveFingers();
  resetDrawStrokes();
  clearArmed = false;
  bool off = offscreenBegin();
  if (fromBackup && haveBackup) {
    if (off) memcpy((uint16_t *)screenSpr.getBuffer() + BAR * SCREEN_W, canvasBackup, CANVAS_PX * 2);
    else tft.pushImage(0, BAR, SCREEN_W, CANVAS_H, (lgfx::swap565_t *)canvasBackup);
  } else if (canvasIdx) {
    paintCanvas(canvasIdx);
  }
  renderDrawBar();
  if (off) offscreenShow(0, SCREEN_H);
}

static void startGallery();

static void showSaved(bool ok) {
  int y = BAR / 2;
  tft.startWrite();
  tft.fillCircle(SAVE_BX, y, 24, ok ? RAINBOW[3] : RAINBOW[0]);
  if (ok) {  // a check mark
    tft.drawWideLine(SAVE_BX - 11, y + 1, SAVE_BX - 3, y + 9, 3, TFT_WHITE);
    tft.drawWideLine(SAVE_BX - 3, y + 9, SAVE_BX + 12, y - 8, 3, TFT_WHITE);
  } else {   // an X
    tft.drawWideLine(SAVE_BX - 9, y - 9, SAVE_BX + 9, y + 9, 3, TFT_WHITE);
    tft.drawWideLine(SAVE_BX - 9, y + 9, SAVE_BX + 9, y - 9, 3, TFT_WHITE);
  }
  tft.endWrite();
  delay(700);
  tft.startWrite();
  drawSaveIcon(SAVE_BX, y);
  tft.endWrite();
}

static bool barButtonPressed(const TouchFrame &tf, int bx) {
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (!p.pressed || p.ignored || p.y >= BAR) continue;
    int dx = p.x - bx, dy = p.y - BAR / 2;
    if (dx * dx + dy * dy < 30 * 30) {
      suppressFinger(p.id);
      return true;
    }
  }
  return false;
}

static void drawTick(const TouchFrame &tf) {
  if (clearArmed && millis() - clearArmedAt > CLEAR_ARM_MS) disarmClear();
  if (homePressed(tf)) { clearArmed = false; resetDrawStrokes(); playSound(SND_TAP); enterApp(APP_HOME); return; }
  if (newPressed(tf)) {
    resetDrawStrokes();
    if (clearArmed) {
      disarmClear();
      playSound(SND_CLEAR);
      tft.fillRect(0, BAR, SCREEN_W, SCREEN_H - BAR, TFT_WHITE);
      if (canvasIdx) memset(canvasIdx, PAPER, CANVAS_PX);
      suppressActiveFingers();
    } else {
      clearArmed = true;
      clearArmedAt = millis();
      tft.startWrite();
      drawNewButton(true);
      tft.endWrite();
      playSound(SND_NOPE);
    }
    return;
  }
  bool anyNewPress = false;
  for (int i = 0; i < tf.count; i++) {
    if (tf.pts[i].pressed && !tf.pts[i].ignored) { anyNewPress = true; break; }
  }
  if (anyNewPress) disarmClear();
  if (barButtonPressed(tf, SAVE_BX)) {
    resetDrawStrokes();
    if (!canvasIdx) { playSound(SND_NOPE); return; }
    if (canvasBlank(canvasIdx)) { playSound(SND_NOPE); return; }  // nothing drawn yet
    bool ok = saveDrawing(canvasIdx);
    playSound(ok ? SND_MATCH : SND_NOPE);
    showSaved(ok);
    suppressActiveFingers();
    return;
  }
  if (barButtonPressed(tf, GALLERY_BX)) {
    resetDrawStrokes();
    if (!canvasIdx) { playSound(SND_NOPE); return; }
    playSound(SND_TAP);
    backupCanvas();  // keep the current drawing for when we come back
    startGallery();
    return;
  }
  // Check top-bar color swatches for any newly-pressed finger (works even while painting with other hand!)
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (!p.pressed || p.ignored || p.y >= BAR) continue;
    int best = -1, bestD = 26 * 26;
    for (int s = 0; s < NSW; s++) {
      int dx = p.x - swatchX(s), dy = p.y - BAR / 2;
      if (dx * dx + dy * dy < bestD) { bestD = dx * dx + dy * dy; best = s; }
    }
    if (best >= 0) {
      drawCol = best;
      playSound(SND_COLOR);
      drawDrawBar();
    }
    // Suppress any finger that starts on the top bar so dragging down off it never paints
    suppressFinger(p.id);
  }

  // Paint with up to 5 independent fingers simultaneously, tracked by GT911 finger ID
  int brush = drawCol == NSW - 1 ? 24 : 12;
  uint16_t col = swatchColor(drawCol);
  int minY = BAR + brush + 2;

  bool strokeUsed[MAX_TOUCH] = {};
  bool beganDraw = false;
  for (int i = 0; i < tf.count; i++) {
    const TouchPt &p = tf.pts[i];
    if (p.ignored || p.y < BAR) continue;
    // Also check if this finger was just suppressed by a swatch tap above
    bool justSuppressed = false;
    for (int s = 0; s < MAX_TOUCH; s++) {
      if (trackedFingers[s].active && trackedFingers[s].id == p.id && trackedFingers[s].ignored) {
        justSuppressed = true;
        break;
      }
    }
    if (justSuppressed) continue;

    int32_t tx = p.x;
    int32_t ty = p.y < minY ? minY : p.y;

    int slot = -1;
    for (int s = 0; s < MAX_TOUCH; s++) {
      if (drawStrokes[s].active && !strokeUsed[s] && drawStrokes[s].id == p.id) {
        slot = s;
        break;
      }
    }
    bool continuing = (slot >= 0 && !p.pressed);
    if (continuing) {
      int32_t jx = tx - drawStrokes[slot].lastX, jy = ty - drawStrokes[slot].lastY;
      if (jx * jx + jy * jy > 120 * 120) continuing = false;
    }
    if (slot < 0) {
      for (int s = 0; s < MAX_TOUCH; s++) {
        if (!drawStrokes[s].active && !strokeUsed[s]) { slot = s; break; }
      }
      if (slot < 0) continue;
    }
    strokeUsed[slot] = true;

    if (!beganDraw) {
      tft.startWrite();
      tft.setClipRect(0, BAR, SCREEN_W, SCREEN_H - BAR);
      beganDraw = true;
    }
    if (!continuing) {
      tft.fillCircle(tx, ty, brush, col);
      idxFillCircle(tx, ty, brush, drawCol);
    } else {
      tft.drawWideLine(drawStrokes[slot].lastX, drawStrokes[slot].lastY, tx, ty, brush, col);
      idxFillLine(drawStrokes[slot].lastX, drawStrokes[slot].lastY, tx, ty, brush, drawCol);
    }
    drawStrokes[slot] = {true, p.id, tx, ty};
  }
  if (beganDraw) {
    tft.clearClipRect();
    tft.endWrite();
  }
  for (int s = 0; s < MAX_TOUCH; s++) {
    if (drawStrokes[s].active && !strokeUsed[s]) drawStrokes[s].active = false;
  }
}

// ---------------------------------------------------------------- gallery
// The saved drawings, newest first, 6 to a page. Tap one to keep drawing on it;
// the arrow at the top left goes back to the drawing you had. With more than one
// page, the arrows at the top right flip pages and the dots show which page.
static const int TH_W = 240, TH_H = CANVAS_H * TH_W / SCREEN_W;  // 0.3 scale
static const int PER_PAGE = 6;
static const int PREV_BX = 680, NEXT_BX = 760;
static int galleryPage = 0;
static int thumbX(int i) { return 20 + (i % 3) * (TH_W + 20); }
static int thumbY(int i) { return BAR + (CANVAS_H - 2 * TH_H - 44) / 2 + (i / 3) * (TH_H + 44); }
static int galleryPages() { return max(1, ((int)saveIds.size() + PER_PAGE - 1) / PER_PAGE); }
static int pageCount(int page) { return min(PER_PAGE, (int)saveIds.size() - page * PER_PAGE); }

static void drawBackButton() {
  int bx = 40, by = BAR / 2;
  gfx->fillCircle(bx, by, 24, TFT_WHITE);
  gfx->fillTriangle(bx - 16, by, bx - 2, by - 14, bx - 2, by + 14, C_WALL);
  gfx->fillRoundRect(bx - 4, by - 5, 20, 10, 3, C_WALL);
}

// page arrow: dir -1 = previous, +1 = next; faded when there's no page that way
static void drawPageArrow(int bx, int dir, bool active) {
  int by = BAR / 2;
  gfx->fillCircle(bx, by, 24, active ? TFT_WHITE : C_BG);
  uint16_t col = active ? C_WALL : C_BAR;
  gfx->fillTriangle(bx + dir * 12, by, bx - dir * 8, by - 14, bx - dir * 8, by + 14, col);
}

// Delete button in each picture's top right corner. It takes two taps so little
// fingers don't delete by accident: the first turns it big and red ("armed"),
// a second tap within 3 seconds deletes; otherwise it goes back to normal.
static int armedSlot = -1;  // slot on this page whose X is armed, or -1
static uint32_t armedAt = 0;
static const uint32_t ARM_MS = 3000;
static void deleteXCenter(int slot, int &cx, int &cy) {
  cx = thumbX(slot) + TH_W - 10;
  cy = thumbY(slot) + 10;
}

static void drawDeleteX(int slot, bool armed) {
  int cx, cy;
  deleteXCenter(slot, cx, cy);
  int r = armed ? 21 : 16, a = armed ? 8 : 6;
  gfx->fillCircle(cx, cy, r, armed ? RAINBOW[0] : TFT_WHITE);
  if (!armed) gfx->drawCircle(cx, cy, r, C_DARK);
  uint16_t col = armed ? TFT_WHITE : C_DARK;
  gfx->drawWideLine(cx - a, cy - a, cx + a, cy + a, armed ? 3 : 2, col);
  gfx->drawWideLine(cx - a, cy + a, cx + a, cy - a, armed ? 3 : 2, col);
}

static void drawThumb(int slot, int index) {
  int x = thumbX(slot), y = thumbY(slot);
  gfx->fillRoundRect(x - 8, y - 8, TH_W + 16, TH_H + 16, 12, RAINBOW[index % 7]);
  if (!store || !readDrawing(*store, savePath(saveIds[index]), loadIdx)) {
    gfx->fillRect(x, y, TH_W, TH_H, TFT_WHITE);
  } else {
    static uint16_t row[TH_W];
    for (int ty = 0; ty < TH_H; ty++) {
      const uint8_t *src = loadIdx + (ty * CANVAS_H / TH_H) * SCREEN_W;
      for (int tx = 0; tx < TH_W; tx++) row[tx] = pal565[src[tx * SCREEN_W / TH_W]];
      gfx->pushImage(x, y + ty, TH_W, 1, (lgfx::rgb565_t *)row);
    }
  }
  drawDeleteX(slot, false);
}

// put an armed X back to normal (redraws just that picture, off-screen first)
static void disarmDelete() {
  if (armedSlot < 0) return;
  int slot = armedSlot;
  armedSlot = -1;
  bool off = offscreenBegin();
  drawThumb(slot, galleryPage * PER_PAGE + slot);
  if (off) {
    int y = thumbY(slot) - 12;  // the armed X pokes a few pixels past the frame
    offscreenShow(y, TH_H + 24);
  }
}

static void renderGalleryPage() {
  int pages = galleryPages();
  gfx->startWrite();
  gfx->fillScreen(C_BG);
  gfx->fillRect(0, 0, SCREEN_W, BAR, C_BAR);
  drawBackButton();
  if (pages > 1) {
    // the arrows wrap around (next on the last page goes to the first), so both always work
    drawPageArrow(PREV_BX, -1, true);
    drawPageArrow(NEXT_BX, +1, true);
    if (pages <= 12) {  // a dot per page
      int spacing = 28;
      int x0 = 370 - (pages - 1) * spacing / 2;
      for (int p = 0; p < pages; p++)
        gfx->fillCircle(x0 + p * spacing, BAR / 2, p == galleryPage ? 9 : 5,
                       p == galleryPage ? TFT_WHITE : C_BG);
    } else {            // too many for dots: "3 / 40"
      char buf[16];
      snprintf(buf, sizeof(buf), "%d / %d", galleryPage + 1, pages);
      gfx->setFont(&fonts::FreeSansBold12pt7b);
      gfx->setTextDatum(textdatum_t::middle_center);
      gfx->setTextColor(TFT_WHITE);
      gfx->drawString(buf, 370, BAR / 2 + 1);
    }
  }
  gfx->endWrite();
  if (saveIds.empty()) {  // nothing saved yet: a big empty picture frame
    int cx = SCREEN_W / 2, cy = BAR + CANVAS_H / 2;
    gfx->startWrite();
    gfx->fillRoundRect(cx - 130, cy - 100, 260, 200, 20, C_WALL);
    gfx->fillRoundRect(cx - 110, cy - 80, 220, 160, 10, C_FLOOR);
    drawSaveIcon(cx, cy);
    gfx->endWrite();
    return;
  }
  int n = pageCount(galleryPage);
  for (int i = 0; i < n; i++) drawThumb(i, galleryPage * PER_PAGE + i);
}

// the whole page is built off-screen and shown in one go
static void drawGalleryPage() {
  armedSlot = -1;
  bool off = offscreenBegin();
  renderGalleryPage();
  if (off) offscreenShow(0, SCREEN_H);
}

static void startGallery() {
  app = APP_GALLERY;
  suppressActiveFingers();
  chooseStore();
  galleryPage = 0;
  drawGalleryPage();
}

static void deleteDrawing(int slot) {
  int index = galleryPage * PER_PAGE + slot;
  if (index < 0 || index >= (int)saveIds.size()) return;
  uint32_t gen = storeGen;
  int id = saveIds[index];
  chooseStore();
  if (!store || storeGen != gen || !store->remove(savePath(id))) {
    playSound(SND_NOPE);
    if (galleryPage >= galleryPages()) galleryPage = galleryPages() - 1;
    drawGalleryPage();
    return;
  }
  saveIds.erase(saveIds.begin() + index);
  if (galleryPage >= galleryPages()) galleryPage = galleryPages() - 1;
  playSound(SND_CLEAR);
  drawGalleryPage();
}

static void galleryTick(const TouchFrame &tf) {
  if (armedSlot >= 0 && millis() - armedAt > ARM_MS) disarmDelete();
  int n = pageCount(galleryPage);
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (!p.pressed || p.ignored) continue;
    int32_t tx = p.x, ty = p.y;
    for (int i = 0; i < n; i++) {  // delete X (checked before the picture under it)
      int cx, cy;
      deleteXCenter(i, cx, cy);
      int dx = tx - cx, dy = ty - cy;
      if (dx * dx + dy * dy < 28 * 28) {
        suppressFinger(p.id);
        if (armedSlot == i) { deleteDrawing(i); return; }
        disarmDelete();
        armedSlot = i;
        armedAt = millis();
        tft.startWrite();
        drawDeleteX(i, true);
        tft.endWrite();
        playSound(SND_NOPE);
        return;
      }
    }
    disarmDelete();  // tapping anywhere else cancels
    if (homePressed(tf)) { playSound(SND_TAP); resumeDraw(true); return; }
    int pages = galleryPages();
    if (pages > 1 && barButtonPressed(tf, PREV_BX)) {
      galleryPage = (galleryPage + pages - 1) % pages;  // wraps to the last page
      playSound(SND_FLIP);
      drawGalleryPage();
      return;
    }
    if (pages > 1 && barButtonPressed(tf, NEXT_BX)) {
      galleryPage = (galleryPage + 1) % pages;  // wraps to the first page
      playSound(SND_FLIP);
      drawGalleryPage();
      return;
    }
    for (int i = 0; i < n; i++) {
      int x = thumbX(i), y = thumbY(i);
      if (tx >= x - 8 && tx < x + TH_W + 8 && ty >= y - 8 && ty < y + TH_H + 8) {
        int index = galleryPage * PER_PAGE + i;
        uint32_t gen = storeGen;
        chooseStore();
        if (store && storeGen == gen && index < (int)saveIds.size() && loadIdx &&
            readDrawing(*store, savePath(saveIds[index]), loadIdx)) {
          memcpy(canvasIdx, loadIdx, CANVAS_PX);
          playSound(SND_FLIP);
          resumeDraw(false);
        } else {
          playSound(SND_NOPE);
          if (storeGen != gen) {
            galleryPage = 0;
            drawGalleryPage();
          }
        }
        return;
      }
    }
  }
}

// ---------------------------------------------------------------- bubbles app
struct Bubble {
  float x, y, vy, phase, baseX;
  int r, col, popT;
  int drawnX, drawnY, eraseR;
};
#define NB 8
static Bubble bubbles[NB];
static uint32_t lastFrame = 0;
static uint16_t C_BUB_BG;

static void spawnBubble(Bubble &b, bool atBottom) {
  b.r = 40 + esp_random() % 35;
  b.baseX = b.r + esp_random() % (SCREEN_W - 2 * b.r);
  b.x = b.baseX;
  b.y = atBottom ? SCREEN_H + b.r + esp_random() % 150 : BAR + b.r + esp_random() % (SCREEN_H - BAR - b.r);
  b.vy = 1.0f + (esp_random() % 100) / 70.0f;
  b.phase = (esp_random() % 628) / 100.0f;
  b.col = esp_random() % 7;
  b.popT = 0;
}

static LGFX_Sprite patch(&tft);  // off-screen buffer in PSRAM

static int burstRadius(const Bubble &b) { return b.r * 0.5f + b.popT * 7 + 16; }

// draw one bubble (or its pop burst) onto a target, shifted by (ox, oy)
static void renderBubble(lgfx::LovyanGFX &g, const Bubble &b, int ox, int oy) {
  int x = (int)b.x + ox, y = (int)b.y + oy;
  if (b.popT > 0) {
    float r0 = b.r * 0.5f + b.popT * 7, r1 = r0 + 16;
    for (int k = 0; k < 8; k++) {
      float a = k * PI / 4;
      g.drawWideLine(x + cosf(a) * r0, y + sinf(a) * r0, x + cosf(a) * r1, y + sinf(a) * r1, 4, RAINBOW[b.col]);
    }
  } else {
    drawBubble(g, x, y, b.r, RAINBOW[b.col]);
  }
}

static void startBubbles() {
  patch.setPsram(true);
  patch.setColorDepth(16);
  C_BUB_BG = pcol(156, 228, 255);
  tft.startWrite();
  tft.fillScreen(C_BUB_BG);
  drawPlainBar();
  tft.endWrite();
  for (int i = 0; i < NB; i++) {
    spawnBubble(bubbles[i], false);
    bubbles[i].eraseR = 0;
  }
}

static void bubblesTick(const TouchFrame &tf) {
  if (homePressed(tf)) { playSound(SND_TAP); enterApp(APP_HOME); return; }
  // All 5 fingers pop bubbles simultaneously!
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (p.ignored || p.y <= BAR) continue;
    for (int i = 0; i < NB; i++) {
      Bubble &b = bubbles[i];
      float dx = p.x - b.x, dy = p.y - b.y;
      if (b.popT == 0 && dx * dx + dy * dy < (b.r + 12) * (b.r + 12)) {
        b.popT = 1;
        playSound(SND_POP, 190 - b.r * 1.5f);  // big bubbles pop lower
      }
    }
  }
  if (millis() - lastFrame < 33) return;
  lastFrame = millis();

  // 1) move everything and work out how big each one is now (0 = nothing visible)
  int oldX[NB], oldY[NB], oldR[NB], newR[NB];
  for (int i = 0; i < NB; i++) {
    Bubble &b = bubbles[i];
    oldX[i] = b.drawnX; oldY[i] = b.drawnY; oldR[i] = b.eraseR;
    newR[i] = 0;
    if (b.popT > 0) {
      b.popT++;
      if (b.popT > 7) spawnBubble(b, true);
      else newR[i] = burstRadius(b) + 7;
    } else {
      b.y -= b.vy;
      b.phase += 0.05f;
      b.x = b.baseX + sinf(b.phase) * 14;
      if (b.y + b.r < BAR) spawnBubble(b, true);
      else if (b.y - b.r <= SCREEN_H) newR[i] = b.r + 2;
    }
  }

  // 2) for each bubble, redraw the patch covering where it was and where it is now.
  //    The patch is drawn off-screen first and copied in one go, so nothing blinks.
  tft.startWrite();
  tft.setClipRect(0, BAR, SCREEN_W, SCREEN_H - BAR);
  for (int i = 0; i < NB; i++) {
    Bubble &b = bubbles[i];
    int x0 = SCREEN_W, y0 = SCREEN_H, x1 = 0, y1 = 0;
    if (oldR[i]) { x0 = oldX[i] - oldR[i]; y0 = oldY[i] - oldR[i]; x1 = oldX[i] + oldR[i]; y1 = oldY[i] + oldR[i]; }
    if (newR[i]) {
      x0 = min(x0, (int)b.x - newR[i]); y0 = min(y0, (int)b.y - newR[i]);
      x1 = max(x1, (int)b.x + newR[i]); y1 = max(y1, (int)b.y + newR[i]);
    }
    x0 = max(x0, 0); y0 = max(y0, BAR); x1 = min(x1, SCREEN_W); y1 = min(y1, SCREEN_H);
    if (x1 <= x0 || y1 <= y0) {
      b.drawnX = (int)b.x;
      b.drawnY = (int)b.y;
      b.eraseR = newR[i];
      continue;
    }
    if (!patch.createSprite(x1 - x0, y1 - y0)) continue;  // keep old erase bounds so no ghost remains
    patch.fillScreen(C_BUB_BG);
    for (int k = 0; k < NB; k++)
      if (newR[k]) renderBubble(patch, bubbles[k], -x0, -y0);
    patch.pushSprite(x0, y0);
    patch.deleteSprite();
    b.drawnX = (int)b.x;
    b.drawnY = (int)b.y;
    b.eraseR = newR[i];
  }
  tft.clearClipRect();
  tft.endWrite();
}

// ---------------------------------------------------------------- memory app
// Difficulty L / M / H: L switches between 2 and 3 pairs, M between 3 and 4,
// H between 5 and 6. Easier levels also leave a wrong pair face up longer.
static const uint8_t MEM_PAIRS[3][2] = {{2, 3}, {3, 4}, {5, 6}};
static const uint16_t MEM_SHOW_MS[3] = {1500, 1100, 1000};
static int memDiff = 1;  // 0 L, 1 M, 2 H (remembered)
static int memSym[12];
static uint8_t memState[12];  // 0 face down, 1 face up, 2 matched
static int memN, memCols, memFirst, memSecond, memRound = 0;
static bool memWaitingFlip = false;
static uint32_t memFlipStart = 0;
static int cardW, cardH;

static int cardX(int i) { return 20 + (i % memCols) * (cardW + 20); }
static int cardY(int i) { return BAR + 20 + (i / memCols) * (cardH + 20); }

static void drawCard(int i) {
  int x = cardX(i), y = cardY(i);
  tft.startWrite();
  if (memState[i] == 0) {
    tft.fillRoundRect(x, y, cardW, cardH, 20, C_WALL);
    tft.fillRoundRect(x + 10, y + 10, cardW - 20, cardH - 20, 14, pcol(176, 86, 248));
    tft.setFont(&fonts::FreeSansBold24pt7b);
    tft.setTextDatum(textdatum_t::middle_center);
    tft.setTextColor(TFT_WHITE);
    tft.setTextSize(2);
    tft.drawString("?", x + cardW / 2, y + cardH / 2);
    tft.setTextSize(1);
  } else {
    tft.fillRoundRect(x, y, cardW, cardH, 20, memState[i] == 2 ? RAINBOW[3] : C_WALL);
    tft.fillRoundRect(x + 8, y + 8, cardW - 16, cardH - 16, 14, TFT_WHITE);
    drawSymbol(memSym[i], x + cardW / 2, y + cardH / 2, min(cardW, cardH) * 0.36f);
  }
  tft.endWrite();
}

static void startMemory() {
  int pairs = MEM_PAIRS[memDiff][memRound % 2];
  memN = pairs * 2;
  memCols = pairs;
  cardW = (SCREEN_W - 40 - (memCols - 1) * 20) / memCols;
  cardH = (SCREEN_H - BAR - 40 - 20) / 2;
  int syms[6] = {0, 1, 2, 3, 4, 5};
  for (int i = 5; i > 0; i--) { int j = esp_random() % (i + 1); int t = syms[i]; syms[i] = syms[j]; syms[j] = t; }
  for (int i = 0; i < memN; i++) memSym[i] = syms[i / 2];
  for (int i = memN - 1; i > 0; i--) { int j = esp_random() % (i + 1); int t = memSym[i]; memSym[i] = memSym[j]; memSym[j] = t; }
  for (int i = 0; i < memN; i++) memState[i] = 0;
  memFirst = memSecond = -1;
  memWaitingFlip = false;
  tft.startWrite();
  tft.fillScreen(C_BG);
  drawPlainBar();
  drawDiffButtons(memDiff);
  tft.endWrite();
  for (int i = 0; i < memN; i++) drawCard(i);
}

static void memoryTick(const TouchFrame &tf) {
  if (homePressed(tf)) { playSound(SND_TAP); enterApp(APP_HOME); return; }
  int dl = diffPressed(tf);
  if (dl >= 0) {
    playSound(SND_TAP);
    if (dl != memDiff) {  // new difficulty: deal a new game
      memDiff = dl;
      markPrefsDirty();
      memRound = 0;
      startMemory();
    }
    return;
  }
  if (memWaitingFlip && millis() - memFlipStart >= MEM_SHOW_MS[memDiff]) {  // not a match: turn both back over
    memState[memFirst] = memState[memSecond] = 0;
    playSound(SND_NOPE);
    drawCard(memFirst);
    drawCard(memSecond);
    memFirst = memSecond = -1;
    memWaitingFlip = false;
  }
  if (memWaitingFlip) return;
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (!p.pressed || p.ignored || p.y < BAR) continue;
    int32_t tx = p.x, ty = p.y;
    for (int i = 0; i < memN; i++) {
      int x = cardX(i), y = cardY(i);
      if (tx < x || tx >= x + cardW || ty < y || ty >= y + cardH || memState[i] != 0) continue;
      suppressFinger(p.id);
      memState[i] = 1;
      playSound(SND_FLIP);
      drawCard(i);
      if (memFirst < 0) { memFirst = i; return; }
      memSecond = i;
      if (memSym[memFirst] == memSym[memSecond]) {
        memState[memFirst] = memState[memSecond] = 2;
        playSound(SND_MATCH);
        drawCard(memFirst);
        drawCard(memSecond);
        memFirst = memSecond = -1;
        bool done = true;
        for (int k = 0; k < memN; k++) if (memState[k] != 2) done = false;
        if (done) {
          delay(500);
          playSound(SND_WIN);
          confetti(120);
          tft.startWrite();
          tft.fillCircle(SCREEN_W / 2, (SCREEN_H + BAR) / 2, 140, TFT_WHITE);
          drawStar(SCREEN_W / 2, (SCREEN_H + BAR) / 2, 125, C_FACE, C_FACE_EDGE);
          tft.endWrite();
          delay(1800);
          memRound++;
          startMemory();
          suppressActiveFingers();
        }
      } else {
        memWaitingFlip = true;
        memFlipStart = millis();
      }
      return;
    }
  }
}

// ---------------------------------------------------------------- piano app
// 8 giant rainbow xylophone bars (C5..C6), 3 fun voices, drag glissando,
// and a non-blocking play-along song button.
static const int PIANO_N = 8;
static const int PIANO_KW = 92, PIANO_GAP = 6, PIANO_X0 = 11;
static const uint16_t PIANO_PITCH[PIANO_N] = {100, 112, 126, 133, 150, 168, 189, 200};
static const char *const PIANO_NOTES[PIANO_N] = {"C", "D", "E", "F", "G", "A", "B", "C"};

static int pianoVoice = 0;  // 0 Xylo, 1 Boing, 2 Silly
struct PianoFinger { bool active; int16_t id; int8_t lastKey; };
static PianoFinger pianoFingers[MAX_TOUCH] = {};
static uint32_t pianoLitUntil[PIANO_N] = {};
static bool pianoLitState[PIANO_N] = {};

// Two classic toddler tunes (index 0..7 -> C5..C6, 255 -> short pause)
struct SongNote { uint8_t key; uint16_t ms; };
static const SongNote SONG_TWINKLE[] = {
  {0, 340}, {0, 340}, {4, 340}, {4, 340}, {5, 340}, {5, 340}, {4, 620},
  {3, 340}, {3, 340}, {2, 340}, {2, 340}, {1, 340}, {1, 340}, {0, 680}
};
static const SongNote SONG_MARY[] = {
  {2, 330}, {1, 330}, {0, 330}, {1, 330}, {2, 330}, {2, 330}, {2, 600},
  {1, 330}, {1, 330}, {1, 600}, {2, 330}, {4, 330}, {4, 680}
};
static bool pianoSongOn = false;
static int pianoSongId = 0;
static int pianoSongIdx = 0;
static uint32_t pianoNextNoteMs = 0;

static int pianoKeyX(int i) { return PIANO_X0 + i * (PIANO_KW + PIANO_GAP); }
static int pianoKeyH(int i) { return 356 - i * 16; }
static int pianoKeyY(int i) { return (BAR + SCREEN_H) / 2 + 10 - pianoKeyH(i) / 2; }
static int pianoVoiceBtnX(int m) { return 255 + m * 104; }
static const int PIANO_SONG_BX = SCREEN_W - 60;

static uint16_t pianoKeyColor(int i) {
  return i < 7 ? RAINBOW[i] : pcol(255, 52, 134);
}

static void drawPianoBar() {
  int by = BAR / 2;
  tft.fillRect(0, 0, SCREEN_W, BAR, C_BAR);
  drawHomeButton();

  // 3 instrument voice buttons (picture icons, no reading needed)
  for (int m = 0; m < 3; m++) {
    int bx = pianoVoiceBtnX(m);
    bool sel = (m == pianoVoice);
    tft.fillCircle(bx, by, 26, sel ? C_FACE : TFT_WHITE);
    tft.fillCircle(bx, by, 22, sel ? C_WALL : TFT_WHITE);
    uint16_t fg = sel ? TFT_WHITE : C_WALL;
    if (m == 0) {  // Xylo: 3 mini rainbow bars
      tft.fillRoundRect(bx - 13, by - 12, 7, 24, 2, RAINBOW[0]);
      tft.fillRoundRect(bx - 3, by - 9, 7, 18, 2, RAINBOW[2]);
      tft.fillRoundRect(bx + 7, by - 6, 7, 12, 2, RAINBOW[4]);
    } else if (m == 1) {  // Boing: spring coil zigzag
      tft.drawWideLine(bx - 10, by - 11, bx + 10, by - 6, 3, fg);
      tft.drawWideLine(bx + 10, by - 6, bx - 10, by, 3, fg);
      tft.drawWideLine(bx - 10, by, bx + 10, by + 6, 3, fg);
      tft.drawWideLine(bx + 10, by + 6, bx - 10, by + 11, 3, fg);
    } else {  // Silly: grinning face
      tft.fillCircle(bx, by, 14, C_FACE);
      tft.fillCircle(bx - 5, by - 4, 2, C_DARK);
      tft.fillCircle(bx + 5, by - 4, 2, C_DARK);
      tft.fillArc(bx, by + 1, 9, 6, 15, 165, C_DARK);
      tft.fillCircle(bx + 3, by + 8, 3, RAINBOW[6]);
    }
  }

  // Play Song button (beamed music note)
  int sx = PIANO_SONG_BX;
  tft.fillCircle(sx, by, 26, pianoSongOn ? C_FACE : TFT_WHITE);
  tft.fillCircle(sx, by, 22, pianoSongOn ? RAINBOW[6] : C_FACE);
  uint16_t nf = pianoSongOn ? TFT_WHITE : C_WALL;
  tft.fillCircle(sx - 6, by + 8, 5, nf);
  tft.fillCircle(sx + 8, by + 5, 5, nf);
  tft.fillRect(sx - 3, by - 10, 3, 18, nf);
  tft.fillRect(sx + 11, by - 13, 3, 18, nf);
  tft.drawWideLine(sx - 2, by - 10, sx + 12, by - 13, 4, nf);
}

static void drawPianoKey(int i, bool lit) {
  int x = pianoKeyX(i), y = pianoKeyY(i), h = pianoKeyH(i);
  uint16_t bg = pcol(76, 98, 184);
  uint16_t col = pianoKeyColor(i);
  uint16_t rail = pcol(226, 176, 104);
  uint16_t shadow = pcol(36, 48, 110);

  // Clear star halo zone above the key cleanly
  int starTop = max(BAR + 1, y - 34);
  tft.fillRect(x - 2, starTop, PIANO_KW + 4, y - starTop, bg);

  // Redraw rails right behind key edges if needed
  tft.fillRect(x - 2, 164, PIANO_KW + 4, 22, rail);
  tft.fillRect(x - 2, 366, PIANO_KW + 4, 22, rail);

  // Subtle drop shadow + key body
  tft.fillRoundRect(x + 3, y + 5, PIANO_KW, h, 20, shadow);
  if (lit) {
    tft.fillRoundRect(x - 2, y - 2, PIANO_KW + 4, h + 4, 22, TFT_WHITE);
    tft.fillRoundRect(x + 3, y + 3, PIANO_KW - 6, h - 6, 17, col);
    tft.fillRoundRect(x + 12, y + 12, PIANO_KW - 24, h - 24, 12, TFT_WHITE);
    tft.fillRoundRect(x + 18, y + 18, PIANO_KW - 36, h - 36, 9, col);
    // Floating sparkle star right above the struck key
    int sy = max(BAR + 18, y - 18);
    drawStar(x + PIANO_KW / 2, sy, 15, C_FACE, C_FACE_EDGE);
  } else {
    tft.fillRoundRect(x, y, PIANO_KW, h, 20, col);
    // Glossy white highlight streak down the left side
    tft.fillRoundRect(x + 10, y + 14, 11, h - 28, 5, TFT_WHITE);
  }

  // Cute xylophone mounting pegs (top & bottom)
  tft.fillCircle(x + PIANO_KW / 2, y + 24, 9, TFT_WHITE);
  tft.fillCircle(x + PIANO_KW / 2, y + 24, 5, C_DARK);
  tft.fillCircle(x + PIANO_KW / 2, y + h - 24, 9, TFT_WHITE);
  tft.fillCircle(x + PIANO_KW / 2, y + h - 24, 5, C_DARK);

  // Bold note letter
  tft.setFont(&fonts::FreeSansBold24pt7b);
  tft.setTextDatum(textdatum_t::middle_center);
  tft.setTextColor(lit ? C_DARK : TFT_WHITE);
  tft.drawString(PIANO_NOTES[i], x + PIANO_KW / 2, y + h / 2);
}

static void triggerPianoKey(int i) {
  if (i < 0 || i >= PIANO_N) return;
  static const Snd voices[3] = {SND_XYLO, SND_BOING, SND_SILLY};
  playSound(voices[pianoVoice], PIANO_PITCH[i]);
  pianoLitUntil[i] = millis() + 190;
  if (!pianoLitState[i]) {
    pianoLitState[i] = true;
    tft.startWrite();
    drawPianoKey(i, true);
    tft.endWrite();
  }
}

static void startPiano() {
  for (int i = 0; i < MAX_TOUCH; i++) pianoFingers[i].active = false;
  pianoSongOn = false;
  for (int i = 0; i < PIANO_N; i++) {
    pianoLitUntil[i] = 0;
    pianoLitState[i] = false;
  }
  uint16_t bg = pcol(76, 98, 184);
  uint16_t rail = pcol(226, 176, 104);
  tft.startWrite();
  tft.fillScreen(bg);
  tft.fillRoundRect(6, 164, SCREEN_W - 12, 22, 10, rail);
  tft.fillRoundRect(6, 366, SCREEN_W - 12, 22, 10, rail);
  drawPianoBar();
  for (int i = 0; i < PIANO_N; i++) drawPianoKey(i, false);
  tft.endWrite();
}

static void pianoTick(const TouchFrame &tf) {
  if (homePressed(tf)) {
    pianoSongOn = false;
    playSound(SND_TAP);
    enterApp(APP_HOME);
    return;
  }

  // Top bar controls (work even while another hand is holding keys!)
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (!p.pressed || p.ignored || p.y >= BAR) continue;
    suppressFinger(p.id);
    for (int m = 0; m < 3; m++) {
      if (abs(p.x - pianoVoiceBtnX(m)) < 32) {
        pianoVoice = m;
        tft.startWrite();
        drawPianoBar();
        tft.endWrite();
        triggerPianoKey(m == 0 ? 4 : (m == 1 ? 2 : 5));
        return;
      }
    }
    if (abs(p.x - PIANO_SONG_BX) < 34) {
      pianoSongOn = !pianoSongOn;
      if (pianoSongOn) {
        pianoSongIdx = 0;
        pianoNextNoteMs = millis();
      }
      tft.startWrite();
      drawPianoBar();
      tft.endWrite();
      if (!pianoSongOn) playSound(SND_TAP);
      return;
    }
  }

  // Un-light keys cleanly after flash duration
  uint32_t now = millis();
  for (int i = 0; i < PIANO_N; i++) {
    if (pianoLitState[i] && now >= pianoLitUntil[i]) {
      pianoLitState[i] = false;
      tft.startWrite();
      drawPianoKey(i, false);
      tft.endWrite();
    }
  }

  // 5-finger polyphonic chord play & independent glissando across the 8 rainbow bars
  bool used[MAX_TOUCH] = {};
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (p.ignored || p.y < BAR) continue;
    int hit = -1;
    for (int i = 0; i < PIANO_N; i++) {
      int kx = pianoKeyX(i);
      if (p.x >= kx - 3 && p.x < kx + PIANO_KW + 3) { hit = i; break; }
    }
    int slot = -1;
    for (int s = 0; s < MAX_TOUCH; s++) {
      if (pianoFingers[s].active && !used[s] && pianoFingers[s].id == p.id) {
        slot = s;
        break;
      }
    }
    bool isNew = (slot < 0);
    if (isNew) {
      for (int s = 0; s < MAX_TOUCH; s++) {
        if (!pianoFingers[s].active && !used[s]) { slot = s; break; }
      }
      if (slot < 0) continue;
      pianoFingers[slot] = {true, p.id, -1};
    }
    used[slot] = true;

    if (hit >= 0 && (isNew || p.pressed || hit != pianoFingers[slot].lastKey)) {
      if (pianoSongOn) {
        pianoSongOn = false;
        tft.startWrite();
        drawPianoBar();
        tft.endWrite();
      }
      pianoFingers[slot].lastKey = (int8_t)hit;
      triggerPianoKey(hit);
    } else if (hit < 0) {
      pianoFingers[slot].lastKey = -1;
    }
  }
  for (int s = 0; s < MAX_TOUCH; s++) {
    if (pianoFingers[s].active && !used[s]) pianoFingers[s].active = false;
  }

  // Non-blocking auto-play song mode
  if (pianoSongOn && now >= pianoNextNoteMs) {
    const SongNote *song = (pianoSongId == 0) ? SONG_TWINKLE : SONG_MARY;
    int len = (pianoSongId == 0) ? (int)(sizeof(SONG_TWINKLE) / sizeof(SONG_TWINKLE[0]))
                                 : (int)(sizeof(SONG_MARY) / sizeof(SONG_MARY[0]));
    if (pianoSongIdx < len) {
      triggerPianoKey(song[pianoSongIdx].key);
      pianoNextNoteMs = now + song[pianoSongIdx].ms;
      pianoSongIdx++;
    } else {
      pianoSongOn = false;
      pianoSongId = (pianoSongId + 1) % 2;
      tft.startWrite();
      drawPianoBar();
      tft.endWrite();
    }
  }
}

// ---------------------------------------------------------------- fireworks app
// High-contrast starry midnight sky rendered tear-free via PSRAM screenSpr.
// Tap anywhere to launch rockets (4 rainbow burst styles), drag for magic-wand
// fairy dust, or tap the center Grand Finale button for a 6-rocket celebration!
struct FwRocket { float x, y, vx, vy, ty; uint16_t col; uint8_t style; bool active; };
struct FwPart   { float x, y, vx, vy; uint16_t col; uint8_t life, maxLife, sz; bool sparkle; };
struct FwRing   { float x, y, r, maxR; uint16_t col; bool active; };

static const int MAX_FW_ROCKETS = 12;
static const int MAX_FW_PARTS   = 200;
static const int MAX_FW_RINGS   = 12;
static const int MAX_FW_STARS   = 36;

static FwRocket fwRockets[MAX_FW_ROCKETS];
static FwPart   fwParts[MAX_FW_PARTS];
static FwRing   fwRings[MAX_FW_RINGS];
static int16_t  fwStarX[MAX_FW_STARS], fwStarY[MAX_FW_STARS];
static uint8_t  fwStarPhase[MAX_FW_STARS];
static uint8_t  fwStyle = 0;
static uint32_t fwFrameMs = 0;
static int      fwFinaleLeft = 0;
static uint32_t fwFinaleNextMs = 0;
struct FwWandFinger { bool active; int16_t id; int32_t lastX, lastY; };
static FwWandFinger fwWands[MAX_TOUCH] = {};
static uint32_t fwWandSndMs = 0;

static void spawnFwPart(float x, float y, float vx, float vy, uint16_t col, uint8_t life, uint8_t sz, bool sparkle) {
  for (int i = 0; i < MAX_FW_PARTS; i++) {
    if (fwParts[i].life == 0) {
      fwParts[i] = {x, y, vx, vy, col, life, life, sz, sparkle};
      return;
    }
  }
}

static void spawnFwRing(float x, float y, float maxR, uint16_t col) {
  for (int i = 0; i < MAX_FW_RINGS; i++) {
    if (!fwRings[i].active) {
      fwRings[i] = {x, y, 6.0f, maxR, col, true};
      return;
    }
  }
}

static void launchFirework(int32_t tx, int32_t ty, int8_t forcedStyle = -1) {
  int slot = -1;
  for (int i = 0; i < MAX_FW_ROCKETS; i++) {
    if (!fwRockets[i].active) { slot = i; break; }
  }
  if (slot < 0) return;

  float targetX = constrain((int)tx, 56, SCREEN_W - 56);
  float targetY = constrain((int)ty, BAR + 48, SCREEN_H - 96);
  float startX  = constrain((int)(targetX + random(-46, 47)), 40, SCREEN_W - 40);
  float startY  = SCREEN_H - 4;
  float frames  = max(10.0f, (startY - targetY) / 14.0f);
  uint8_t st    = (forcedStyle >= 0) ? (uint8_t)forcedStyle : (fwStyle++ % 4);

  fwRockets[slot] = {startX, startY, (targetX - startX) / frames, -(startY - targetY) / frames,
                     targetY, RAINBOW[random(7)], st, true};
  playSound(SND_ROCKET, 92 + random(24));
}

static void explodeFirework(const FwRocket &rk) {
  playSound(SND_BOOM, 88 + random(26));
  spawnFwRing(rk.x, rk.y, 76.0f, rk.col);

  switch (rk.style) {
    case 0: {  // Rainbow Chrysanthemum
      for (int i = 0; i < 20; i++) {
        float a = i * (2.0f * PI / 20.0f) + random(-8, 9) * 0.01f;
        float sp = 4.6f + random(22) * 0.1f;
        spawnFwPart(rk.x, rk.y, cosf(a) * sp, sinf(a) * sp, RAINBOW[i % 7], 28 + random(10), 5, true);
      }
      for (int i = 0; i < 10; i++) {
        float a = i * (2.0f * PI / 10.0f) + 0.15f;
        float sp = 2.4f + random(10) * 0.1f;
        spawnFwPart(rk.x, rk.y, cosf(a) * sp, sinf(a) * sp, C_FACE, 22 + random(8), 4, false);
      }
      break;
    }
    case 1: {  // Giant Glowing 5-Pointed Star
      for (int i = 0; i < 30; i++) {
        float a = -PI / 2.0f + i * (2.0f * PI / 30.0f);
        int seg = i % 6;
        float rad = (seg == 0) ? 6.4f : (seg == 1 || seg == 5) ? 4.6f : (seg == 2 || seg == 4) ? 3.2f : 2.6f;
        uint16_t c = (seg == 0) ? TFT_WHITE : ((i & 1) ? C_FACE : rk.col);
        spawnFwPart(rk.x, rk.y, cosf(a) * rad, sinf(a) * rad, c, 32 + random(8), 5, true);
      }
      break;
    }
    case 2: {  // Double Neon Ring
      uint16_t c1 = RAINBOW[4], c2 = RAINBOW[6];
      if (random(2)) { c1 = RAINBOW[3]; c2 = RAINBOW[2]; }
      spawnFwRing(rk.x, rk.y, 108.0f, c2);
      for (int i = 0; i < 18; i++) {
        float a = i * (2.0f * PI / 18.0f);
        spawnFwPart(rk.x, rk.y, cosf(a) * 5.8f, sinf(a) * 5.8f, c1, 30, 5, true);
      }
      for (int i = 0; i < 12; i++) {
        float a = i * (2.0f * PI / 12.0f) + 0.2f;
        spawnFwPart(rk.x, rk.y, cosf(a) * 3.1f, sinf(a) * 3.1f, c2, 26, 4, true);
      }
      break;
    }
    default: {  // Giant Glowing Candy Heart
      for (int i = 0; i < 28; i++) {
        float t = i * (2.0f * PI / 28.0f);
        float st = sinf(t);
        float hx = 16.0f * st * st * st;
        float hy = -(13.0f * cosf(t) - 5.0f * cosf(2.0f * t) - 2.0f * cosf(3.0f * t) - cosf(4.0f * t));
        uint16_t c = (i % 3 == 0) ? TFT_WHITE : ((i & 1) ? C_STAR : RAINBOW[0]);
        spawnFwPart(rk.x, rk.y, hx * 0.34f, hy * 0.34f, c, 34 + random(6), 5, true);
      }
      break;
    }
  }
}

static void drawFireworksBar() {
  uint16_t barBg = pcol(28, 34, 96);
  tft.fillRect(0, 0, SCREEN_W, BAR, barBg);
  tft.fillRect(0, BAR - 2, SCREEN_W, 2, C_FACE);
  drawHomeButton();

  // Giant festive Grand Finale pill button in the center (3 glowing stars)
  int bx = 290, bw = 220, by = 7, bh = BAR - 16;
  tft.fillRoundRect(bx, by, bw, bh, 22, TFT_WHITE);
  tft.fillRoundRect(bx + 3, by + 3, bw - 6, bh - 6, 19, RAINBOW[6]);
  drawStar(bx + 52, by + bh / 2, 16, C_FACE, C_FACE_EDGE);
  drawStar(bx + bw / 2, by + bh / 2, 20, C_FACE, C_FACE_EDGE);
  drawStar(bx + bw - 52, by + bh / 2, 16, C_FACE, C_FACE_EDGE);
}

static void renderFireworksFrame() {
  bool off = offscreenBegin();
  if (!off) tft.startWrite();

  uint16_t sky  = pcol(14, 18, 56);
  uint16_t glow = pcol(32, 40, 104);
  gfx->fillRect(0, BAR, SCREEN_W, SCREEN_H - BAR, sky);
  gfx->fillRect(0, SCREEN_H - 42, SCREEN_W, 42, glow);

  // Smiling glowing crescent moon in upper-right sky
  gfx->fillCircle(728, BAR + 54, 30, C_FACE);
  gfx->fillCircle(742, BAR + 46, 26, sky);

  // Twinkling background stars
  uint8_t tick = (uint8_t)(millis() >> 7);
  for (int i = 0; i < MAX_FW_STARS; i++) {
    uint8_t b = (tick + fwStarPhase[i]) & 7;
    uint16_t sc = (b == 0) ? TFT_WHITE : (b < 4 ? pcol(210, 232, 255) : pcol(120, 146, 210));
    int r = (b == 0) ? 3 : 2;
    gfx->fillCircle(fwStarX[i], fwStarY[i], r, sc);
  }

  // Expanding shockwave rings
  for (int i = 0; i < MAX_FW_RINGS; i++) {
    if (!fwRings[i].active) continue;
    int rx = (int)fwRings[i].x, ry = (int)fwRings[i].y, rr = (int)fwRings[i].r;
    if (ry - rr >= BAR) {
      gfx->drawCircle(rx, ry, rr, fwRings[i].col);
      if (rr > 2) gfx->drawCircle(rx, ry, rr - 1, TFT_WHITE);
    }
  }

  // Rising comet rockets
  for (int i = 0; i < MAX_FW_ROCKETS; i++) {
    if (!fwRockets[i].active) continue;
    int rx = (int)fwRockets[i].x, ry = (int)fwRockets[i].y;
    int tx = (int)(fwRockets[i].x - fwRockets[i].vx * 2.5f);
    int ty = (int)(fwRockets[i].y - fwRockets[i].vy * 2.5f);
    gfx->drawWideLine(rx, ry, tx, ty, 4, C_FACE);
    gfx->fillCircle(rx, ry, 6, TFT_WHITE);
    gfx->fillCircle(rx, ry, 4, fwRockets[i].col);
  }

  // Glowing burst & magic-wand particles
  for (int i = 0; i < MAX_FW_PARTS; i++) {
    const FwPart &p = fwParts[i];
    if (p.life == 0) continue;
    int px = (int)p.x, py = (int)p.y;
    if (py < BAR + 2 || py >= SCREEN_H || px < 0 || px >= SCREEN_W) continue;
    int r = max(1, (int)((int)p.sz * p.life / p.maxLife));
    bool flash = p.sparkle && ((p.life & 3) == 0);
    gfx->fillCircle(px, py, r, flash ? TFT_WHITE : p.col);
    if (r >= 3) gfx->fillCircle(px, py, 1, TFT_WHITE);
  }

  if (off) offscreenShow(BAR, SCREEN_H - BAR);
  else tft.endWrite();
}

static void startFireworks() {
  for (int i = 0; i < MAX_FW_ROCKETS; i++) fwRockets[i].active = false;
  for (int i = 0; i < MAX_FW_PARTS; i++) fwParts[i].life = 0;
  for (int i = 0; i < MAX_FW_RINGS; i++) fwRings[i].active = false;
  for (int i = 0; i < MAX_FW_STARS; i++) {
    fwStarX[i] = 16 + random(SCREEN_W - 32);
    fwStarY[i] = BAR + 14 + random(SCREEN_H - BAR - 70);
    fwStarPhase[i] = random(8);
  }
  for (int i = 0; i < MAX_TOUCH; i++) fwWands[i].active = false;
  fwFrameMs = 0;
  // Launch a joyful 2-rocket welcome show right away!
  fwFinaleLeft = 2;
  fwFinaleNextMs = millis() + 80;

  tft.startWrite();
  drawFireworksBar();
  tft.endWrite();
  renderFireworksFrame();
}

static void fireworksTick(const TouchFrame &tf) {
  if (homePressed(tf)) {
    fwFinaleLeft = 0;
    playSound(SND_TAP);
    enterApp(APP_HOME);
    return;
  }

  // Grand Finale button in the center of the top bar (works even with other fingers on sky!)
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (p.pressed && !p.ignored && p.y < BAR) {
      suppressFinger(p.id);
      if (p.x >= 285 && p.x <= 515) {
        fwFinaleLeft = 6;
        fwFinaleNextMs = millis();
        playSound(SND_WIN);
        return;
      }
    }
  }

  uint32_t now = millis();

  // Up to 5 fingers simultaneously: each tap launches a rocket, each drag paints fairy dust!
  bool wandUsed[MAX_TOUCH] = {};
  for (int t = 0; t < tf.count; t++) {
    const TouchPt &p = tf.pts[t];
    if (p.ignored || p.y < BAR) continue;
    int slot = -1;
    for (int s = 0; s < MAX_TOUCH; s++) {
      if (fwWands[s].active && !wandUsed[s] && fwWands[s].id == p.id) { slot = s; break; }
    }
    if (slot < 0) {
      for (int s = 0; s < MAX_TOUCH; s++) {
        if (!fwWands[s].active && !wandUsed[s]) { slot = s; break; }
      }
      if (slot < 0) continue;
      fwWands[slot] = {true, p.id, p.x, p.y};
    }
    wandUsed[slot] = true;

    if (p.pressed) {
      launchFirework(p.x, p.y);
      fwWands[slot].lastX = p.x;
      fwWands[slot].lastY = p.y;
    } else {
      int dx = p.x - fwWands[slot].lastX, dy = p.y - fwWands[slot].lastY;
      if (dx * dx + dy * dy >= 100) {
        fwWands[slot].lastX = p.x;
        fwWands[slot].lastY = p.y;
        for (int k = 0; k < 3; k++) {
          float a = random(628) * 0.01f;
          float sp = 0.8f + random(18) * 0.1f;
          spawnFwPart(p.x + random(-6, 7), p.y + random(-6, 7), cosf(a) * sp, sinf(a) * sp - 0.6f,
                      RAINBOW[random(7)], 16 + random(10), 4, true);
        }
        if (now - fwWandSndMs > 150) {
          fwWandSndMs = now;
          playSound(SND_COLOR, 95 + random(40));
        }
      }
    }
  }
  for (int s = 0; s < MAX_TOUCH; s++) {
    if (fwWands[s].active && !wandUsed[s]) fwWands[s].active = false;
  }

  // Staggered Grand Finale salvo
  if (fwFinaleLeft > 0 && now >= fwFinaleNextMs) {
    int32_t fx = 110 + random(SCREEN_W - 220);
    int32_t fy = BAR + 68 + random(190);
    launchFirework(fx, fy);
    fwFinaleLeft--;
    fwFinaleNextMs = now + 220;
  }

  // Fixed ~30 FPS physics & off-screen sprite blit
  if (now - fwFrameMs < 32) return;
  fwFrameMs = now;

  for (int i = 0; i < MAX_FW_ROCKETS; i++) {
    if (!fwRockets[i].active) continue;
    fwRockets[i].x += fwRockets[i].vx;
    fwRockets[i].y += fwRockets[i].vy;
    // Sparkling gold tail drop
    spawnFwPart(fwRockets[i].x, fwRockets[i].y + 4, random(-10, 11) * 0.08f, 0.8f, C_FACE, 9, 3, false);
    if (fwRockets[i].y <= fwRockets[i].ty) {
      fwRockets[i].active = false;
      explodeFirework(fwRockets[i]);
    }
  }

  for (int i = 0; i < MAX_FW_RINGS; i++) {
    if (!fwRings[i].active) continue;
    fwRings[i].r += 6.5f;
    if (fwRings[i].r >= fwRings[i].maxR) fwRings[i].active = false;
  }

  for (int i = 0; i < MAX_FW_PARTS; i++) {
    if (fwParts[i].life == 0) continue;
    fwParts[i].x += fwParts[i].vx;
    fwParts[i].y += fwParts[i].vy;
    fwParts[i].vx *= 0.96f;
    fwParts[i].vy = fwParts[i].vy * 0.96f + 0.14f;  // gentle sparkle gravity
    fwParts[i].life--;
  }

  renderFireworksFrame();
}

// Flush changed settings to NVS once tapping pauses, gating RGB PCLK briefly so
// GDMA never stalls on the shared Flash/PSRAM bus during SPI Flash writes.
static void flushPrefs(bool force = false) {
  if (!prefsDirty) return;
  if (!force && millis() - prefsDirtyAt < 2000) return;
  bool needWrite = (volumeLevel != savedVol) || (muted != savedMuted) ||
                   (brightLevel != savedBright) || (mazeDiff != savedMazeDiff) ||
                   (memDiff != savedMemDiff);
  if (!needWrite) { prefsDirty = false; return; }

  uint32_t savedClkSel = LCD_CAM.lcd_clock.lcd_clk_sel;
  LCD_CAM.lcd_clock.lcd_clk_sel = 0;
  delayMicroseconds(50);
  if (volumeLevel != savedVol)    { prefs.putUChar("vol", volumeLevel);      savedVol = volumeLevel; }
  if (muted != savedMuted)        { prefs.putBool("muted", muted);           savedMuted = muted; }
  if (brightLevel != savedBright) { prefs.putUChar("bright", brightLevel);   savedBright = brightLevel; }
  if (mazeDiff != savedMazeDiff)  { prefs.putUChar("mazeDiff", mazeDiff);    savedMazeDiff = mazeDiff; }
  if (memDiff != savedMemDiff)    { prefs.putUChar("memDiff", memDiff);      savedMemDiff = memDiff; }
  LCD_CAM.lcd_clock.lcd_clk_sel = savedClkSel;
  prefsDirty = false;
}

// ---------------------------------------------------------------- main
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nKids Games starting");
  Serial.printf("PSRAM: %u bytes\n", (unsigned)ESP.getPsramSize());

  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, LOW);

  uint8_t touchAddr = findTouch();
  tft.configure(touchAddr);
  if (!tft.init()) Serial.println("Display init FAILED");
  initColors();
  initSound();      // also opens the saved settings
  initDrawStorage();
  brightLevel = constrain(prefs.getUChar("bright", 2), 0, 2);
  mazeDiff = constrain(prefs.getUChar("mazeDiff", 0), 0, 2);  // saved difficulty levels
  level = BAND_FIRST[mazeDiff];
  memDiff = constrain(prefs.getUChar("memDiff", 1), 0, 2);
  savedVol = volumeLevel;
  savedMuted = muted;
  savedBright = brightLevel;
  savedMazeDiff = mazeDiff;
  savedMemDiff = memDiff;
  Serial.printf("Difficulty: maze %c, memory %c\n", "LMH"[mazeDiff], "LMH"[memDiff]);

  drawHome();
  initBacklight();  // turns the screen on at the saved brightness once home is drawn
  Serial.printf("Display up (brightness %c)\n", "LMH"[brightLevel]);
  playSound(SND_START);
}

void loop() {
  TouchFrame tf;
  pollTouches(tf);
  bool touching = tf.anyTouching();

  // screen sleep: dim, then off, after a while without touches; a touch wakes it
  if (touching) {
    lastActivity = millis();
    if (screenState != SCREEN_AWAKE) {
      // a tap on a dark screen only wakes it; on a dimmed screen it also works normally
      if (screenState == SCREEN_OFF) {
        suppressActiveFingers();
        for (int i = 0; i < tf.count; i++) { tf.pts[i].ignored = true; tf.pts[i].pressed = false; }
      }
      screenState = SCREEN_AWAKE;
      setBacklight(BRIGHT_LEVELS[brightLevel]);
    }
  } else {
    flushPrefs(false);
    uint32_t idle = millis() - lastActivity;
    if (screenState == SCREEN_AWAKE && idle > DIM_AFTER_MS) {
      flushPrefs(true);
      screenState = SCREEN_DIM;
      setBacklight(max(10, BRIGHT_LEVELS[brightLevel] / 3));
    } else if (screenState == SCREEN_DIM && idle > OFF_AFTER_MS) {
      flushPrefs(true);
      screenState = SCREEN_OFF;
      setBacklight(0);
    }
  }
  if (screenState == SCREEN_OFF) { delay(20); return; }  // pause the games while dark

  switch (app) {
    case APP_HOME: homeTick(tf); break;
    case APP_MAZE: mazeTick(tf); break;
    case APP_DRAW: drawTick(tf); break;
    case APP_BUBBLES: bubblesTick(tf); break;
    case APP_MEMORY: memoryTick(tf); break;
    case APP_PIANO: pianoTick(tf); break;
    case APP_FIREWORKS: fireworksTick(tf); break;
    case APP_GALLERY: galleryTick(tf); break;
  }
  delay(app == APP_BUBBLES || app == APP_DRAW || app == APP_PIANO || app == APP_FIREWORKS ? 2 : 10);
}
