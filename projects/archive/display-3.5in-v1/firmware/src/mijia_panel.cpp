// ============================================================================
// display-3.5in 米家风格控制面板（PlatformIO 环境 env:mijia_panel）
//
// 硬件：ESP32-S3-WROOM-1-N16R8 + ATK-MD0350 3.5" 480x320 电容屏（ST7796+GT1151Q）
//
// 传感器：两套硬件同一固件自动识别，界面只显示在线的那一套，不把数据全堆出来
//   本机组：SHT41@0x44/0x45(温湿度) / AHT20@0x38(温湿度) /
//           TMP117@0x48(医疗级±0.1℃) / BMP280@0x76(气压)
//   TL062组：P3T1755DP@0x4E/0x4F(温度) / BMP585@0x46/0x47(气压) / AT24C64D@0x57
//   注：0x48 靠 0x0F DEVICE_ID=0x0117 认 TMP117，避免和 P3T1755DP 混淆
//
// 交互：
//   主界面（米家风格：浅色背景 + 白色圆角卡片 + 橙色强调）
//     - 点卡片 → 详情页（来源/精度/地址）
//     - 从顶部下拉 → WiFi 设置页
//   WiFi 设置：扫描 → 点选网络 → 屏幕虚拟键盘输密码 → 连接 → Preferences 保存
//   WiFi/详情页：左上角返回；WiFi 页上滑也可返回
// ============================================================================

#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <WiFi.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include "lcd_panel.h"
#include "board_pins.h"
#include "app_config.h"

static Lcd lcd;
static Preferences prefs;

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

// ---------------------------------------------------------------- 常量
constexpr int      I2C_PORT = 0;
constexpr uint32_t I2C_HZ   = APP_I2C_FREQ;  // 100kHz
constexpr uint8_t  A_SHT_A=0x44, A_SHT_B=0x45;  // SHT41 默认/备用地址
constexpr uint8_t  A_AHT=0x38, A_TMP=0x48, A_BMP=0x76, A_BMP_ALT=0x77;
constexpr uint8_t  A_P3T_A=0x4E, A_P3T_B=0x4F;
constexpr uint8_t  A_BMP585_A=0x46, A_BMP585_B=0x47;
constexpr uint8_t  A_TOUCH=0x14;

// ---------------------------------------------------------------- 米家配色
inline uint16_t C_BG()    { return lcd.color565(214, 233, 250); }  // 浅蓝背景
inline uint16_t C_CARD()  { return lcd.color565(255, 255, 255); }  // 白卡片
inline uint16_t C_SHADOW(){ return lcd.color565(226, 228, 232); }
inline uint16_t C_TEXT()  { return lcd.color565(51, 55, 61); }
inline uint16_t C_SUB()   { return lcd.color565(150, 156, 165); }
inline uint16_t C_ACCENT(){ return lcd.color565(255, 105, 0); }    // 米家橙
inline uint16_t C_GREEN() { return lcd.color565(60, 184, 120); }
inline uint16_t C_LINE()  { return lcd.color565(232, 234, 238); }
inline uint16_t C_KEY()   { return lcd.color565(255, 255, 255); }
inline uint16_t C_KEYDN() { return lcd.color565(214, 216, 220); }
inline uint16_t C_KEYFN() { return lcd.color565(219, 223, 229); }

// ---------------------------------------------------------------- I2C 基础
bool probe(uint8_t addr) {
  uint8_t d = 0;
  return lgfx::i2c::transactionWrite(I2C_PORT, addr, &d, 0, I2C_HZ).has_value();
}
bool i2cWrite(uint8_t a, const uint8_t *d, uint8_t len) {
  return lgfx::i2c::transactionWrite(I2C_PORT, a, d, len, I2C_HZ).has_value();
}
bool i2cRead(uint8_t a, uint8_t *d, uint8_t len) {
  return lgfx::i2c::transactionRead(I2C_PORT, a, d, len, I2C_HZ).has_value();
}
bool regRead(uint8_t a, uint8_t reg, uint8_t *d, size_t len) {
  return lgfx::i2c::transactionWriteRead(I2C_PORT, a, &reg, 1, d, len, I2C_HZ).has_value();
}

// ---------------------------------------------------------------- 传感器状态
struct DevState {
  // 在线标志
  bool sht41=false;  uint8_t shtAddr=0;
  bool aht20=false, tmp117=false;
  bool p3t=false;    uint8_t p3tAddr=0;
  bool bmp280=false; uint8_t bmp280Addr=0;
  bool bmp585=false; uint8_t bmp585Addr=0;
  bool eeprom=false;
  // 每颗传感器各自独立读数（之前共用 probeT/bmpP 导致只能显示一颗）
  bool shtOk=false;    float shtT=0, shtH=0;         // SHT41 温度 + 湿度
  bool tmpOk=false;    float tmpT=0;                 // TMP117 温度
  bool p3tOk=false;    float p3tT=0;                 // P3T1755DP 温度
  bool ahtOk=false;    float ahtT=0, ahtH=0;         // AHT20 壳内温 + 湿度
  bool bmp280Ok=false; float bmp280T=0, bmp280P=0;   // BMP280 气压 + 温度
  bool bmp585Ok=false; float bmp585T=0, bmp585P=0;   // BMP585 气压 + 温度
  int  deviceCount=0;
};
DevState dev;

// ---------------------------------------------------------------- SHT41（Sensirion SHT4x，温湿度）
// 命令 0xFD = 高精度单次测量（典型 20ms），返回 6 字节：T_MSB,T_LSB,T_CRC,RH_MSB,RH_LSB,RH_CRC
// CRC-8: poly 0x31, init 0xFF（Sensirion 标准）
uint8_t shtCrc8(const uint8_t *data, size_t len) {
  uint8_t crc=0xFF;
  for (size_t i=0;i<len;++i) {
    crc ^= data[i];
    for (int b=0;b<8;++b)
      crc = (crc & 0x80) ? (uint8_t)((crc<<1)^0x31) : (uint8_t)(crc<<1);
  }
  return crc;
}
// rawTOut/rawHOut 可选：把原始 16bit 计数带出来，供 r 命令判断"温度真的在升"还是"湿度元件漂移"
bool sht41Read(uint8_t addr, uint16_t *rawTOut=nullptr, uint16_t *rawHOut=nullptr) {
  const uint8_t cmd=0xFD;
  if (!i2cWrite(addr, &cmd, 1)) return false;
  delay(25);
  uint8_t b[6];
  if (!i2cRead(addr, b, 6)) return false;
  if (shtCrc8(b,2)!=b[2] || shtCrc8(b+3,2)!=b[5]) return false;
  uint16_t rawT=((uint16_t)b[0]<<8)|b[1];
  uint16_t rawH=((uint16_t)b[3]<<8)|b[4];
  if (rawTOut) *rawTOut=rawT;
  if (rawHOut) *rawHOut=rawH;
  dev.shtT = -45.0f + 175.0f * (float)rawT / 65535.0f;
  dev.shtH =  -6.0f + 125.0f * (float)rawH / 65535.0f;
  if (dev.shtH<0) dev.shtH=0;
  if (dev.shtH>100) dev.shtH=100;
  return dev.shtT>-45 && dev.shtT<130;
}

// SHT4x 软复位（0x94）：上电/热插拔后把传感器恢复到已知状态。
// datasheet 要求复位后至少等 1ms 才能发下一条命令，这里给 10ms 余量。
bool sht41SoftReset(uint8_t addr) {
  const uint8_t cmd=0x94;
  if (!i2cWrite(addr, &cmd, 1)) return false;
  delay(10);
  return true;
}

// r 命令：打印 SHT41 的原始 16bit 计数 + 换算值 + ESP32 片内温度。
// 判据：rawT 平滑上升 = 芯片真的在变热；rawT 不变而 rawH 单调下降 = 湿敏元件污染/受损。
bool shtRawLog=false;
void logShtRaw() {
  if (!dev.sht41) { logf("SHT41: not present\n"); return; }
  uint16_t rt=0, rh=0;
  bool ok=sht41Read(dev.shtAddr, &rt, &rh);
  dev.shtOk=ok;
  if (!ok) { logf("SHT41 RAW: FAIL (bus/CRC)\n"); return; }
  logf("SHT41 RAW: up=%lus Traw=%u Hraw=%u -> T=%.2fC H=%.2f%%RH | esp32=%.1fC\n",
       (unsigned long)(millis()/1000UL), rt, rh, dev.shtT, dev.shtH, temperatureRead());
}

