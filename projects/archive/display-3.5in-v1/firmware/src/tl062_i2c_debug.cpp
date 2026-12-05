// TL_062_Module_V1.0 —— 纯串口 I2C 调试固件（屏幕没装也能跑）
//
// 这个源文件由 platformio.ini 的 env:tl062_i2c_debug 单独编译，
// 不引用 LovyanGFX / lcd_panel.h / touch_gt1151.h，不初始化 8080 并口屏，
// 因此不需要装屏、不需要背光、不需要触摸复位，上电只看串口即可。
//
// 板上的 I2C / I3C 器件（硬件资料/TL_062_Module_V1.0.pdf 第 2 页）：
//   U1, U2  P3T1755DP   数字温度传感器，A2/A1/A0 由 SW6/SW8 拨码设定
//   U3, U5  BMP585       气压 + 温度传感器，SDO 决定 0x46 / 0x47
//   U4      AT24C64D     64Kbit EEPROM，A2/A1/A0 由 SW7 拨码设定
//   U7      WM8731SEDS   音频 codec，2-wire 控制口 0x1A / 0x1B（第 3 页）
//   U6      GD25UF64ESIG SPI Flash，走 SPI_IF 排针，不参与 I2C 扫描
//
// 接线：I3C_IF 的 SDA -> IO42、SCL -> IO41，3V3 / GND 共地。
// 供电：PWR IN 与 Pwr Mux / Vio Mux 都必须拨到 3V3。ESP32-S3 的 IO 是 3.3V，
//       若 VDDIO 拨到 1V8 / 1V2 必须加电平转换，否则读不到器件甚至倒灌。
// 上拉：SDA/SCL 需要上拉到 3V3（板上 I3C_PUR 相关跳线 / 模块 4.7k）。

#include <Arduino.h>
#include <Wire.h>
#include <stdarg.h>
#include <stdio.h>

// ---------------- 可配置参数 ----------------
static constexpr int      PIN_SDA    = 42;       // J4-2 / I3C_IF SDA
static constexpr int      PIN_SCL    = 41;       // J4-3 / I3C_IF SCL
static constexpr uint32_t I2C_HZ     = 100000;   // 长线 / 杜邦线调试用 100kHz
static constexpr uint32_t PERIOD_MS  = 2000;     // 默认采样周期
static constexpr uint32_t PERIOD_MIN = 200;
static constexpr uint32_t PERIOD_MAX = 30000;

static uint32_t periodMs     = PERIOD_MS;
static uint32_t lastSampleMs = 0;

// ---------------- 双串口日志 ----------------
// Serial  = 原生 USB-CDC（IO19/20）
// Serial0 = UART0（IO43/44，板载 USB-UART 桥，即常见 COM 口）
static void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print(buf);
  Serial0.print(buf);
}

// ---------------- I2C 底层 ----------------
static bool probe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool writeReg8(uint8_t addr, uint8_t reg, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

// 写寄存器指针 + repeated START + 读 len 字节
static bool readBytes(uint8_t addr, uint8_t reg, uint8_t *out, uint8_t len) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  const uint8_t got = Wire.requestFrom(addr, len);
  if (got != len) return false;
  for (uint8_t i = 0; i < len; ++i) out[i] = (uint8_t)Wire.read();
  return true;
}

// AT24C64D：16 位存储地址
static bool eepromRead(uint8_t addr, uint16_t mem, uint8_t &out) {
  Wire.beginTransmission(addr);
  Wire.write((uint8_t)(mem >> 8));
  Wire.write((uint8_t)(mem & 0xFF));
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, (uint8_t)1) != 1) return false;
  out = (uint8_t)Wire.read();
  return true;
}

// ---------------- 器件类型 ----------------
enum Kind {
  K_UNKNOWN = 0,
  K_BMP585,      // BMP585 气压 + 温度，CHIP_ID 0x51
  K_BMP58X,      // BMP580 / BMP581，CHIP_ID 0x50
  K_P3T1755,     // P3T1755DP 温度
  K_EEPROM,      // AT24C64D
  K_WM8731,      // WM8731 codec 2-wire 控制口
  K_GT1151,      // 若同时装了电容屏
  K_AHT20,       // 若同时接了底板扩展
  K_BMP280       // 若同时接了底板扩展
};

static const char *kindName(Kind k) {
  switch (k) {
    case K_BMP585:  return "BMP585";
    case K_BMP58X:  return "BMP580/581";
    case K_P3T1755: return "P3T1755DP";
    case K_EEPROM:  return "AT24C64D";
    case K_WM8731:  return "WM8731(codec)";
    case K_GT1151:  return "GT1151Q(touch)";
    case K_AHT20:   return "AHT20";
    case K_BMP280:  return "BMP280";
    default:        return "unknown";
  }
}

