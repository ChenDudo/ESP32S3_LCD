// ============================================================================
// display-3.5in 整机样例（PlatformIO 环境 env:board_demo）
//
// 硬件：ESP32-S3-WROOM-1-N16R8 + 正点原子 ATK-MD0350 3.5" 480x320 电容触摸屏
//   LCD       ST7796U / NT35310，8080 16bit 并口 → LovyanGFX（lcd_panel.h）
//   TOUCH     GT1151Q，I2C 0x14，由 Lcd 内的 Touch_GT1151 驱动轮询
//   AHT20     温湿度，        I2C 0x38（壳内）
//   TMP117    医疗级温度探头，I2C 0x48（外接，±0.1℃，16bit / 0.0078125℃）
//   BMP280    气压 + 温度，   I2C 0x76
//
// 关于 0x48：这颗是 TMP117，不是 P3T1755DP。
//   TL_062 调试固件按 P3T1755DP 的「12bit 左对齐 × 0.0625」去读 TMP117，
//   会把同一组原始字节算成真实温度的一半（例：0D 06 应为 26.05℃，误算 13.00℃）；
//   0x01 读到的 0x02 也是 TMP117 配置寄存器 0x0220 的高字节，不是 P3T 的 POR 0x28。
//   本文件以 0x0F DEVICE_ID == 0x0117 为准判定 TMP117，并保留 P3T1755DP 兼容分支。
//
// 与 main.cpp 仪表盘的区别：
//   * 不接 GPS：UART0(IO43/44) 留给日志，COM12 上能直接看到全部输出
//   * 三路传感器读数全部上屏 + 全部打印，随时可核对
//   * 开机扫描 + 串口命令，方便装壳后不拆机排查
//   * 上下滑调背光、触摸坐标实时显示，松手后状态复位（不会只响应第一次按压）
//
// 只依赖 LovyanGFX（本地已缓存），不链接 main.cpp / display_test.cpp /
// sensors.cpp，因此与 app_config.h 里的 APP_DISPLAY_TEST 模式开关互不影响。
// ============================================================================

#include <Arduino.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "lcd_panel.h"
#include "rgb_led.h"
#include "board_pins.h"
#include "app_config.h"

static Lcd lcd;

// ---------------------------------------------------------------- 日志（双路）
// Serial  = 原生 USB-CDC
// Serial0 = UART0（IO43/44 → 板载 CH343，即常见的 COM12）
static void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print(buf);
  Serial0.print(buf);
}