// ---------------------------------------------------------------- AHT20
bool aht20Init() {
  const uint8_t cmd[3]={0xBE,0x08,0x00};
  if (!i2cWrite(A_AHT, cmd, 3)) return false;
  delay(10);
  uint8_t st=0;
  if (!i2cRead(A_AHT, &st, 1)) return false;
  return (st & 0x08)!=0;
}
bool aht20Read() {
  const uint8_t cmd[3]={0xAC,0x33,0x00};
  if (!i2cWrite(A_AHT, cmd, 3)) return false;
  delay(80);
  uint8_t b[6];
  if (!i2cRead(A_AHT, b, 6) || (b[0]&0x80)) return false;
  uint32_t rh=((uint32_t)b[1]<<12)|((uint32_t)b[2]<<4)|(b[3]>>4);
  uint32_t tt=(((uint32_t)b[3]&0x0F)<<16)|((uint32_t)b[4]<<8)|b[5];
  dev.ahtH = rh*100.0f/1048576.0f;
  dev.ahtT = tt*200.0f/1048576.0f-50.0f;
  return dev.ahtH>=0 && dev.ahtH<=100 && dev.ahtT>-45 && dev.ahtT<130;
}

// ---------------------------------------------------------------- BMP280
struct Cal { uint16_t T1,P1; int16_t T2,T3,P2,P3,P4,P5,P6,P7,P8,P9; } cal;
inline int16_t le16s(const uint8_t*p){return (int16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));}
inline uint16_t le16u(const uint8_t*p){return (uint16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));}
bool bmp280Init(uint8_t addr) {
  uint8_t id=0;
  if (!regRead(addr,0xD0,&id,1) || id!=0x58) return false;
  uint8_t c[24];
  if (!regRead(addr,0x88,c,24)) return false;
  cal.T1=le16u(c);cal.T2=le16s(c+2);cal.T3=le16s(c+4);
  cal.P1=le16u(c+6);cal.P2=le16s(c+8);cal.P3=le16s(c+10);
  cal.P4=le16s(c+12);cal.P5=le16s(c+14);cal.P6=le16s(c+16);
  cal.P7=le16s(c+18);cal.P8=le16s(c+20);cal.P9=le16s(c+22);
  const uint8_t cfg[2]={0xF5,0x90}, ctrl[2]={0xF4,0x57};
  if (!i2cWrite(addr,cfg,2) || !i2cWrite(addr,ctrl,2)) return false;
  delay(50);
  return true;
}
bool bmp280Read(uint8_t addr, float &outT, float &outP) {
  uint8_t d[6];
  if (!regRead(addr,0xF7,d,6)) return false;
  int32_t ap=((int32_t)d[0]<<12)|((int32_t)d[1]<<4)|(d[2]>>4);
  int32_t at=((int32_t)d[3]<<12)|((int32_t)d[4]<<4)|(d[5]>>4);
  float v1=((float)at/16384.0f-(float)cal.T1/1024.0f)*(float)cal.T2;
  float v2=(float)at/131072.0f-(float)cal.T1/8192.0f;
  v2=v2*v2*(float)cal.T3;
  int32_t tf=(int32_t)(v1+v2);
  outT=(v1+v2)/5120.0f;
  float x1=(float)tf/2.0f-64000.0f;
  float x2=x1*x1*(float)cal.P6/32768.0f + x1*(float)cal.P5*2.0f;
  x2=x2/4.0f+(float)cal.P4*65536.0f;
  x1=((float)cal.P3*x1*x1/524288.0f+(float)cal.P2*x1)/524288.0f;
  x1=(1.0f+x1/32768.0f)*(float)cal.P1;
  if (x1==0.0f) return false;
  float p=1048576.0f-(float)ap;
  p=(p-x2/4096.0f)*6250.0f/x1;
  x1=(float)cal.P9*p*p/2147483648.0f;
  x2=p*(float)cal.P8/32768.0f;
  outP=(p+(x1+x2+(float)cal.P7)/16.0f)/100.0f;
  return outP>300 && outP<1250;
}

// ---------------------------------------------------------------- TMP117（本机医疗级）
bool tmp117Check() {
  uint8_t id[2];
  return regRead(A_TMP,0x0F,id,2) && (((uint16_t)id[0]<<8)|id[1])==0x0117;
}
bool tmp117Read() {
  uint8_t b[2];
  if (!regRead(A_TMP,0x00,b,2)) return false;
  dev.tmpT=(int16_t)(((uint16_t)b[0]<<8)|b[1])*0.0078125f;
  return dev.tmpT>-50 && dev.tmpT<150;
}

// ---------------------------------------------------------------- P3T1755DP（TL062）
bool p3tRead(uint8_t addr) {
  uint8_t b[2];
  if (!regRead(addr,0x00,b,2)) return false;
  int16_t raw=(int16_t)(((uint16_t)b[0]<<8)|b[1]);
  dev.p3tT=(float)(raw>>4)*0.0625f;
  return dev.p3tT>-45 && dev.p3tT<130;
}

// ---------------------------------------------------------------- BMP585（TL062）
void bmp585Start(uint8_t addr) {
  uint8_t a[2]={0x36,0x50}; i2cWrite(addr,a,2);
  uint8_t b[2]={0x37,0x71}; i2cWrite(addr,b,2);
  delay(30);
}
bool bmp585Check(uint8_t addr) {
  uint8_t id=0;
  return regRead(addr,0x01,&id,1) && id==0x51;
}
bool bmp585Read(uint8_t addr) {
  uint8_t d[6];
  if (!regRead(addr,0x1D,d,6)) return false;
  int32_t rt=((int32_t)d[2]<<16)|((int32_t)d[1]<<8)|d[0];
  if (rt>0x7FFFFF) rt-=0x1000000;
  int32_t rp=((int32_t)d[5]<<16)|((int32_t)d[4]<<8)|d[3];
  dev.bmp585T=(float)rt/65536.0f;
  dev.bmp585P=(float)rp/6400.0f;
  return dev.bmp585P>300 && dev.bmp585P<1250 && dev.bmp585T>-45 && dev.bmp585T<130;
}

// ---------------------------------------------------------------- 扫描 & 采样
// 上电后传感器（尤其 AHT20）需要稳定时间，单次扫描可能漏器件；多扫几次取最全结果
void scanDevices() {
  uint8_t best[128]={0};
  int bestCount=0;
  for (int attempt=0; attempt<4; ++attempt) {
    uint8_t seen[128]={0};
    int count=0;
    for (uint8_t a=0x08; a<=0x77; ++a) if (probe(a)) { seen[a]=1; ++count; }
    if (count>bestCount) { memcpy(best,seen,128); bestCount=count; }
    if (count>=8) break;               // 本机组最多 5 个 + TL062 的若干，够全就停
    delay(250);
  }

  dev = DevState();
  dev.deviceCount=bestCount;
  // 打印扫到的地址，便于装壳后排查
  char addrList[160]={0};
  int pos=0;
  for (uint8_t a=0x08; a<=0x77; ++a) {
    if (!best[a]) continue;
    int n=snprintf(addrList+pos, sizeof(addrList)-pos, "0x%02X ", a);
    if (n<=0 || pos+n>=(int)sizeof(addrList)) break;
    pos+=n;
  }
  logf("scan: %d dev [%s]\n", bestCount, addrList);

  // 用 best[] 做后续判定
  uint8_t *seen=best;
  if (seen[A_SHT_A] || seen[A_SHT_B]) {
    dev.shtAddr = seen[A_SHT_A]?A_SHT_A:A_SHT_B;
    dev.sht41 = true;             // SHT4x 无 ID 寄存器，靠地址 + CRC 读数确认
    logf("SHT41 soft reset: %s\n", sht41SoftReset(dev.shtAddr)?"ok":"FAIL");
  }
  if (seen[A_AHT])  dev.aht20  = aht20Init();
  if (seen[A_TMP])  dev.tmp117 = tmp117Check();
  if (seen[A_P3T_A] || seen[A_P3T_B]) {
    dev.p3tAddr = seen[A_P3T_A]?A_P3T_A:A_P3T_B;
    dev.p3t = true;
  }
  if (seen[A_BMP]) {
    dev.bmp280Addr=A_BMP;  dev.bmp280 = bmp280Init(A_BMP);
  } else if (seen[A_BMP_ALT]) {
    dev.bmp280Addr=A_BMP_ALT; dev.bmp280 = bmp280Init(A_BMP_ALT);
  }
  if (seen[A_BMP585_A] || seen[A_BMP585_B]) {
    dev.bmp585Addr = seen[A_BMP585_A]?A_BMP585_A:A_BMP585_B;
    dev.bmp585 = bmp585Check(dev.bmp585Addr);
    if (dev.bmp585) bmp585Start(dev.bmp585Addr);
  }
  dev.eeprom = seen[0x57] || seen[0x50];
  logf("     SHT41=%d@0x%02X AHT20=%d TMP117=%d P3T=%d@0x%02X BMP280=%d BMP585=%d@0x%02X\n",
       dev.sht41, dev.shtAddr, dev.aht20, dev.tmp117, dev.p3t, dev.p3tAddr,
       dev.bmp280, dev.bmp585, dev.bmp585Addr);
}

