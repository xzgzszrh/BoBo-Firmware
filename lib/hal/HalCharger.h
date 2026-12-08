#pragma once

#include <cstdint>

// CX25601N charger (I2C 0x6B, Metalio E-Ink 4 and 4 Plus; VREG 4400 mV on the Plus), ported from the vendor's
// main/boards/common/cx25601n.cc and InitializeCx25601n(): begin() applies its
// init (VREG 4350 mV, ITERM 60 mA, ICHG 1000 mA, D+/D- detection and the I2C
// watchdog off) and logs the registers read back. service() runs the parts of
// its charger_vreg_task that matter: termination only once the cell reaches
// VREG, and another round for a charge that ended below it. Main loop only.
// Every call is a no-op on boards without the chip.
namespace charger {

struct Status {
  uint16_t vregMv = 0;
  uint16_t ichgMa = 0;
  uint16_t iindpmMa = 0;
  uint16_t itermMa = 0;
  uint8_t chgStat = 0;  // REG 0x1E [4:3]: 0 not charging / done, 1 pre/CC, 2 CV, 3 top-off
  uint8_t vbusStat = 0; // REG 0x1E [2:0]: 0 no input, 1 SDP, 2 CDP, 3 DCP, 4-6 other adapters, 7 OTG
  uint8_t ctrl3 = 0;    // REG 0x18 (EN_OTG bit 6)
  uint8_t ctrl0 = 0;    // REG 0x14 (EN_TERM bit 2)
  uint8_t ctrl1 = 0;    // REG 0x16 (EN_HIZ bit 4, EN_CHG bit 5, WDT [1:0])
};

bool begin();
// With every battery sample (about 1 s): the cell voltage and the gauge's
// Current() in mA, positive into the cell.
void service(uint16_t mv, int16_t ma);
bool read(Status& out);
// OTG boost (~5.04 V, 1 A limit on VBUS) for the optional USB camera: charging
// stops while it is on and resumes when it goes off. begin() turns it off (the
// chip keeps it on across a restart).
bool setOtg(bool on);
// The registers as begin() found them, before the init (PWR:STAT).
const Status& atBoot();
const char* statName(uint8_t chgStat);

}  // namespace charger