namespace {

constexpr int      I2C_PORT = 0;                 // 与触摸共用 I2C_NUM_0
constexpr uint32_t I2C_HZ   = APP_I2C_FREQ;      // 100 kHz，杜邦线也稳
constexpr uint8_t  A_TOUCH  = 0x14;
constexpr uint8_t  A_AHT20  = 0x38;
constexpr uint8_t  A_TMP    = 0x48;
constexpr uint8_t  A_BMP    = 0x76;

// 0x48 上的温度探头型号：以 DEVICE_ID 指纹自动判定，避免换算系数用错
enum class ProbeKind { NONE, TMP117, P3T1755DP };
ProbeKind probeKind = ProbeKind::NONE;
uint16_t  probeId   = 0;

const char *probeName() {
  switch (probeKind) {
    case ProbeKind::TMP117:    return "TMP117";
    case ProbeKind::P3T1755DP: return "P3T1755DP";
    default:                   return "unknown";
  }
}

struct DevState {
  bool touch = false, aht20 = false, bmp280 = false, probe = false;
  bool ahtOk = false, bmpOk = false, tmpOk = false;
  float ahtT = 0, ahtH = 0;
  float bmpP = 0, bmpT = 0;
  float tmpT = 0;
};
DevState dev;

// ---------------------------------------------------------------- 背光 PWM
// LEDC 通道 0 / 8kHz / 8bit → IO40 BL_CTR（模块上是 S8050 基极开关）
constexpr int BL_CH = 0, BL_FREQ = 8000, BL_RES = 8;
uint8_t brightness = 100;  // 0..100

void blApply() {
  float g = (float)brightness / 100.0f;
  uint32_t duty = (uint32_t)(std::pow(g, 2.2f) * 255.0f + 0.5f);  // gamma 2.2
  if (brightness > 0 && duty < 14) duty = 14;  // 最低非零档，保证窄脉冲能点亮
  ledcWrite(BL_CH, duty);
}

void blBegin() {
  ledcSetup(BL_CH, BL_FREQ, BL_RES);
  ledcAttachPin(board_pins::LCD_BL, BL_CH);
  blApply();
}

// ---------------------------------------------------------------- I2C 基础
bool probe(uint8_t addr) {
  uint8_t dummy = 0;
  // 只发 START + ADDR + STOP；地址阶段 NACK 时 beginTransaction 返回错误
  return lgfx::i2c::transactionWrite(I2C_PORT, addr, &dummy, 0, I2C_HZ).has_value();
}

bool i2cWrite(uint8_t addr, const uint8_t *data, uint8_t len) {
  return lgfx::i2c::transactionWrite(I2C_PORT, addr, data, len, I2C_HZ).has_value();
}

bool i2cRead(uint8_t addr, uint8_t *data, uint8_t len) {
  return lgfx::i2c::transactionRead(I2C_PORT, addr, data, len, I2C_HZ).has_value();
}

bool regRead(uint8_t addr, uint8_t reg, uint8_t *data, size_t len) {
  return lgfx::i2c::transactionWriteRead(I2C_PORT, addr, &reg, 1, data, len, I2C_HZ)
      .has_value();
}

// ---------------------------------------------------------------- AHT20
bool aht20Init() {
  const uint8_t cmd[3] = {0xBE, 0x08, 0x00};  // 标定 / 初始化
  if (!i2cWrite(A_AHT20, cmd, 3)) return false;
  delay(10);
  uint8_t status = 0;
  if (!i2cRead(A_AHT20, &status, 1)) return false;
  return (status & 0x08) != 0;  // bit3 = CAL 使能
}

bool aht20Read(float &temperature, float &humidity) {
  const uint8_t cmd[3] = {0xAC, 0x33, 0x00};  // 触发单次测量
  if (!i2cWrite(A_AHT20, cmd, 3)) return false;
  delay(80);
  uint8_t b[6];
  if (!i2cRead(A_AHT20, b, 6)) return false;
  if (b[0] & 0x80) return false;  // 忙

  const uint32_t rawH = ((uint32_t)b[1] << 12) | ((uint32_t)b[2] << 4) | (b[3] >> 4);
  const uint32_t rawT = (((uint32_t)b[3] & 0x0F) << 16) | ((uint32_t)b[4] << 8) | b[5];
  humidity = rawH * 100.0f / 1048576.0f;
  temperature = rawT * 200.0f / 1048576.0f - 50.0f;
  return humidity >= 0.0f && humidity <= 100.0f &&
         temperature > -45.0f && temperature < 130.0f;
}

// ---------------------------------------------------------------- BMP280
struct BmpCalib {
  uint16_t T1, P1;
  int16_t T2, T3, P2, P3, P4, P5, P6, P7, P8, P9;
};
BmpCalib cal;

inline int16_t  le16s(const uint8_t *p) { return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
inline uint16_t le16u(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }

bool bmp280Init() {
  uint8_t id = 0;
  if (!regRead(A_BMP, 0xD0, &id, 1) || id != 0x58) return false;

  uint8_t c[24];
  if (!regRead(A_BMP, 0x88, c, 24)) return false;
  cal.T1 = le16u(c + 0);  cal.T2 = le16s(c + 2);  cal.T3 = le16s(c + 4);
  cal.P1 = le16u(c + 6);  cal.P2 = le16s(c + 8);  cal.P3 = le16s(c + 10);
  cal.P4 = le16s(c + 12); cal.P5 = le16s(c + 14); cal.P6 = le16s(c + 16);
  cal.P7 = le16s(c + 18); cal.P8 = le16s(c + 20); cal.P9 = le16s(c + 22);

  const uint8_t cfg[2]  = {0xF5, 0x90};  // t_sb=500ms, filter=x16
  const uint8_t ctrl[2] = {0xF4, 0x57};  // osrs_t=x2, osrs_p=x16, normal
  if (!i2cWrite(A_BMP, cfg, 2)) return false;
  if (!i2cWrite(A_BMP, ctrl, 2)) return false;
  delay(50);
  return true;
}

float bmpCompTemp(int32_t adcT, int32_t &tFine) {
  const float v1 = ((float)adcT / 16384.0f - (float)cal.T1 / 1024.0f) * (float)cal.T2;
  float v2 = (float)adcT / 131072.0f - (float)cal.T1 / 8192.0f;
  v2 = v2 * v2 * (float)cal.T3;
  tFine = (int32_t)(v1 + v2);
  return (v1 + v2) / 5120.0f;
}

float bmpCompPress(int32_t adcP, int32_t tFine) {
  float v1 = (float)tFine / 2.0f - 64000.0f;
  float v2 = v1 * v1 * (float)cal.P6 / 32768.0f;
  v2 = v2 + v1 * (float)cal.P5 * 2.0f;
  v2 = v2 / 4.0f + (float)cal.P4 * 65536.0f;
  v1 = ((float)cal.P3 * v1 * v1 / 524288.0f + (float)cal.P2 * v1) / 524288.0f;
  v1 = (1.0f + v1 / 32768.0f) * (float)cal.P1;
  if (v1 == 0.0f) return 0.0f;
  float p = 1048576.0f - (float)adcP;
  p = (p - v2 / 4096.0f) * 6250.0f / v1;
  v1 = (float)cal.P9 * p * p / 2147483648.0f;
  v2 = p * (float)cal.P8 / 32768.0f;
  return p + (v1 + v2 + (float)cal.P7) / 16.0f;  // Pa
}

bool bmp280Read(float &temperature, float &pressureHpa) {
  uint8_t d[6];
  if (!regRead(A_BMP, 0xF7, d, 6)) return false;
  const int32_t adcP = ((int32_t)d[0] << 12) | ((int32_t)d[1] << 4) | (d[2] >> 4);
  const int32_t adcT = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);
  int32_t tFine = 0;
  temperature = bmpCompTemp(adcT, tFine);
  pressureHpa = bmpCompPress(adcP, tFine) / 100.0f;
  return pressureHpa > 300.0f && pressureHpa < 1250.0f;
}

// ---------------------------------------------------------------- 0x48 温度探头
// TMP117：0x0F DEVICE_ID = 0x0117；0x00 TEMP_RESULT 有符号 16bit，1 LSB = 0.0078125℃
bool tmp117Read(float &temperature) {
  uint8_t b[2];
  if (!regRead(A_TMP, 0x00, b, 2)) return false;
  temperature = (int16_t)(((uint16_t)b[0] << 8) | b[1]) * 0.0078125f;
  return temperature > -50.0f && temperature < 150.0f;
}

// 兼容分支：TL_062 板上的 P3T1755DP（12bit 左对齐，1 LSB = 0.0625℃）
bool p3tRead(float &temperature) {
  uint8_t b[2];
  if (!regRead(A_TMP, 0x00, b, 2)) return false;
  const int16_t raw = (int16_t)(((uint16_t)b[0] << 8) | b[1]);
  temperature = (float)(raw >> 4) * 0.0625f;
  return temperature > -45.0f && temperature < 130.0f;
}

// 先用 DEVICE_ID 指纹判定，再退回 P3T1755DP 的配置寄存器指纹
void identifyProbe() {
  probeKind = ProbeKind::NONE;
  probeId = 0;

  uint8_t id[2] = {0, 0};
  if (regRead(A_TMP, 0x0F, id, 2)) {
    probeId = ((uint16_t)id[0] << 8) | id[1];
    if (probeId == 0x0117) {
      probeKind = ProbeKind::TMP117;
      return;
    }
  }

  uint8_t conf = 0;
  if (regRead(A_TMP, 0x01, &conf, 1) && (conf & 0x80) == 0) {
    float t = 0;
    if (p3tRead(t)) probeKind = ProbeKind::P3T1755DP;
  }
}

bool readProbe(float &temperature) {
  if (probeKind == ProbeKind::TMP117)    return tmp117Read(temperature);
  if (probeKind == ProbeKind::P3T1755DP) return p3tRead(temperature);
  return false;
}

// ---------------------------------------------------------------- 扫描 / 初始化
const char *deviceName(uint8_t addr) {
  if (addr == A_TOUCH || addr == 0x5D) return "GT1151Q(touch)";
  if (addr == A_AHT20) return "AHT20";
  if (addr == A_TMP)   return probeName();
  if (addr == A_BMP || addr == 0x77) return "BMP280";
  return "unknown";
}

void scanBus() {
  // 扫描前先识别 0x48，让扫描表直接打印真实型号而不是猜
  identifyProbe();
  logf("--- I2C scan 0x08..0x77 (lgfx::i2c port %d @ %luHz) ---\n",
       I2C_PORT, (unsigned long)I2C_HZ);
  int count = 0;
  for (uint8_t a = 0x08; a <= 0x77; ++a) {
    if (!probe(a)) continue;
    logf("0x%02X  %s\n", a, deviceName(a));
    if (a == A_TOUCH || a == 0x5D) dev.touch = true;
    else if (a == A_AHT20) dev.aht20 = true;
    else if (a == A_TMP) dev.probe = true;
    else if (a == A_BMP || a == 0x77) dev.bmp280 = true;
    ++count;
  }
  logf("%d device(s) found\n", count);
}

void initDevices() {
  // 无条件按固定地址试一次：即使扫描的 ACK 探测被某个器件拖住，也能出数
  dev.touch  = gtDiag().ok;
  dev.aht20  = aht20Init();
  dev.bmp280 = bmp280Init();
  identifyProbe();
  dev.probe = (probeKind != ProbeKind::NONE);
  logf("init: touch=%d aht20=%d bmp280=%d probe=%s (DEVICE_ID=0x%04X)\n",
       dev.touch, dev.aht20, dev.bmp280, probeName(), probeId);
  logf("0x48 scale: %s\n", probeKind == ProbeKind::TMP117
       ? "TMP117 16bit x 0.0078125C (medical +/-0.1C)"
       : (probeKind == ProbeKind::P3T1755DP
          ? "P3T1755DP 12bit-left x 0.0625C" : "UNKNOWN - no reading"));
}

void sampleAll() {
  dev.ahtOk = dev.bmpOk = dev.tmpOk = false;
  if (dev.aht20)  dev.ahtOk = aht20Read(dev.ahtT, dev.ahtH);
  if (dev.bmp280) dev.bmpOk = bmp280Read(dev.bmpT, dev.bmpP);
  if (dev.probe)  dev.tmpOk = readProbe(dev.tmpT);
}

void printSample(uint32_t ms) {
  char line[256];
  int n = snprintf(line, sizeof(line), "[%8lu ms]", (unsigned long)ms);
  if (dev.tmpOk)
    n += snprintf(line + n, sizeof(line) - n, "  %s %.2fC", probeName(), dev.tmpT);
  else
    n += snprintf(line + n, sizeof(line) - n, "  %s --", probeName());
  if (dev.ahtOk)
    n += snprintf(line + n, sizeof(line) - n, "  AHT20 %.2fC %.2f%%RH", dev.ahtT, dev.ahtH);
  else
    n += snprintf(line + n, sizeof(line) - n, "  AHT20 --");
  if (dev.bmpOk)
    n += snprintf(line + n, sizeof(line) - n, "  BMP280 %.2fhPa %.2fC", dev.bmpP, dev.bmpT);
  else
    n += snprintf(line + n, sizeof(line) - n, "  BMP280 --");
  logf("%s\n", line);
}

void dumpRegs() {
  logf("--- raw register dump ---\n");

  uint8_t st = 0;
  const bool stOk = i2cRead(A_AHT20, &st, 1);
  logf("0x38 AHT20     status:%s 0x%02X  (bit3 CAL=%d)\n",
       stOk ? "ok" : "ERR", st, stOk ? (int)((st >> 3) & 1) : -1);

  uint8_t id = 0;
  const bool idOk = regRead(A_BMP, 0xD0, &id, 1);
  uint8_t calT[2] = {0, 0};
  const bool calOk = regRead(A_BMP, 0x88, calT, 2);
  logf("0x76 BMP280    chip_id:%s 0x%02X  dig_T1:%s %02X %02X\n",
       idOk ? "ok" : "ERR", id, calOk ? "ok" : "ERR", calT[0], calT[1]);

  uint8_t devId[2] = {0, 0};
  uint8_t conf[2] = {0, 0};
  uint8_t t[2] = {0, 0};
  const bool id2Ok  = regRead(A_TMP, 0x0F, devId, 2);
  const bool cOk    = regRead(A_TMP, 0x01, conf, 2);
  const bool tOk    = regRead(A_TMP, 0x00, t, 2);
  const int16_t raw = (int16_t)(((uint16_t)t[0] << 8) | t[1]);
  logf("0x48 %-9s id:%s 0x%02X%02X  conf:%s 0x%02X%02X  temp:%s %02X %02X\n",
       probeName(), id2Ok ? "ok" : "ERR", devId[0], devId[1],
       cOk ? "ok" : "ERR", conf[0], conf[1],
       tOk ? "ok" : "ERR", t[0], t[1]);
  logf("     TMP117 -> %.4fC (raw*0.0078125) | P3T1755 -> %.4fC ((raw>>4)*0.0625)\n",
       (float)raw * 0.0078125f, (float)(raw >> 4) * 0.0625f);

  logf("0x14 GT1151Q   product=\"%s\" addr=0x%02X ok=%d\n",
       gtDiag().product_id, gtDiag().addr, gtDiag().ok);
}

// ---------------------------------------------------------------- 界面
constexpr int CARD_W = 228, CARD_H = 102;
constexpr int CARD_X[2] = {10, 242};
constexpr int CARD_Y[2] = {48, 158};
constexpr int STATUS_Y = 268;

uint16_t cardBg()    { return lcd.color565(24, 30, 42); }
uint16_t cardEdge()  { return lcd.color565(58, 70, 90); }
uint16_t labelCol()  { return lcd.color565(132, 148, 174); }
uint16_t valueCol()  { return lcd.color565(236, 242, 255); }
uint16_t warnCol()   { return lcd.color565(230, 120, 90); }
uint16_t statusBg()  { return lcd.color565(20, 24, 32); }

const char *okStr(bool ok) { return ok ? "ok" : "--"; }

uint16_t lastX = 0xFFFF, lastY = 0xFFFF;

void drawFrame() {
  lcd.fillScreen(0x0000);
  const uint16_t header = lcd.color565(22, 58, 105);
  lcd.fillRect(0, 0, lcd.width(), 40, header);
  lcd.setTextDatum(top_left);
  lcd.setTextSize(1);
  lcd.setTextColor(TFT_WHITE, header);
  lcd.drawString("ESP32-S3  3.5in board demo", 12, 12, &fonts::Font2);
  lcd.setTextDatum(top_right);
  lcd.setTextColor(lcd.color565(170, 205, 245), header);
  lcd.drawString("LCD + TOUCH + I2C", lcd.width() - 12, 12, &fonts::Font2);
  lcd.setTextDatum(top_left);

  char probeTitle[32];
  snprintf(probeTitle, sizeof(probeTitle), "TEMP  / %s", probeName());
  const char *titles[4] = {probeTitle, "HUMI  / AHT20",
                           "PRESS / BMP280", "CASE  / AHT20"};
  for (int i = 0; i < 4; ++i) {
    const int x = CARD_X[i % 2], y = CARD_Y[i / 2];
    lcd.fillRoundRect(x, y, CARD_W, CARD_H, 10, cardBg());
    lcd.drawRoundRect(x, y, CARD_W, CARD_H, 10, cardEdge());
    lcd.setTextDatum(top_left);
    lcd.setTextSize(1);
    lcd.setTextColor(labelCol(), cardBg());
    lcd.drawString(titles[i], x + 12, y + 8, &fonts::Font2);
  }
}

// 每次只清数值区，不整屏重绘，避免闪烁
void drawCardValue(int idx, const char *value, const char *sub, bool ok) {
  const int x = CARD_X[idx % 2], y = CARD_Y[idx / 2];
  lcd.fillRect(x + 2, y + 26, CARD_W - 4, CARD_H - 48, cardBg());
  lcd.setTextDatum(top_left);
  lcd.setTextSize(2);
  lcd.setTextColor(ok ? valueCol() : warnCol(), cardBg());
  lcd.drawString(value, x + 12, y + 30, &fonts::Font4);
  lcd.setTextSize(1);
  lcd.setTextColor(labelCol(), cardBg());
  lcd.drawString(sub, x + 12, y + CARD_H - 20, &fonts::Font2);
}

void drawValues() {
  char v[16], sub[48];

  snprintf(v, sizeof(v), dev.tmpOk ? "%.2f" : "--", dev.tmpT);
  snprintf(sub, sizeof(sub), "%s 0x48  degC  (probe)", probeName());
  drawCardValue(0, v, sub, dev.tmpOk);

  snprintf(v, sizeof(v), dev.ahtOk ? "%.1f" : "--", dev.ahtH);
  snprintf(sub, sizeof(sub), "AHT20 0x38  %%RH");
  drawCardValue(1, v, sub, dev.ahtOk);

  snprintf(v, sizeof(v), dev.bmpOk ? "%.1f" : "----", dev.bmpP);
  if (dev.bmpOk) snprintf(sub, sizeof(sub), "BMP280 0x76  %.1fC  hPa", dev.bmpT);
  else snprintf(sub, sizeof(sub), "BMP280 0x76  hPa");
  drawCardValue(2, v, sub, dev.bmpOk);

  snprintf(v, sizeof(v), dev.ahtOk ? "%.1f" : "--", dev.ahtT);
  if (dev.ahtOk && dev.tmpOk)
    snprintf(sub, sizeof(sub), "case %+.1fC vs probe", dev.ahtT - dev.tmpT);
  else
    snprintf(sub, sizeof(sub), "AHT20 0x38  degC");
  drawCardValue(3, v, sub, dev.ahtOk);
}

// 触摸只在状态栏显示坐标，不在屏幕上画标记点
void drawStatus() {
  lcd.fillRect(0, STATUS_Y, lcd.width(), lcd.height() - STATUS_Y, statusBg());
  lcd.setTextDatum(top_left);
  lcd.setTextSize(1);
  lcd.setTextColor(TFT_LIGHTGREY, statusBg());

  char l1[96];
  snprintf(l1, sizeof(l1), "TOUCH:%s  AHT20:%s  BMP280:%s  %s:%s",
           okStr(dev.touch), okStr(dev.ahtOk), okStr(dev.bmpOk),
           probeName(), okStr(dev.tmpOk));
  lcd.drawString(l1, 8, STATUS_Y + 6, &fonts::Font2);

  char l2[96];
  if (lastX != 0xFFFF)
    snprintf(l2, sizeof(l2), "BL %3u%%  X=%3u Y=%3u  |  s=scan r=read d=dump h=help",
             brightness, lastX, lastY);
  else
    snprintf(l2, sizeof(l2), "BL %3u%%  swipe up/down = brightness  |  s r d h",
             brightness);
  lcd.setTextColor(labelCol(), statusBg());
  lcd.drawString(l2, 8, STATUS_Y + 28, &fonts::Font2);
}

void redraw() {
  drawValues();
  drawStatus();
}

// ---------------------------------------------------------------- 命令
void printHelp() {
  logf("commands: s=rescan  r=read now  d=raw dump  h=help  (auto 1s)\n");
  logf("touch: swipe up=brighter, down=darker (no marker drawn)\n");
}

void handleCmd(char c) {
  switch (c) {
    case 's':
    case 'S':
      dev.touch = dev.aht20 = dev.bmp280 = dev.probe = false;
      scanBus();
      initDevices();
      sampleAll();
      drawFrame();
      redraw();
      printSample(millis());
      break;
    case 'r':
    case 'R':
      sampleAll();
      redraw();
      printSample(millis());
      break;
    case 'd':
    case 'D':
      dumpRegs();
      break;
    case 'h':
    case 'H':
      printHelp();
      break;
    default:
      break;
  }
}

void pollCommands() {
  while (Serial.available() > 0) handleCmd((char)Serial.read());
  while (Serial0.available() > 0) handleCmd((char)Serial0.read());
}

// ---------------------------------------------------------------- 触摸 + 手势
bool     touching       = false;
uint16_t gestureStartY  = 0;
uint8_t  brightAtStart  = 100;
int      lastBrightness = -1;

void pollTouch() {
  uint16_t x = 0, y = 0;
  if (lcd.getTouch(&x, &y)) {
    if (!touching) {
      touching = true;
      gestureStartY = y;
      brightAtStart = brightness;
    }
    lastX = x;
    lastY = y;

    // 上下滑调背光：约 3px = 1%，上滑变亮
    const int dy = (int)y - (int)gestureStartY;
    if (dy < -8 || dy > 8) {
      const int v = (int)brightAtStart - dy / 3;
      brightness = (uint8_t)constrain(v, 0, 100);
      if ((int)brightness != lastBrightness) {
        lastBrightness = brightness;
        blApply();
        logf("brightness %u%% (swipe dy=%d)\n", brightness, dy);
      }
    }
    redraw();
  } else if (touching) {
    // 松手：清空坐标，否则下一次按压会被当成同一次而不再刷新
    touching = false;
    lastX = lastY = 0xFFFF;
    drawStatus();
  }
}

}  // namespace