// 每颗在线传感器都各自采样，互不覆盖。界面据此动态生成卡片。
void sampleAll() {
  dev.shtOk=dev.tmpOk=dev.p3tOk=dev.ahtOk=dev.bmp280Ok=dev.bmp585Ok=false;

  if (dev.sht41)  dev.shtOk  = sht41Read(dev.shtAddr);
  if (dev.tmp117) dev.tmpOk = tmp117Read();
  if (dev.p3t)    dev.p3tOk = p3tRead(dev.p3tAddr);
  if (dev.aht20)  dev.ahtOk = aht20Read();
  if (dev.bmp280) dev.bmp280Ok = bmp280Read(dev.bmp280Addr, dev.bmp280T, dev.bmp280P);
  if (dev.bmp585) dev.bmp585Ok = bmp585Read(dev.bmp585Addr);
}

// ---------------------------------------------------------------- 卡片数据
enum class CardKind { TEMP, HUMI, PRES };
struct Card {
  CardKind kind;
  const char *title;     // 传感器型号（卡上标题）
  char value[16];
  const char *unit;
  char source[32];       // 来源标注（存副本，避免局部缓冲失效）
  char detail[128];
  bool online;
};
const int MAX_CARDS = 8;
Card cards[MAX_CARDS];
int  cardCount=0;

// 内部辅助：填一张卡
static void pushCard(CardKind kind, const char *title, float v, const char *fmt,
                     const char *unit, const char *src, bool ok, const char *detail) {
  if (cardCount>=MAX_CARDS) return;
  Card &c = cards[cardCount++];
  c.kind=kind; c.title=title; c.unit=unit; c.online=ok;
  snprintf(c.source,sizeof(c.source),"%s",src);
  c.value[0]=0;
  if (ok) snprintf(c.value,sizeof(c.value),fmt,v);
  snprintf(c.detail,sizeof(c.detail),"%s",detail);
}

// 动态生成：上电扫描到哪颗就显示哪颗，全部在线传感器都出卡，不再按优先级只留一颗
void buildCards() {
  cardCount=0;

  // SHT41：温度 + 湿度（高精度 ±0.2℃ / ±2%RH，两颗独立卡片）
  if (dev.sht41) {
    char s[32], d[128];
    snprintf(s,sizeof(s),"SHT41 · 0x%02X",dev.shtAddr);
    snprintf(d,sizeof(d),"SHT41  I2C 0x%02X\n精度 ±0.2℃ / ±2%%RH\n高精度温湿度一体探头",dev.shtAddr);
    pushCard(CardKind::TEMP, "SHT41温", dev.shtT, "%.2f", "°C", s, dev.shtOk, d);
    snprintf(d,sizeof(d),"SHT41  I2C 0x%02X\n相对湿度 · 16bit\n与温度共用同一颗传感器",dev.shtAddr);
    pushCard(CardKind::HUMI, "SHT41湿", dev.shtH, "%.1f", "%RH", s, dev.shtOk, d);
  }
  // 温度探头：TMP117（本机医疗级）
  if (dev.tmp117)
    pushCard(CardKind::TEMP, "TMP117", dev.tmpT, "%.2f", "°C", "TMP117 · 0x48",
             dev.tmpOk, "TMP117  I2C 0x48\n精度 ±0.1℃ (16bit)\n外接探头 · 放壳外测环境温度");
  // 温度探头：P3T1755DP（TL062）
  if (dev.p3t) {
    char s[32], det[128];
    snprintf(s,sizeof(s),"P3T · 0x%02X",dev.p3tAddr);
    snprintf(det,sizeof(det),"P3T1755DP  I2C 0x%02X\n12bit · 0.0625℃/LSB\nTL062 板载温度传感器",dev.p3tAddr);
    pushCard(CardKind::TEMP, "P3T1755", dev.p3tT, "%.2f", "°C", s, dev.p3tOk, det);
  }
  // AHT20：壳内温度 + 湿度
  if (dev.aht20) {
    pushCard(CardKind::TEMP, "AHT20温", dev.ahtT, "%.1f", "°C", "AHT20 · 0x38",
             dev.ahtOk, "AHT20  I2C 0x38\n壳内温度 · 受背光影响\n建议用外接探头测环境温度");
    pushCard(CardKind::HUMI, "AHT20湿", dev.ahtH, "%.1f", "%RH", "AHT20 · 0x38",
             dev.ahtOk, "AHT20  I2C 0x38\n相对湿度 · 20bit\n与温度共用同一颗传感器");
  }
  // 气压：BMP280（本机）
  if (dev.bmp280) {
    char d[96];
    snprintf(d,sizeof(d),"BMP280  I2C 0x%02X\n气压 · 芯片温度 %.1f℃\n温度仅用于内部补偿", dev.bmp280Addr, dev.bmp280T);
    pushCard(CardKind::PRES, "BMP280", dev.bmp280P, "%.0f", "hPa", "BMP280",
             dev.bmp280Ok, d);
  }
  // 气压：BMP585（TL062）
  if (dev.bmp585) {
    char d[96];
    snprintf(d,sizeof(d),"BMP585  I2C 0x%02X\n气压 + 温度\nTL062 板载传感器", dev.bmp585Addr);
    pushCard(CardKind::PRES, "BMP585", dev.bmp585P, "%.0f", "hPa", "BMP585",
             dev.bmp585Ok, d);
  }
}

// ---------------------------------------------------------------- 时间 / 天气
char dateStr[32] = "----年--月--日";
struct Weather {
  bool  ok=false;
  float temp=0;
  int   code=-1;
  float hi=0, lo=0;
  uint32_t lastMs=0;
} wx;
// 默认坐标（上海浦东新区）；连上 WiFi 后可用串口命令 "loc:纬度,经度" 改，存 Preferences
float wxLat=31.23f, wxLon=121.56f;

const char* wxDesc(int c) {
  if (c==0) return "晴";
  if (c==1||c==2) return "多云";
  if (c==3) return "阴";
  if (c==45||c==48) return "雾";
  if (c>=51&&c<=57) return "毛毛雨";
  if (c>=61&&c<=67) return "雨";
  if (c>=71&&c<=77) return "雪";
  if (c>=80&&c<=82) return "阵雨";
  if (c>=95) return "雷阵雨";
  return "未知";
}
// 天气图标类别：0晴 1多云 2阴/雾 3雨 4雪 5雷
int wxIcon(int c) {
  if (c==0) return 0;
  if (c==1||c==2) return 1;
  if (c==3||c==45||c==48) return 2;
  if (c>=51&&c<=67) return 3;
  if (c>=71&&c<=77) return 4;
  if (c>=80&&c<=99) return (c>=95)?5:3;
  return 1;
}
// 从 JSON 里取某个 key 后的第一个"数字"值，跳过 units 块里的同名字符串键。
// 找不到数字返回 NAN。
float jsonNum(const String &s, const char *key) {
  int from=0;
  while (from<(int)s.length()) {
    int p=s.indexOf(key,from);
    if (p<0) break;
    int q=p+strlen(key);
    while (q<(int)s.length() && (s.charAt(q)==' '||s.charAt(q)==':')) ++q;
    // 字符串值（如 "°C"/"wmo code"）跳过，继续找下一个同名键
    if (q<(int)s.length() && s.charAt(q)=='"') { from=q+1; continue; }
    int e=q;
    while (e<(int)s.length() &&
           (isDigit(s.charAt(e))||s.charAt(e)=='-'||s.charAt(e)=='.'||s.charAt(e)=='+')) ++e;
    if (e>q) return s.substring(q,e).toFloat();
    from=q+1;
  }
  return NAN;
}
void fetchWeather() {
  if (WiFi.status()!=WL_CONNECTED) return;
  // open-meteo 的 HTTP 端口会返回 400，必须用 HTTPS。
  // 天气是非敏感公开数据，用 setInsecure 跳过证书校验，省去 CA bundle 的 Flash 开销。
  WiFiClientSecure client;
  client.setTimeout(8000);
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(8000);
  char url[256];
  snprintf(url,sizeof(url),
    "https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f"
    "&current=temperature_2m,weather_code&daily=temperature_2m_max,temperature_2m_min"
    "&timezone=Asia%%2FShanghai&forecast_days=1", wxLat, wxLon);
  if (!http.begin(client, url)) { logf("weather: begin failed\n"); return; }
  int rc=http.GET();
  if (rc!=200) {
    String err=http.getString();
    logf("weather: HTTP %d body=%.200s\n", rc, err.c_str());
    logf("weather: url=%s\n", url);
    http.end(); return;
  }
  String body=http.getString();
  http.end();
  float t=jsonNum(body,"\"temperature_2m\":");
  float c=jsonNum(body,"\"weather_code\":");
  float hi=jsonNum(body,"\"temperature_2m_max\":[");
  float lo=jsonNum(body,"\"temperature_2m_min\":[");
  if (isnan(t)) { logf("weather: parse failed\n"); return; }
  wx.temp=t; wx.code=(int)c; wx.hi=hi; wx.lo=lo;
  wx.ok=true; wx.lastMs=millis();
  logf("weather: %.1fC code=%d hi=%.1f lo=%.1f\n", wx.temp, wx.code, wx.hi, wx.lo);
}