struct Device {
  uint8_t addr    = 0;
  Kind    kind    = K_UNKNOWN;
  uint8_t chipId  = 0;
  uint8_t conf    = 0;
  float   temp    = 0.0f;
  float   press   = 0.0f;
  bool    ok      = false;
};

static Device devices[64];
static int    deviceCount = 0;

// 按寄存器指纹识别，避免依赖拨码的绝对地址
static Kind identify(uint8_t addr, uint8_t &chipId, uint8_t &conf) {
  uint8_t b[2] = {0, 0};
  chipId = 0;
  conf   = 0;

  // BMP58x 只在 0x46 / 0x47（SDO 决定地址），CHIP_ID 寄存器 0x01
  if ((addr == 0x46 || addr == 0x47) && readBytes(addr, 0x01, b, 1)) {
    chipId = b[0];
    if (b[0] == 0x51) return K_BMP585;
    if (b[0] == 0x50) return K_BMP58X;
  }
  // 底板扩展（若接着）
  if ((addr == 0x76 || addr == 0x77) && readBytes(addr, 0xD0, b, 1) && b[0] == 0x58)
    return K_BMP280;
  // 已知固定地址先排除，避免对 codec / 触摸做无意义的寄存器探测
  if (addr == 0x1A || addr == 0x1B) return K_WM8731;
  if (addr == 0x14 || addr == 0x5D) return K_GT1151;
  if (addr == 0x38) return K_AHT20;

  // P3T1755DP：Conf 0x01（POR 0x28）+ Temp 0x00（12bit 二补码左对齐）
  if (readBytes(addr, 0x01, &conf, 1)) {
    uint8_t t[2];
    if (readBytes(addr, 0x00, t, 2)) {
      const int16_t raw = (int16_t)(((uint16_t)t[0] << 8) | t[1]);
      const float tempC = (float)(raw >> 4) * 0.0625f;
      if ((conf & 0x80) == 0 && tempC > -45.0f && tempC < 130.0f) return K_P3T1755;
    }
  }

  // EEPROM：0x50~0x57，读 0x0000 一个字节验证
  uint8_t v = 0;
  if (addr >= 0x50 && addr <= 0x57 && eepromRead(addr, 0x0000, v)) return K_EEPROM;

  return K_UNKNOWN;
}

// BMP585 上电默认是 STANDBY（ODR_CONFIG reset 0x70），必须启动 NORMAL 才会出数
// OSR_CONFIG 0x36 = 0x50：press_en + 标准分辨率
// ODR_CONFIG 0x37 = 0x71：ODR 0x1C + pwr_mode NORMAL
static void startBmp585(uint8_t addr) {
  writeReg8(addr, 0x36, 0x50);
  writeReg8(addr, 0x37, 0x71);
}

// ---------------- 采样 ----------------
static void sample(Device &d) {
  d.ok    = false;
  d.temp  = 0.0f;
  d.press = 0.0f;

  if (d.kind == K_BMP585 || d.kind == K_BMP58X) {
    uint8_t b[6];
    if (!readBytes(d.addr, 0x1D, b, 6)) return;  // 0x1D..0x22：温 3 字节 + 压 3 字节
    int32_t rawT = ((int32_t)b[2] << 16) | ((int32_t)b[1] << 8) | b[0];
    if (rawT > 0x7FFFFF) rawT -= 0x1000000;       // 24bit 有符号
    const int32_t rawP = ((int32_t)b[5] << 16) | ((int32_t)b[4] << 8) | b[3];
    d.temp  = (float)rawT / 65536.0f;             // ℃
    d.press = (float)rawP / 6400.0f;              // hPa（rawP/64 = Pa）
    d.ok = (d.press > 300.0f && d.press < 1250.0f && d.temp > -45.0f && d.temp < 130.0f);

  } else if (d.kind == K_P3T1755) {
    uint8_t b[2];
    if (!readBytes(d.addr, 0x00, b, 2)) return;
    const int16_t raw = (int16_t)(((uint16_t)b[0] << 8) | b[1]);
    d.temp = (float)(raw >> 4) * 0.0625f;         // 12bit，LSB = 0.0625℃
    d.ok = (d.temp > -45.0f && d.temp < 130.0f);

  } else if (d.kind == K_EEPROM) {
    uint8_t v = 0;
    d.ok = eepromRead(d.addr, 0x0000, v);
  }
}