// ---------------------------------------------------------------- Arduino
void setup() {
  Serial.begin(115200);   // 原生 USB-CDC
  Serial0.begin(115200);  // UART0 → CH343 → COM12
  delay(300);

  logf("\n==== display-3.5in board demo (LCD + touch + I2C sensors) ====\n");
  logf("I2C: SDA=IO%d SCL=IO%d %luHz | touch 0x14 / AHT20 0x38 / "
       "TMP117 0x48 / BMP280 0x76\n",
       board_pins::I2C_SDA, board_pins::I2C_SCL, (unsigned long)I2C_HZ);

  rgbLedOff();  // 熄灭核心板板载 WS2812

  pinMode(board_pins::LCD_RD, OUTPUT);
  digitalWrite(board_pins::LCD_RD, HIGH);
  // 背光交给 LEDC，初始化期间先输出 0%，避免闪白屏
  ledcSetup(BL_CH, BL_FREQ, BL_RES);
  ledcAttachPin(board_pins::LCD_BL, BL_CH);
  ledcWrite(BL_CH, 0);

  lcd.init();            // 同时完成 GT1151Q 的复位与地址探测
  lcd.setRotation(1);    // 320x480 → 480x320 横屏
  blBegin();
  logf("LCD %dx%d  invert=%d rgb_order=%d | GT1151Q %s (addr 0x%02X, id \"%s\")\n",
       lcd.width(), lcd.height(), LCD_INVERT, LCD_RGB_ORDER,
       gtDiag().ok ? "ready" : "NOT FOUND", gtDiag().addr, gtDiag().product_id);

  // 触摸驱动已经 init 过 port 0；这里再显式设一次同样的引脚，确保扫描可用
  auto r = lgfx::i2c::init(I2C_PORT, board_pins::I2C_SDA, board_pins::I2C_SCL);
  logf("i2c port %d init: %s\n", I2C_PORT, r.has_value() ? "ok" : "FAILED");

  scanBus();
  initDevices();

  drawFrame();
  sampleAll();
  redraw();
  printSample(millis());
  printHelp();
  logf("Flash %u KB, PSRAM %u KB\n", ESP.getFlashChipSize() / 1024,
       ESP.getPsramSize() / 1024);
}

void loop() {
  static uint32_t lastSampleMs = 0;

  if (millis() - lastSampleMs >= 1000) {
    lastSampleMs = millis();
    sampleAll();
    redraw();
    printSample(millis());
  }

  pollCommands();
  pollTouch();
  delay(2);
}