// ---------------------------------------------------------------- WiFi 状态
enum class WifiState { IDLE, SCANNING, CONNECTING, CONNECTED, FAILED };
WifiState wifiState = WifiState::IDLE;
String savedSsid, savedPass;
String inputSsid, inputPass;
int scanCount=0, scanPage=0;
uint32_t connectStartMs=0;
char clockStr[16] = "--:--";

void saveCredentials(const String &ssid, const String &pass) {
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  savedSsid=ssid; savedPass=pass;
}
void startConnect(const String &ssid, const String &pass) {
  inputSsid=ssid; inputPass=pass;
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  wifiState=WifiState::CONNECTING;
  connectStartMs=millis();
  logf("wifi: connecting to %s\n", ssid.c_str());
}

// ---------------------------------------------------------------- 页面与按钮
enum class Page { HOME, DETAIL, WIFI, KEYBOARD };
Page page = Page::HOME;
int detailIdx=0;

struct Btn { int16_t x,y,w,h; int id; };
Btn btns[64];
int btnCount=0;
void addBtn(int x,int y,int w,int h,int id) {
  if (btnCount<64) btns[btnCount++]={ (int16_t)x,(int16_t)y,(int16_t)w,(int16_t)h,id };
}
int hitBtn(int x,int y) {
  for (int i=btnCount-1;i>=0;--i) {
    const Btn &b=btns[i];
    if (x>=b.x && x<b.x+b.w && y>=b.y && y<b.y+b.h) return b.id;
  }
  return 0;
}
bool inRect(int x,int y,int rx,int ry,int rw,int rh) {
  return x>=rx && x<rx+rw && y>=ry && y<ry+rh;
}

// 按钮 id 约定
enum { ID_NONE=0, ID_BACK=-1, ID_SCAN=-2, ID_CONNECT=-3, ID_CANCEL=-4,
       ID_SHIFT=-5, ID_LAYOUT=-6, ID_SHOW=-7, ID_NET_BASE=200, ID_CARD_BASE=100 };

// 键盘布局状态
bool kbUpper=false, kbNumeric=false, kbShowPass=false;

// ---------------------------------------------------------------- 通用绘制
void text(const char *s, int x, int y, uint16_t color, const lgfx::IFont *font, uint8_t size=1) {
  lcd.setTextDatum(top_left);
  lcd.setTextSize(size);
  lcd.setTextColor(color);
  lcd.drawString(s, x, y, font);
}
void textC(const char *s, int cx, int y, uint16_t color, const lgfx::IFont *font, uint8_t size=1) {
  lcd.setTextDatum(top_center);
  lcd.setTextSize(size);
  lcd.setTextColor(color);
  lcd.drawString(s, cx, y, font);
}

// 内置 Font2/Font4 只有 ASCII，‹(U+2039) / ⇧(U+21E7) / 🔒(U+1F512) 都不在字库里，
// 直接 drawString 会画成缺字方框（tofu）。这几个图标改成图元手绘。
void drawBackChevron(int cx, int cy, int r, uint16_t color) {
  lcd.drawLine(cx+r, cy-r,   cx-r, cy,   color);
  lcd.drawLine(cx-r, cy,     cx+r, cy+r, color);
  lcd.drawLine(cx+r, cy-r+1, cx-r, cy+1, color);
  lcd.drawLine(cx-r, cy+1,   cx+r, cy+r+1, color);
}
void drawShiftIcon(int cx, int cy, uint16_t color) {
  // 上箭头：三角 + 竖杆
  lcd.fillTriangle(cx, cy-8, cx-8, cy+1, cx+8, cy+1, color);
  lcd.fillRect(cx-2, cy+1, 5, 8, color);
}
void drawLockIcon(int cx, int cy, uint16_t color) {
  // 锁梁（倒 U）
  lcd.drawLine(cx-4, cy-1, cx-4, cy-5, color);
  lcd.drawLine(cx-4, cy-5, cx+4, cy-5, color);
  lcd.drawLine(cx+4, cy-5, cx+4, cy-1, color);
  // 锁体 + 钥匙孔
  lcd.fillRect(cx-6, cy-1, 13, 8, color);
  lcd.fillRect(cx-1, cy+1, 2, 3, C_CARD());
}
// 内置 Font2/Font4/Font7 都不含 °(U+00B0)，直接画会显示成方框。
// 这里先画数字，再用空心小圆手绘度数符号，可选再跟一个 C。
// 返回绘制结束后的 x 坐标。
int tempNum(const char *num, int x, int y, uint16_t color,
            const lgfx::IFont *font, uint8_t size, bool withC) {
  text(num, x, y, color, font, size);
  int w = lcd.textWidth(num, font);   // textWidth 已按 setTextSize 缩放
  int r = (size>=2) ? 3 : 2;
  int cx = x + w + r + 2;
  lcd.drawCircle(cx, y + r + 1, r, color);
  if (withC) {
    lcd.setTextDatum(top_left);
    lcd.setTextSize(size>=2?2:1);
    lcd.setTextColor(color);
    lcd.drawString("C", cx + r + 3, y + (size>=2?6:2), &fonts::Font2);
  }
  return cx + r + (withC ? (size>=2?24:14) : 2);
}
void drawHeader(const char *title) {
  lcd.fillRect(0,0,lcd.width(),40,C_CARD());
  lcd.fillRect(0,39,lcd.width(),1,C_LINE());
  addBtn(6,4,60,32,ID_BACK);
  drawBackChevron(30, 20, 8, C_TEXT());
  textC(title, lcd.width()/2, 12, C_TEXT(), &fonts::efontCN_16, 1);
}
void drawStatusBar() {
  // 主界面只显示时间 / 日期 / 天气，不画任何标题、下拉箭头或 WiFi 提示
}

// 天气图标（cx,cy 为中心，尺寸约 48x48）
void drawWeatherIcon(int cx,int cy,int kind,uint16_t fg) {
  switch (kind) {
    case 0: // 晴：实心圆 + 光芒
      for (int a=0;a<360;a+=45) {
        float rad=a*M_PI/180.0f;
        lcd.drawLine(cx+(int)(20*cosf(rad)),cy+(int)(20*sinf(rad)),
                     cx+(int)(27*cosf(rad)),cy+(int)(27*sinf(rad)),fg);
      }
      lcd.fillCircle(cx,cy,13,fg);
      break;
    case 1: // 多云：小太阳 + 云
      lcd.fillCircle(cx-10,cy-8,8,fg);
      lcd.fillRoundRect(cx-16,cy-6,34,20,8,C_CARD());
      lcd.fillCircle(cx-6,cy-2,10,C_CARD());
      lcd.fillCircle(cx+8,cy-4,12,C_CARD());
      lcd.fillRoundRect(cx-16,cy+4,34,12,6,C_CARD());
      { uint16_t cloud=lcd.color565(150,160,175);
        lcd.drawRoundRect(cx-16,cy-6,34,20,8,cloud);
        lcd.fillCircle(cx+8,cy-4,12,cloud);
        lcd.fillRoundRect(cx-16,cy+4,34,12,6,cloud); }
      break;
    case 2: // 阴/雾：灰云
      { uint16_t cloud=lcd.color565(130,140,155);
        lcd.fillCircle(cx-8,cy+2,11,cloud);
        lcd.fillCircle(cx+8,cy,13,cloud);
        lcd.fillRoundRect(cx-18,cy+2,36,14,7,cloud); }
      break;
    case 3: // 雨：云 + 雨滴
      { uint16_t cloud=lcd.color565(110,125,145);
        lcd.fillCircle(cx-8,cy-8,10,cloud);
        lcd.fillCircle(cx+8,cy-10,12,cloud);
        lcd.fillRoundRect(cx-18,cy-8,36,13,6,cloud);
        uint16_t rain=lcd.color565(70,150,220);
        for (int i=-1;i<=1;++i) lcd.drawLine(cx+i*11,cy+9,cx+i*11-3,cy+20,rain); }
      break;
    case 4: // 雪：云 + 雪花
      { uint16_t cloud=lcd.color565(130,140,155);
        lcd.fillCircle(cx-8,cy-8,10,cloud);
        lcd.fillCircle(cx+8,cy-10,12,cloud);
        lcd.fillRoundRect(cx-18,cy-8,36,13,6,cloud);
        uint16_t snow=lcd.color565(120,190,230);
        for (int i=-1;i<=1;++i) { int sx=cx+i*11,sy=cy+15;
          lcd.drawLine(sx-3,sy,sx+3,sy,snow); lcd.drawLine(sx,sy-3,sx,sy+3,snow); } }
      break;
    case 5: // 雷：云 + 闪电
      { uint16_t cloud=lcd.color565(100,110,130);
        lcd.fillCircle(cx-8,cy-8,10,cloud);
        lcd.fillCircle(cx+8,cy-10,12,cloud);
        lcd.fillRoundRect(cx-18,cy-8,36,13,6,cloud);
        uint16_t bolt=lcd.color565(255,170,0);
        lcd.fillTriangle(cx+2,cy+6,cx-7,cy+18,cx-1,cy+18,bolt);
        lcd.fillTriangle(cx-1,cy+12,cx-8,cy+26,cx-3,cy+22,bolt); }
      break;
  }
}