static void printSample(uint32_t nowMs) {
  char line[512];
  int n = snprintf(line, sizeof(line), "[%8lu ms]", (unsigned long)nowMs);
  for (int i = 0; i < deviceCount; ++i) {
    Device &d = devices[i];
    if (d.kind == K_UNKNOWN || d.kind == K_WM8731 || d.kind == K_GT1151 ||
        d.kind == K_AHT20 || d.kind == K_BMP280) continue;
    if (!d.ok) {
      n += snprintf(line + n, sizeof(line) - n, "  %s@0x%02X ERR", kindName(d.kind), d.addr);
    } else if (d.kind == K_BMP585 || d.kind == K_BMP58X) {
      n += snprintf(line + n, sizeof(line) - n, "  %s@0x%02X %.2fC %.2fhPa",
                    kindName(d.kind), d.addr, d.temp, d.press);
    } else if (d.kind == K_P3T1755) {
      n += snprintf(line + n, sizeof(line) - n, "  %s@0x%02X %.4fC",
                    kindName(d.kind), d.addr, d.temp);
    } else if (d.kind == K_EEPROM) {
      n += snprintf(line + n, sizeof(line) - n, "  %s@0x%02X ok", kindName(d.kind), d.addr);
    }
    if (n < 0 || n >= (int)sizeof(line) - 1) break;
  }
  logf("%s\n", line);
}

// ---------------- 扫描 / 命令 ----------------
static void fullScan() {
  deviceCount = 0;
  logf("--- I2C scan 0x08..0x77 ---\n");
  int found = 0;
  for (uint8_t a = 0x08; a <= 0x77; ++a) {
    if (!probe(a)) continue;
    ++found;
    Device d;
    d.addr = a;
    d.kind = identify(a, d.chipId, d.conf);
    char extra[48] = "";
    if (d.kind == K_BMP585 || d.kind == K_BMP58X)
      snprintf(extra, sizeof(extra), "  CHIP_ID=0x%02X", d.chipId);
    else if (d.kind == K_P3T1755)
      snprintf(extra, sizeof(extra), "  Conf=0x%02X", d.conf);
    logf("  0x%02X  %-14s%s\n", a, kindName(d.kind), extra);
    if (d.kind == K_BMP585 || d.kind == K_BMP58X) startBmp585(a);
    if (deviceCount < (int)(sizeof(devices) / sizeof(devices[0]))) devices[deviceCount++] = d;
  }
  if (found == 0) {
    logf("  no ACK - 检查 3V3 供电、SDA/SCL 接线、上拉(I3C_PUR)、Pwr/Vio Mux 档位\n");
  } else {
    logf("  %d device(s) found\n", found);
  }
  delay(250);  // 等 BMP585 从 STANDBY 进 NORMAL 并完成首次转换
}

static void printHelp() {
  logf("commands: s=rescan  r=read now  +/-=period (%lu ms)  h=help\n",
       (unsigned long)periodMs);
}

static void handleCmd(char c) {
  if (c == 's' || c == 'S') {
    fullScan();
  } else if (c == 'r' || c == 'R') {
    for (int i = 0; i < deviceCount; ++i) sample(devices[i]);
    printSample(millis());
  } else if (c == '+') {
    periodMs = (periodMs + 500 > PERIOD_MAX) ? PERIOD_MAX : periodMs + 500;
    logf("period = %lu ms\n", (unsigned long)periodMs);
  } else if (c == '-') {
    periodMs = (periodMs > PERIOD_MIN + 500) ? periodMs - 500 : PERIOD_MIN;
    logf("period = %lu ms\n", (unsigned long)periodMs);
  } else if (c == 'h' || c == 'H' || c == '?') {
    printHelp();
  }
}

static void pollCommands() {
  Stream *ports[2] = {&Serial, &Serial0};
  for (int i = 0; i < 2; ++i) {
    while (ports[i]->available() > 0) {
      const char c = (char)ports[i]->read();
      if (c == '\r' || c == '\n' || c == ' ') continue;
      handleCmd(c);
    }
  }
}

// ---------------- Arduino 入口 ----------------
void setup() {
  Serial.begin(115200);
  Serial0.begin(115200);
  delay(500);

  logf("\n==== TL_062_Module_V1.0 I2C debug (LCD disabled) ====\n");
  logf("SDA=IO%d  SCL=IO%d  %luHz | USB-CDC + UART0 @115200\n",
       PIN_SDA, PIN_SCL, (unsigned long)I2C_HZ);
  logf("Board: 2x P3T1755DP(temp), 2x BMP585(press+temp), AT24C64D(EEPROM),\n");
  logf("       WM8731(codec 2-wire), GD25UF64ESIG(SPI only, not scanned).\n");
  logf("Power: PWR IN + Pwr Mux + Vio Mux -> 3V3. ESP32-S3 IO is 3.3V only;\n");
  logf("       1V8/1V2 needs a level shifter. SDA/SCL need pull-ups.\n");

  Wire.begin(PIN_SDA, PIN_SCL, I2C_HZ);
  fullScan();
  printHelp();
  lastSampleMs = millis();
}

void loop() {
  pollCommands();
  const uint32_t now = millis();
  if (now - lastSampleMs >= periodMs) {
    lastSampleMs = now;
    for (int i = 0; i < deviceCount; ++i) sample(devices[i]);
    printSample(now);
  }
  delay(5);
}
