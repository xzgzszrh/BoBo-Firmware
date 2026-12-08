#include "HalCharger.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <Logging.h>

// Both Metalio boards: the same CX25601N at 0x6B on the board bus (Wire). On the
// Plus, Wire is the bus MetalioPlusBoard starts, and I2cBusLock is a no-op there.
#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
#include <I2cBusLock.h>
#include <Wire.h>

namespace charger {
namespace {
constexpr uint8_t kAddr = 0x6B;
// Register map: vendor cx25601n.cc (MediaTek cx2560x reference).
constexpr uint8_t REG_ICHG_LO = 0x02;     // ICHG[1:0] @ [7:6], 80 mA steps
constexpr uint8_t REG_ICHG_HI = 0x03;     // ICHG[5:2] @ [3:0]
constexpr uint8_t REG_VREG_LO = 0x04;     // VREG[4:0] @ [7:3], 10 mV steps
constexpr uint8_t REG_VREG_HI = 0x05;     // VREG[8:5] @ [3:0]
constexpr uint8_t REG_IINDPM_LO = 0x06;   // IINDPM[3:0] @ [7:4], 20 mA steps
constexpr uint8_t REG_IINDPM_HI = 0x07;   // IINDPM[7:4] @ [3:0]
constexpr uint8_t REG_IOTG_LO = 0x0A;     // IOTG[3:0] @ [7:4], 20 mA steps
constexpr uint8_t REG_IOTG_HI = 0x0B;     // IOTG[7:4] @ [3:0]
constexpr uint8_t REG_VOTG_LO = 0x0C;     // VOTG[1:0] @ [7:6], 80 mV steps
constexpr uint8_t REG_VOTG_HI = 0x0D;     // VOTG[6:2] @ [4:0]
constexpr uint8_t REG_IPRECHG_LO = 0x10;  // IPRECHG[3:0] @ [7:4], 20 mA steps
constexpr uint8_t REG_IPRECHG_HI = 0x11;
constexpr uint8_t REG_ITERM_LO = 0x12;  // ITERM[4:0] @ [7:3], 10 mA steps
constexpr uint8_t REG_ITERM_HI = 0x13;
constexpr uint8_t REG_CTRL0 = 0x14;  // EN_TERM bit 2
constexpr uint8_t REG_TMR = 0x15;    // EN_AUTO_INDET (D+/D- detection) bit 6
constexpr uint8_t REG_CTRL1 = 0x16;  // EN_HIZ bit 4, EN_CHG bit 5, WDT [1:0]
constexpr uint8_t REG_CTRL3 = 0x18;  // BATFET_DLY bit 2, EN_OTG bit 6
constexpr uint8_t REG_STATUS1 = 0x1E;  // CHG_STAT [4:3]
constexpr uint8_t REG_PART = 0x38;
constexpr uint8_t REG_UNLOCK = 0x70;

#if FREEINK_DEVICE_METALIO_EINK4PLUS
// The Plus vendor's hw_init_defaults() (v2.0.77 cx25601n.cc): VREG 4400 mV for its
// 424860-2000 cell; the display's full is 4300 (HalPowerManager). ICHG: its
// MetalioPower_Init() default (Settings "charger"/"current_ma" = 1000).
constexpr uint16_t kVregMv = 4400;
#else
constexpr uint16_t kVregMv = 4350;  // vendor default; the display's full is 4280 (HalPowerManager)
#endif
constexpr uint16_t kIchgMa = 1000;  // vendor board default (its Settings "charge"/"ichg_ma")
constexpr unsigned long kServiceMs = 10000;  // vendor task period (2 s below VREG there)
constexpr unsigned long kKickGapMs = 60000;

bool g_present = false;
// The boost feeds VBUS (the camera): no charge steering meanwhile, it would end it.
bool g_otg = false;
Status g_atBoot;
int8_t g_enTerm = -1;  // last EN_TERM written, -1 unknown
bool g_kickPending = false;
unsigned long g_lastServiceAt = 0;
unsigned long g_lastKickAt = 0;

bool readReg(const uint8_t reg, uint8_t& val) {
  const freeink::I2cBusLock busLock;  // the expander/touch/gauge bus (freeink-sdk c30fc13)
  Wire.beginTransmission(kAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(kAddr, static_cast<uint8_t>(1), static_cast<uint8_t>(true)) != 1) return false;
  val = Wire.read();
  return true;
}

bool writeReg(const uint8_t reg, const uint8_t val) {
  const freeink::I2cBusLock busLock;
  Wire.beginTransmission(kAddr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool updateBits(const uint8_t reg, const uint8_t mask, const uint8_t shift, const uint8_t field) {
  uint8_t cur = 0;
  if (!readReg(reg, cur)) return false;
  const auto m = static_cast<uint8_t>(mask << shift);
  return writeReg(reg, static_cast<uint8_t>((cur & ~m) | ((field << shift) & m)));
}

// Opens the vendor's private registers (0x70 sequence), or closes them.
void unlockPrivate(const bool on) {
  if (!on) {
    writeReg(REG_UNLOCK, 0x00);
    return;
  }
  for (int i = 0; i < 10; ++i) {
    writeReg(REG_UNLOCK, 0x00);
    writeReg(REG_UNLOCK, 0x50);
    writeReg(REG_UNLOCK, 0x57);
    writeReg(REG_UNLOCK, 0x44);
    uint8_t v = 0;
    if (readReg(REG_UNLOCK, v) && v == 0x03) return;
  }
  LOG_ERR("CHG", "private register unlock failed");
}

bool setVreg(const uint16_t mv) {
  const uint16_t code = mv / 10;
  return updateBits(REG_VREG_LO, 0x1F, 3, code & 0x1F) && updateBits(REG_VREG_HI, 0x0F, 0, (code >> 5) & 0x0F);
}

// ICHG and the input limit IINDPM together, as the vendor's cx25601n_set_ichg_ma().
bool setIchg(const uint16_t ma) {
  const uint8_t code = static_cast<uint8_t>(constrain(ma / 80, 1, 38));
  const uint8_t inCode = static_cast<uint8_t>(constrain(code * 80 / 20, 5, 150));
  return updateBits(REG_ICHG_LO, 0x03, 6, code & 0x03) && updateBits(REG_ICHG_HI, 0x0F, 0, (code >> 2) & 0x0F) &&
         updateBits(REG_IINDPM_LO, 0x0F, 4, inCode & 0x0F) && updateBits(REG_IINDPM_HI, 0x0F, 0, (inCode >> 4) & 0x0F);
}

// Vendor hw_init_defaults() with the board's ICHG, then EN_CHG.
bool applyDefaults() {
  bool ok = updateBits(REG_TMR, 0x01, 6, 0)          // D+/D- detection off: no 500 mA SDP input limit
            && updateBits(REG_CTRL1, 0x01, 4, 0)     // not HIZ
            && updateBits(REG_CTRL1, 0x03, 0, 0)     // I2C watchdog off: these settings stay
            && updateBits(REG_IPRECHG_LO, 0x0F, 4, 0x0C) && updateBits(REG_IPRECHG_HI, 0x01, 0, 0)  // 240 mA
            && updateBits(REG_ITERM_LO, 0x1F, 3, 0x06) && updateBits(REG_ITERM_HI, 0x01, 0, 0)      // 60 mA
            && setVreg(kVregMv) && setIchg(kIchgMa);
  // Vendor private init sequence (from its MTK reference driver).
  unlockPrivate(true);
  writeReg(0x86, 0x06);
  writeReg(0x3A, 0x10);
  writeReg(0x46, 0x20);
  unlockPrivate(false);
  updateBits(REG_CTRL0, 0x01, 0, 1);
  updateBits(REG_CTRL3, 0x01, 2, 0);  // BATFET_DLY 0
  updateBits(REG_CTRL3, 0x01, 6, 0);  // OTG boost off: the chip keeps it on across a restart
  updateBits(0x1A, 0x01, 7, 1);
  updateBits(0x23, 0x07, 2, 0x07);
  updateBits(0x24, 0x01, 3, 1);
  ok = ok && updateBits(REG_CTRL1, 0x01, 5, 1);  // EN_CHG
  g_enTerm = -1;
  return ok;
}

void logStatus(const char* what) {
  Status s;
  if (!read(s)) {
    LOG_ERR("CHG", "%s: register read failed", what);
    return;
  }
  LOG_INF("CHG", "%s: VREG=%umV ICHG=%umA IINDPM=%umA ITERM=%umA stat=%u(%s) ctrl0=0x%02X ctrl1=0x%02X", what,
          s.vregMv, s.ichgMa, s.iindpmMa, s.itermMa, s.chgStat, statName(s.chgStat), s.ctrl0, s.ctrl1);
}
}  // namespace

bool begin() {
  uint8_t part = 0;
  if (!readReg(REG_PART, part)) {
    LOG_INF("CHG", "CX25601N not found at 0x%02X", kAddr);
    return false;
  }
  LOG_INF("CHG", "CX25601N part=0x%02X", part);
  read(g_atBoot);
  logStatus("found");
  g_present = true;
  const bool ok = applyDefaults();
  if (!ok) LOG_ERR("CHG", "init incomplete");
  logStatus("applied");
  return ok;
}

void service(const uint16_t mv, const int16_t ma) {
  if (!g_present || g_otg) return;
  const unsigned long now = millis();
  if (g_kickPending) {
    // Second half of the vendor's kick_recharge(): EN_CHG back on.
    g_kickPending = false;
    updateBits(REG_CTRL1, 0x01, 4, 0);
    updateBits(REG_CTRL1, 0x01, 5, 1);
    LOG_INF("CHG", "recharge kick: %umV < VREG %umV", mv, kVregMv);
    return;
  }
  if (now - g_lastServiceAt < kServiceMs) return;
  g_lastServiceAt = now;
  // Current out of the cell means no input: nothing to steer (and no I2C).
  if (ma < -5) return;
  uint16_t vreg = 0;
  uint8_t lo = 0, hi = 0;
  if (readReg(REG_VREG_LO, lo) && readReg(REG_VREG_HI, hi)) vreg = ((lo >> 3) | ((hi & 0x0F) << 5)) * 10;
  if (vreg && vreg != kVregMv) {
    // The chip came back with its defaults (it lost power or reset): init again.
    LOG_INF("CHG", "VREG reads %umV: re-applying the init", vreg);
    applyDefaults();
  }
  // Termination (ITERM) only once the cell is at VREG: below it the system
  // load can hold the charge current under ITERM and end the charge early.
  const bool below = mv >= 2500 && mv < kVregMv;
  const int8_t wantTerm = below ? 0 : 1;
  if (g_enTerm != wantTerm && updateBits(REG_CTRL0, 0x01, 2, static_cast<uint8_t>(wantTerm))) g_enTerm = wantTerm;
  // A charge that ended below VREG (nothing flowing): toggle EN_CHG for another
  // round, at most once a minute.
  if (!below || ma > 5 || now - g_lastKickAt < kKickGapMs) return;
  uint8_t st = 0;
  if (!readReg(REG_STATUS1, st) || ((st >> 3) & 0x03) != 0) return;
  g_lastKickAt = now;
  updateBits(REG_CTRL1, 0x01, 5, 0);  // EN_CHG off
  updateBits(REG_CTRL1, 0x01, 4, 0);  // not HIZ
  g_kickPending = true;               // on again at the next sample (~1 s)
}

bool setOtg(const bool on) {
  if (!g_present) return false;
  g_otg = on;
  if (!on) return updateBits(REG_CTRL3, 0x01, 6, 0) && updateBits(REG_CTRL1, 0x01, 5, 1);  // boost off, charge on
  // The vendor's cx25601n_enable_otg(): charging off, out of HIZ, 5040 mV / 1000 mA, then EN_OTG.
  constexpr uint8_t kVotg = 5040 / 80;
  constexpr uint8_t kIotg = 1000 / 20;
  const bool ok = updateBits(REG_CTRL1, 0x01, 5, 0) && updateBits(REG_CTRL1, 0x01, 4, 0) &&
                  updateBits(REG_VOTG_LO, 0x03, 6, kVotg & 0x03) && updateBits(REG_VOTG_HI, 0x1F, 0, kVotg >> 2) &&
                  updateBits(REG_IOTG_LO, 0x0F, 4, kIotg & 0x0F) && updateBits(REG_IOTG_HI, 0x0F, 0, kIotg >> 4) &&
                  updateBits(REG_CTRL3, 0x01, 6, 1);
  if (ok) delay(30);  // the boost starts at least 30 ms after EN_OTG
  return ok;
}

bool read(Status& out) {
  uint8_t r[8] = {};
  static constexpr uint8_t kRegs[8] = {REG_ICHG_LO,   REG_ICHG_HI,  REG_VREG_LO,  REG_VREG_HI,
                                       REG_IINDPM_LO, REG_IINDPM_HI, REG_ITERM_LO, REG_ITERM_HI};
  for (int i = 0; i < 8; ++i)
    if (!readReg(kRegs[i], r[i])) return false;
  uint8_t st = 0;
  if (!readReg(REG_STATUS1, st) || !readReg(REG_CTRL0, out.ctrl0) || !readReg(REG_CTRL1, out.ctrl1) ||
      !readReg(REG_CTRL3, out.ctrl3))
    return false;
  out.vbusStat = st & 0x07;
  out.ichgMa = static_cast<uint16_t>(((r[0] >> 6) | ((r[1] & 0x0F) << 2)) * 80);
  out.vregMv = static_cast<uint16_t>(((r[2] >> 3) | ((r[3] & 0x0F) << 5)) * 10);
  out.iindpmMa = static_cast<uint16_t>(((r[4] >> 4) | ((r[5] & 0x0F) << 4)) * 20);
  out.itermMa = static_cast<uint16_t>(((r[6] >> 3) | ((r[7] & 0x01) << 5)) * 10);
  out.chgStat = (st >> 3) & 0x03;
  return true;
}

const Status& atBoot() { return g_atBoot; }

const char* statName(const uint8_t chgStat) {
  static constexpr const char* kNames[4] = {"not", "cc", "cv", "topoff"};
  return kNames[chgStat & 0x03];
}

}  // namespace charger

#else  // boards without the CX25601N

namespace charger {
bool begin() { return false; }
void service(uint16_t, int16_t) {}
bool read(Status&) { return false; }
bool setOtg(bool) { return false; }
const Status& atBoot() {
  static const Status none;
  return none;
}
const char* statName(uint8_t) { return "-"; }
}  // namespace charger

#endif