// ---------------------------------------------------------------- 主界面
void drawHome() {
  btnCount=0;
  lcd.fillScreen(C_BG());
  const int W = lcd.width();   // 480

  // ===== 顶部一行：日期（左）+ 天气（右）并排 =====
  int wy=12;
  text(dateStr, 14, wy+8, C_SUB(), &fonts::efontCN_16, 1);
  int dateW=lcd.textWidth(dateStr,&fonts::efontCN_16);
  int iconCx=14+dateW+40;                      // 紧跟日期右侧
  if (iconCx<260) iconCx=260;                  // 天气至少排到屏幕中偏右
  if (wx.ok) {
    drawWeatherIcon(iconCx,wy+16,wxIcon(wx.code),C_ACCENT());
    char wt[16];
    snprintf(wt,sizeof(wt),"%.0f",wx.temp);
    tempNum(wt, iconCx+36, wy+4, C_ACCENT(), &fonts::Font4, 2, false);
    char wr[48];
    if (!isnan(wx.hi) && !isnan(wx.lo))
      snprintf(wr,sizeof(wr),"%s %.0f/%.0f",wxDesc(wx.code),wx.hi,wx.lo);
    else
      snprintf(wr,sizeof(wr),"%s",wxDesc(wx.code));
    int dx=iconCx+92;
    text(wr, dx, wy+12, C_TEXT(), &fonts::efontCN_16, 1);
    lcd.drawCircle(dx+lcd.textWidth(wr,&fonts::efontCN_16)+4, wy+14, 2, C_TEXT());
  } else {
    drawWeatherIcon(iconCx,wy+16,1,C_SUB());
  }

  // ===== 时钟：整个屏幕 Y 轴正中央 =====
  const int H=lcd.height();                    // 320
  lcd.setTextDatum(middle_center);
  lcd.setTextSize(2);
  lcd.setTextColor(C_TEXT());
  lcd.drawString(clockStr, W/2, H/2, &fonts::Font7);

  // ===== 底部：传感器紧凑列表（每颗一行，字号调小，不显示来源） =====
  const int n = cardCount;
  if (n>0) {
    const int margin=12, areaTop=212, areaH=100, gap=4;   // 212 ~ 312
    int rh=(areaH-(n-1)*gap)/n;               // 每行高度（n 颗均分）
    int cw=W-2*margin;
    // 数值统一用小字号 Font2，避免占太大空间
    const lgfx::IFont *vf=&fonts::Font2;
    for (int i=0;i<n;++i) {
      Card &c=cards[i];
      int y=areaTop+i*(rh+gap), x=margin;
      lcd.fillRoundRect(x,y,cw,rh,7,C_CARD());
      uint16_t accent = c.kind==CardKind::TEMP ? C_ACCENT() :
                        (c.kind==CardKind::HUMI ? C_GREEN() : lcd.color565(64,140,220));
      lcd.fillRoundRect(x+8,y+(rh-12)/2,4,12,2,accent);
      // 左侧：型号小字，垂直居中
      lcd.setTextDatum(middle_left);
      lcd.setTextSize(1);
      lcd.setTextColor(C_SUB());
      lcd.drawString(c.source, x+20, y+rh/2, &fonts::efontCN_16);
      // 右侧：数值（垂直居中，靠右）
      if (c.online) {
        char val[24];
        lcd.setTextDatum(middle_right);
        lcd.setTextSize(1);
        lcd.setTextColor(C_TEXT());
        if (c.kind==CardKind::TEMP) {
          snprintf(val,sizeof(val),"%s",c.value);
          int vw=lcd.textWidth(val,vf);
          int vx=x+cw-vw-16;
          tempNum(val, vx, y+rh/2-7, C_TEXT(), vf, 1, true);
        } else {
          snprintf(val,sizeof(val),"%s%s",c.value,c.unit);
          lcd.drawString(val, x+cw-12, y+rh/2, vf);
        }
      }
      addBtn(x,y,cw,rh,ID_CARD_BASE+i);
    }
  }
}

// 只重画整屏 Y 轴居中的时钟区域，避免为了秒而每秒整屏重绘。
// Font7 字号 2：字高 48*2=96px，中心 y=160 时占 112~208；
// 清除 100~212 正好覆盖，且不会碰到下方从 212 开始的传感器行。
void drawClockOnly() {
  const int W=lcd.width(), H=lcd.height();
  lcd.fillRect(0, 100, W, 112, C_BG());
  lcd.setTextDatum(middle_center);
  lcd.setTextSize(2);
  lcd.setTextColor(C_TEXT());
  lcd.drawString(clockStr, W/2, H/2, &fonts::Font7);
}

// ---------------------------------------------------------------- 详情页
void drawDetail() {
  btnCount=0;
  lcd.fillScreen(C_BG());
  drawHeader(cards[detailIdx].title);
  Card &c=cards[detailIdx];
  lcd.fillRoundRect(12,56,lcd.width()-24,120,16,C_CARD());
  if (c.online) {
    if (c.kind==CardKind::TEMP)
      tempNum(c.value, 34, 74, C_ACCENT(), &fonts::Font7, 2, true);
    else {
      text(c.value, 34, 74, C_ACCENT(), &fonts::Font7, 2);
      int vw=lcd.textWidth(c.value, &fonts::Font7);
      text(c.unit, 40+vw, 110, C_SUB(), &fonts::Font2, 2);
    }
  } else {
    text("--", 34, 74, C_SUB(), &fonts::Font7, 2);
  }
  lcd.fillRoundRect(12,190,lcd.width()-24,110,16,C_CARD());
  // 详情按行拆分
  int ly=204;
  char line[96];
  const char *p=c.detail;
  while (*p) {
    const char *nl=strchr(p,'\n');
    size_t len=nl?(size_t)(nl-p):strlen(p);
    if (len>=sizeof(line)) len=sizeof(line)-1;
    memcpy(line,p,len); line[len]='\0';
    text(line, 30, ly, C_TEXT(), &fonts::efontCN_16, 1);
    ly+=24;
    if (!nl) break;
    p=nl+1;
  }
}

// ---------------------------------------------------------------- WiFi 页
void drawWifi() {
  btnCount=0;
  lcd.fillScreen(C_BG());
  drawHeader("WiFi 设置");

  // 当前状态卡
  lcd.fillRoundRect(12,50,lcd.width()-24,56,12,C_CARD());
  if (wifiState==WifiState::CONNECTED) {
    char s[96];
    snprintf(s,sizeof(s),"已连接：%s", savedSsid.c_str());
    text(s, 26, 60, C_GREEN(), &fonts::efontCN_16, 1);
    char ip[96];
    snprintf(ip,sizeof(ip),"IP：%s", WiFi.localIP().toString().c_str());
    text(ip, 26, 82, C_TEXT(), &fonts::efontCN_16, 1);
  } else if (wifiState==WifiState::CONNECTING) {
    text("正在连接，请稍候…", 26, 68, C_ACCENT(), &fonts::efontCN_16, 1);
  } else {
    text("未连接", 26, 68, C_SUB(), &fonts::efontCN_16, 1);
  }

  // 扫描按钮
  int sx=lcd.width()-118, sy=54;
  lcd.fillRoundRect(sx,sy,96,48,10,C_ACCENT());
  addBtn(sx,sy,96,48,ID_SCAN);
  textC("扫描网络", sx+48, sy+16, C_CARD(), &fonts::efontCN_16, 1);

  // 网络列表（每页 6 条）
  const int perPage=6, rowH=30, listY=116;
  if (wifiState==WifiState::SCANNING) {
    text("正在扫描附近网络…", 26, listY+20, C_SUB(), &fonts::efontCN_16, 1);
    return;
  }
  if (wifiState==WifiState::CONNECTING) {
    text("正在连接，请稍候…", 26, listY+20, C_ACCENT(), &fonts::efontCN_16, 1);
    return;
  }
  if (scanCount==0) {
    text("点击「扫描网络」查找 WiFi", 26, listY+20, C_SUB(), &fonts::efontCN_16, 1);
    char savedLine[96];
    snprintf(savedLine, sizeof(savedLine), "已保存：%s", savedSsid.c_str());
    text(savedLine, 26, listY+48, C_SUB(), &fonts::efontCN_16, 1);
    return;
  }
  int maxPage=(scanCount+perPage-1)/perPage-1;
  for (int i=0;i<perPage;++i) {
    int idx=scanPage*perPage+i;
    if (idx>=scanCount) break;
    int y=listY+i*rowH;
    lcd.fillRoundRect(12,y,lcd.width()-24,rowH-3,6,C_CARD());
    char line[96];
    int rssi=WiFi.RSSI(idx);
    snprintf(line,sizeof(line),"%s   %d dBm", WiFi.SSID(idx).c_str(), rssi);
    text(line, 24, y+6, C_TEXT(), &fonts::efontCN_16, 1);
    if (WiFi.encryptionType(idx)==WIFI_AUTH_OPEN) {
      text("开放", lcd.width()-56, y+6, C_GREEN(), &fonts::efontCN_16, 1);
    } else {
      drawLockIcon(lcd.width()-44, y+14, C_SUB());
    }
    addBtn(12,y,lcd.width()-24,rowH-3,ID_NET_BASE+idx);
  }
  // 翻页
  if (scanPage>0) {
    lcd.fillRoundRect(12,listY+perPage*rowH+4,60,26,8,C_KEYFN());
    addBtn(12,listY+perPage*rowH+4,60,26,-10);
    textC("上一页", 42, listY+perPage*rowH+10, C_TEXT(), &fonts::efontCN_16, 1);
  }
  if (scanPage<maxPage) {
    int px=lcd.width()-72;
    lcd.fillRoundRect(px,listY+perPage*rowH+4,60,26,8,C_KEYFN());
    addBtn(px,listY+perPage*rowH+4,60,26,-11);
    textC("下一页", px+30, listY+perPage*rowH+10, C_TEXT(), &fonts::efontCN_16, 1);
  }
}

// ---------------------------------------------------------------- 虚拟键盘
const char* kbLettersLower[3] = {"qwertyuiop","asdfghjkl","zxcvbnm"};
const char* kbLettersUpper[3] = {"QWERTYUIOP","ASDFGHJKL","ZXCVBNM"};
const char* kbDigits = "1234567890";

// 按字符数截断（不劈开 UTF-8 多字节），用于标题里的 SSID
String utf8Head(const String &s, size_t maxChars) {
  size_t i=0, n=0;
  while (i<s.length() && n<maxChars) {
    unsigned char c=(unsigned char)s[i];
    size_t len = (c<0x80)?1:((c&0xE0)==0xC0)?2:((c&0xF0)==0xE0)?3:((c&0xF8)==0xF0)?4:1;
    i+=len; ++n;
  }
  return (i>=s.length()) ? s : s.substring(0,i) + "...";
}

// 按像素宽度只保留尾部（超长时前面加 ...），用于密码框
String fitTail(const String &s, int maxW, const lgfx::IFont *font, uint8_t size) {
  lcd.setTextSize(size);
  if (lcd.textWidth(s.c_str(), font) <= maxW) return s;
  int p=0;
  while (p<(int)s.length()) {
    ++p;
    while (p<(int)s.length() && ((unsigned char)s[p]&0xC0)==0x80) ++p;  // 跳过 UTF-8 续字节
    String cand = String("...") + s.substring(p);
    if (lcd.textWidth(cand.c_str(), font) <= maxW) return cand;
  }
  return "...";
}

void drawKeyboard() {
  btnCount=0;
  lcd.fillScreen(C_BG());
  // 顶部（SSID 过长时按字符截断，标题不顶出屏幕）
  lcd.fillRect(0,0,lcd.width(),40,C_CARD());
  lcd.fillRect(0,39,lcd.width(),1,C_LINE());
  addBtn(6,4,60,32,ID_BACK);
  drawBackChevron(30, 20, 8, C_TEXT());
  textC(("连接 " + utf8Head(inputSsid, 20)).c_str(), lcd.width()/2+20, 12, C_TEXT(), &fonts::efontCN_16, 1);

  // 密码框（长密码只显示尾部，别压到右边「显/隐」按钮上）
  lcd.fillRoundRect(12,48,lcd.width()-24,40,8,C_CARD());
  String shown;
  if (kbShowPass) shown=inputPass;
  else { for (size_t i=0;i<inputPass.length();++i) shown+="*"; }
  if (shown.length()==0) {
    text("输入密码", 24, 64, C_SUB(), &fonts::efontCN_16, 1);
  } else {
    shown = fitTail(shown, lcd.width()-24-12-56, &fonts::Font2, 2);
    text(shown.c_str(), 24, 58, C_TEXT(), &fonts::Font2, 2);
  }
  // 显示/隐藏切换
  lcd.fillRoundRect(lcd.width()-64,52,44,32,8,C_KEYFN());
  addBtn(lcd.width()-64,52,44,32,ID_SHOW);
  textC(kbShowPass?"隐":"显", lcd.width()-42, 60, C_TEXT(), &fonts::efontCN_16, 1);

  int keyH=38, gap=4, rowY[5]={94,136,178,220,262};
  const int W=lcd.width();
  // 字母/数字行
  if (!kbNumeric) {
    // 三行统一键宽，按最长的 10 键行算：kw=42。
    // 关键：第 3 行是 SHIFT + 7 键 = 8 槽，必须按 8 槽居中。
    // 旧写法按 7 槽算宽度后还把整行右移一个键位，最后 m 键落到 472..534，超出 480 屏宽。
    const int kw=(W-20-9*gap)/10;
    for (int r=0;r<3;++r) {
      const char *row = kbUpper?kbLettersUpper[r]:kbLettersLower[r];
      int len=strlen(row);
      int slots = len + (r==2 ? 1 : 0);          // 第 3 行多一个 SHIFT
      int total = slots*kw + (slots-1)*gap;
      int sx = (W-total)/2;                       // 整行居中
      if (r==2) {                                 // SHIFT 占第一槽
        lcd.fillRoundRect(sx,rowY[r],kw,keyH,7,kbUpper?C_ACCENT():C_KEYFN());
        drawShiftIcon(sx+kw/2, rowY[r]+keyH/2, kbUpper?C_CARD():C_TEXT());
        addBtn(sx,rowY[r],kw,keyH,ID_SHIFT);
      }
      int x0 = sx + (r==2 ? kw+gap : 0);          // 第 3 行让出 SHIFT 位
      for (int i=0;i<len;++i) {
        int x=x0+i*(kw+gap);
        lcd.fillRoundRect(x,rowY[r],kw,keyH,7,C_KEY());
        char lbl[2]={row[i],0};
        textC(lbl, x+kw/2, rowY[r]+10, C_TEXT(), &fonts::Font2, 2);
        addBtn(x,rowY[r],kw,keyH,(int)row[i]);
      }
    }
  } else {
    int kw=(lcd.width()-20-9*gap)/10;
    for (int i=0;i<10;++i) {
      int x=10+i*(kw+gap);
      lcd.fillRoundRect(x,rowY[0],kw,keyH,7,C_KEY());
      char lbl[2]={kbDigits[i],0};
      textC(lbl, x+kw/2, rowY[0]+10, C_TEXT(), &fonts::Font2, 2);
      addBtn(x,rowY[0],kw,keyH,(int)kbDigits[i]);
    }
    const char *sym="-,.;!?@#$%&*()";
    int sl=strlen(sym), sw=(lcd.width()-20-(sl-1)*gap)/sl;
    for (int i=0;i<sl;++i) {
      int x=10+i*(sw+gap);
      lcd.fillRoundRect(x,rowY[1],sw,keyH,7,C_KEY());
      char lbl[2]={sym[i],0};
      textC(lbl, x+sw/2, rowY[1]+10, C_TEXT(), &fonts::Font2, 1);
      addBtn(x,rowY[1],sw,keyH,(int)sym[i]);
    }
  }

  // 功能行：布局切换 / 退格 / 取消 / 连接
  int fw=(lcd.width()-20-3*gap)/4;
  const char *fl[4]={ kbNumeric?"ABC":"123", "退格", "取消", "连接" };
  int fids[4]={ID_LAYOUT, ID_CANCEL, ID_CANCEL, ID_CONNECT}; // 退格下面单独处理
  for (int i=0;i<4;++i) {
    int x=10+i*(fw+gap);
    uint16_t bg = (i==0||i==1)?C_KEYFN():(i==3?C_ACCENT():C_KEY());
    lcd.fillRoundRect(x,rowY[4],fw,keyH,7,bg);
    textC(fl[i], x+fw/2, rowY[4]+10, (i==3)?C_CARD():C_TEXT(), &fonts::efontCN_16, 1);
    int id = (i==0)?ID_LAYOUT : (i==1)?8 : (i==2)?ID_CANCEL : ID_CONNECT; // 8=退格控制码
    addBtn(x,rowY[4],fw,keyH,id);
  }
}

// ---------------------------------------------------------------- 事件处理
void gotoWifi() { page=Page::WIFI; scanPage=0; drawWifi(); }
void gotoHome() { page=Page::HOME; drawHome(); }

void onChar(char ch) {
  if (inputPass.length()<63) inputPass+=ch;
  logf("key: '%c' -> len=%d\n", ch, inputPass.length());
  drawKeyboard();
}
void doBackspace() {
  if (inputPass.length()) inputPass.remove(inputPass.length()-1);
  drawKeyboard();
}

void handleTap(int x,int y) {
  int id=hitBtn(x,y);
  if (page==Page::HOME) {
    if (id>=ID_CARD_BASE) { detailIdx=id-ID_CARD_BASE; page=Page::DETAIL; drawDetail(); }
  } else if (page==Page::DETAIL) {
    if (id==ID_BACK || inRect(x,y,0,0,lcd.width(),40)) gotoHome();
  } else if (page==Page::WIFI) {
    if (id==ID_BACK || inRect(x,y,0,0,lcd.width(),40)) { gotoHome(); return; }
    if (id==ID_SCAN) {
      if (wifiState==WifiState::CONNECTING) return;
      wifiState=WifiState::SCANNING; drawWifi();
      WiFi.mode(WIFI_STA);
      scanCount=WiFi.scanNetworks();
      scanPage=0;
      wifiState=WifiState::IDLE;
      logf("wifi scan: %d networks\n", scanCount);
      drawWifi();
      return;
    }
    if (id==-10 && scanPage>0) { --scanPage; drawWifi(); return; }
    if (id==-11) { ++scanPage; drawWifi(); return; }
    if (id>=ID_NET_BASE) {
      int idx=id-ID_NET_BASE;
      inputSsid=WiFi.SSID(idx);
      inputPass="";
      kbUpper=false; kbNumeric=(WiFi.encryptionType(idx)==WIFI_AUTH_OPEN);
      kbShowPass=false;
      page=Page::KEYBOARD; drawKeyboard();
      return;
    }
  } else if (page==Page::KEYBOARD) {
    if (id==ID_BACK || inRect(x,y,0,0,lcd.width(),40)) { page=Page::WIFI; drawWifi(); return; }
    if (id==ID_SHIFT) { kbUpper=!kbUpper; drawKeyboard(); return; }
    if (id==ID_LAYOUT) { kbNumeric=!kbNumeric; drawKeyboard(); return; }
    if (id==ID_SHOW) { kbShowPass=!kbShowPass; drawKeyboard(); return; }
    if (id==8) { doBackspace(); return; }
    if (id==ID_CANCEL) { page=Page::WIFI; drawWifi(); return; }
    if (id==ID_CONNECT) {
      if (inputSsid.length()==0) return;
      startConnect(inputSsid, inputPass);
      page=Page::WIFI; drawWifi();
      return;
    }
    if (id>0 && id<128) { onChar((char)id); return; }
  }
}

// 触摸状态
bool touched=false;
bool ignoreUntilRelease=false;  // 手势/键盘输入后，本次按压不再重复判定，直到松手
int tX0=0,tY0=0,tX1=0,tY1=0;
uint32_t lastTapMs=0;           // 上次有效点击时间（去抖）
int falseFrames=0;              // 连续未触摸帧数（松手去抖）
const int        RELEASE_FRAMES=4;    // 连续 N 帧无触摸才算真松手（GT1151Q 偶发丢帧）
const uint32_t   TAP_GAP_MS=150;      // 两次点击最小间隔

void pollTouch() {
  uint16_t x=0,y=0;
  bool down=lcd.getTouch(&x,&y);
  uint32_t now=millis();

  if (down) {
    falseFrames=0;
    if (!touched) {
      touched=true; tX0=x; tY0=y; tX1=x; tY1=y;
      // 键盘页：按下沿立即输入一个字符。一次物理按压只触发一次，
      // 靠 touched + 时间窗双重去抖，杜绝"按一次出一串重复字符"。
      if (page==Page::KEYBOARD && now-lastTapMs>=TAP_GAP_MS) {
        lastTapMs=now;
        ignoreUntilRelease=true;
        handleTap(x,y);
        return;
      }
    }
    tX1=x; tY1=y;
    if (!ignoreUntilRelease) {
      int dx=(int)tX1-(int)tX0, dy=(int)tY1-(int)tY0;
      // 主界面下拉进入 WiFi：按下期间实时判定（不依赖抬手，GT1151Q 抬手常丢失）
      if (page==Page::HOME && dy>50 && abs(dy)>abs(dx)) {
        ignoreUntilRelease=true;
        logf("swipe down dy=%d -> wifi\n", dy);
        gotoWifi(); return;
      }
      // WiFi 页上滑返回
      if (page==Page::WIFI && dy<-60 && abs(dy)>abs(dx)) {
        ignoreUntilRelease=true;
        logf("swipe up dy=%d -> home\n", dy);
        gotoHome(); return;
      }
    }
  } else {
    // 连续多帧无触摸才算真松手，避免丢帧被误判成松手
    if (touched && ++falseFrames>=RELEASE_FRAMES) {
      touched=false;
      int dx=tX1-tX0, dy=tY1-tY0;
      if (!ignoreUntilRelease && now-lastTapMs>=TAP_GAP_MS
          && abs(dx)<24 && abs(dy)<24) {
        lastTapMs=now;
        handleTap(tX1,tY1);
      }
      ignoreUntilRelease=false;  // 松手后重新接受触摸
    }
  }
}

// 串口调试命令：装壳后不方便触摸时，用串口也能切页 / 触发扫描
// 两个口都读：Serial=USB-CDC，Serial0=UART0(CH343，常见 COM 口)
void handleCmd(char c) {
  if (c=='\r'||c=='\n'||c==' ') return;
  if (c=='h'||c=='H') { gotoHome(); logf("page: home\n"); }
  else if (c=='w'||c=='W') { gotoWifi(); logf("page: wifi\n"); }
  else if (c=='s'||c=='S') { scanDevices(); sampleAll(); buildCards();
                             if (page==Page::HOME) drawHome(); logf("rescan done\n"); }
  else if (c=='n'||c=='N') { // 等同点"扫描网络"
    if (wifiState==WifiState::CONNECTING) return;
    wifiState=WifiState::SCANNING; if (page==Page::WIFI) drawWifi();
    WiFi.mode(WIFI_STA); scanCount=WiFi.scanNetworks(); scanPage=0;
    wifiState=WifiState::IDLE;
    logf("wifi scan: %d networks\n", scanCount);
    for (int i=0;i<scanCount && i<12;++i)
      logf("  [%d] %s  %ddBm  %s\n", i, WiFi.SSID(i).c_str(), WiFi.RSSI(i),
           WiFi.encryptionType(i)==WIFI_AUTH_OPEN?"open":"secured");
    if (page==Page::WIFI) drawWifi();
  }
  else if (c=='?') logf("cmds: h=home w=wifi s=rescan n=wifi-scan f=weather t=touch r=sht-raw k=keyboard-test\n");
  else if (c=='f'||c=='F') { fetchWeather(); if (page==Page::HOME) drawHome(); }
  else if (c=='t'||c=='T') {
    uint16_t tx=0,ty=0;
    bool td=lcd.getTouch(&tx,&ty);
    logf("touch: raw_down=%d x=%u y=%u state=%d touched=%d\n",
         td?1:0, tx, ty, (int)page, touched?1:0);
    logf("clock: %s  %s  wx=%d\n", clockStr, dateStr, wx.ok?1:0);
    logShtRaw();
    if (dev.tmp117)
      logf("TMP117: ok=%d T=%.2fC\n", dev.tmpOk?1:0, dev.tmpT);
    if (dev.aht20)
      logf("AHT20: ok=%d T=%.2fC H=%.1f%%RH\n", dev.ahtOk?1:0, dev.ahtT, dev.ahtH);
    if (dev.bmp280)
      logf("BMP280: ok=%d P=%.0fhPa T=%.1fC\n",
           dev.bmp280Ok?1:0, dev.bmp280P, dev.bmp280T);
  }
  else if (c=='r'||c=='R') {
    shtRawLog=!shtRawLog;
    logf("SHT41 raw log: %s (10s)\n", shtRawLog?"ON":"OFF");
    logShtRaw();
  }
  else if (c=='k'||c=='K') {
    // 调试：不扫描网络直接打开键盘页，并核对所有按键的实际包围盒是否都在屏内
    if (inputSsid.length()==0) inputSsid="Test_SSID";
    page=Page::KEYBOARD; kbUpper=false; kbNumeric=false; kbShowPass=false;
    drawKeyboard();
    int x0=32767, x1=-32768;
    for (int i=0;i<btnCount;++i) {
      if (btns[i].x<x0) x0=btns[i].x;
      int xr=btns[i].x+btns[i].w;
      if (xr>x1) x1=xr;
    }
    logf("keyboard: %d keys, x=%d..%d, screen W=%d -> %s\n",
         btnCount, x0, x1, lcd.width(),
         (x0>=0 && x1<=lcd.width())?"OK (in bounds)":"OUT OF BOUNDS");
  }
}
// 串口行命令：loc:纬度,经度  设置天气坐标（存 Preferences）
void handleLine(const String &line) {
  if (line.startsWith("loc:")) {
    int comma=line.indexOf(',',4);
    if (comma<0) { logf("usage: loc:lat,lon  e.g. loc:31.23,121.47\n"); return; }
    float la=line.substring(4,comma).toFloat();
    float lo=line.substring(comma+1).toFloat();
    if (la<-90||la>90||lo<-180||lo>180) { logf("loc: invalid range\n"); return; }
    wxLat=la; wxLon=lo;
    prefs.putFloat("wlat",wxLat); prefs.putFloat("wlon",wxLon);
    wx.ok=false; wx.lastMs=0;
    logf("loc set: %.3f,%.3f\n", wxLat, wxLon);
    if (WiFi.status()==WL_CONNECTED) fetchWeather();
    if (page==Page::HOME) drawHome();
  }
}
// 按行分发：loc:开头走行命令，其余逐字符走单键命令
void dispatchLine(const String &line) {
  if (line.startsWith("loc:")) { handleLine(line); return; }
  for (unsigned int i=0;i<line.length();++i) handleCmd(line.charAt(i));
}
void pollStream(Stream &s, String &buf) {
  while (s.available()>0) {
    char c=(char)s.read();
    if (c=='\n'||c=='\r') {
      if (buf.length()) { dispatchLine(buf); buf=""; }
      continue;
    }
    // 只在疑似 "loc:..." 时缓存成行；其它字符立即按单键命令处理
    String cand = buf + c;
    bool maybeLoc = (String("loc:").startsWith(cand.c_str())) ||
                    (buf.length()>0 && cand.startsWith("loc:"));
    if (maybeLoc && cand.length()<48) {
      buf = cand;
    } else {
      if (buf.length()) {
        for (unsigned int i=0;i<buf.length();++i) handleCmd(buf.charAt(i));
        buf="";
      }
      handleCmd(c);
    }
  }
}
void pollCommands() {
  static String lineS, line0;
  pollStream(Serial,  lineS);
  pollStream(Serial0, line0);
}

void pollWifi() {
  static uint32_t lastTick=0;
  if (millis()-lastTick<300) return;
  lastTick=millis();

  if (wifiState==WifiState::CONNECTING) {
    if (WiFi.status()==WL_CONNECTED) {
      wifiState=WifiState::CONNECTED;
      saveCredentials(inputSsid,inputPass);
      configTime(8*3600,0,"ntp.aliyun.com","pool.ntp.org");
      logf("wifi: connected %s ip=%s\n", inputSsid.c_str(), WiFi.localIP().toString().c_str());
      if (page==Page::WIFI) drawWifi();
    } else if (millis()-connectStartMs>15000) {
      wifiState=WifiState::FAILED;
      WiFi.disconnect();
      logf("wifi: connect failed\n");
      if (page==Page::WIFI) drawWifi();
    }
  }
  // NTP 时间 + 日期（含秒）
  if (wifiState==WifiState::CONNECTED) {
    struct tm t;
    if (getLocalTime(&t) && t.tm_year>=120) {
      snprintf(clockStr,sizeof(clockStr),"%02d:%02d:%02d",t.tm_hour,t.tm_min,t.tm_sec);
      static const char* wd[7]={"日","一","二","三","四","五","六"};
      snprintf(dateStr,sizeof(dateStr),"%d年%d月%d日 周%s",
               t.tm_year+1900,t.tm_mon+1,t.tm_mday,wd[t.tm_wday]);
    }
    // 天气刷新：成功每 5 分钟；失败也要等 60 秒再试。
    // 关键：不能每次都取 —— HTTP 是阻塞的，取失败时高频重试会把 loop 拖死，
    // 导致触摸（下拉/按键）无响应。
    uint32_t need = wx.ok ? 300000UL : 60000UL;
    if (millis()-wx.lastMs>need) {
      wx.lastMs=millis();  // 先打时间戳，无论成败都节流
      fetchWeather();
      if (page==Page::HOME) drawHome();
    }
  }
}

}  // namespace

// ---------------------------------------------------------------- Arduino
void setup() {
  Serial.begin(115200);
  Serial0.begin(115200);
  delay(300);
  logf("\n==== display-3.5in 米家风格控制面板 ====\n");

  prefs.begin("mijia", false);
  if (prefs.isKey("ssid")) savedSsid=prefs.getString("ssid","");
  if (prefs.isKey("pass")) savedPass=prefs.getString("pass","");
  if (prefs.isKey("wlat")) wxLat=prefs.getFloat("wlat",wxLat);
  if (prefs.isKey("wlon")) wxLon=prefs.getFloat("wlon",wxLon);
  if (savedSsid.length()) startConnect(savedSsid,savedPass);

  pinMode(board_pins::LCD_RD, OUTPUT);
  digitalWrite(board_pins::LCD_RD, HIGH);
  pinMode(board_pins::LCD_BL, OUTPUT);
  digitalWrite(board_pins::LCD_BL, LOW);
  lcd.init();
  lcd.setRotation(1);
  digitalWrite(board_pins::LCD_BL, HIGH);
  logf("LCD %dx%d | GT1151Q %s\n", lcd.width(), lcd.height(), gtDiag().ok?"ready":"NOT FOUND");

  auto r=lgfx::i2c::init(I2C_PORT, board_pins::I2C_SDA, board_pins::I2C_SCL);
  logf("i2c init: %s\n", r.has_value()?"ok":"FAILED");

  delay(300);  // AHT20/TMP117 上电稳定
  scanDevices();
  sampleAll();
  buildCards();
  drawHome();
  logf("cards: %d | ready\n", cardCount);
}

void loop() {
  // 轮询 WiFi/NTP 先跑，确保下面重画时钟时拿到的是最新时间
  pollWifi();

  uint32_t now=millis();
  // 传感器每 1 分钟采样一次；采样后整屏重绘（同时刷新日期/天气区）
  static uint32_t lastSample=0;
  if (now-lastSample>=60000UL) {
    lastSample=now;
    sampleAll();
    buildCards();
    if (page==Page::HOME) drawHome();
    else if (page==Page::DETAIL) drawDetail();
  }
  // 秒数仍需每秒更新，只重画时钟区域，不整屏重绘、不重新采样
  static uint32_t lastClock=0;
  if (now-lastClock>=1000UL) {
    lastClock=now;
    if (page==Page::HOME) drawClockOnly();
  }

  // r 命令打开后每 10s 打一条 raw，用来判断"温度真的在升"还是"湿度元件漂移"
  static uint32_t lastRawLog=0;
  if (shtRawLog && now-lastRawLog>=10000UL) {
    lastRawLog=now;
    logShtRaw();
  }

  pollTouch();
  pollCommands();
  delay(3);
}
