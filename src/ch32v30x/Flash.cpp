// SPDX-License-Identifier: GPL-3.0-or-later

#include "ch32v30x/Flash.h"

#include <peripherals/Flash.h>
#include <system_ch32v30x.h>
#include <wch_device.h>

#include "boot/OptionByteValues.h"
#include "ch32v30x/Memory.h"

namespace ch32 {

namespace {

constexpr uint32_t key1 = 0x4567'0123;
constexpr uint32_t key2 = 0xCDEF'89AB;

// CH32FV2x_V3xRM 32.1, note 2: the flash access clock (HCLK / 2) must not
// be above 60 MHz for an option byte read or write. Above 120 MHz, HCLK
// runs at SYSCLK / 2 for the lifetime of the object, as in the Flash
// functions of ch32v00x-system.
class SlowClock {
   public:
   SlowClock()
      : saved_(RCC->CFGR0) {
      if(SystemCoreClock > 120'000'000u) {
         RCC->CFGR0 = (saved_ & ~RCC_HPRE) | RCC_HPRE_DIV2;
      }
   }
   ~SlowClock() {
      RCC->CFGR0 = saved_;
   }
   SlowClock(const SlowClock &) = delete;
   SlowClock &operator=(const SlowClock &) = delete;

   private:
   uint32_t saved_;
};

volatile uint16_t *optionBytes() {
   return reinterpret_cast<volatile uint16_t *>(OB_BASE);
}

// Waits for the end of the operation. Returns false when it set
// WRPRTERR. Clears the status flags.
bool finished() {
   while(FLASH->STATR & FLASH_STATR_BSY) {
   }
   const uint32_t status = FLASH->STATR;
   FLASH->STATR = FLASH_STATR_EOP | FLASH_STATR_WRPRTERR;
   return (status & FLASH_STATR_WRPRTERR) == 0;
}

// Needs the SlowClock.
bool readoutProtectedNow() {
   return (FLASH->OBR & FLASH_OBR_RDPRT) != 0 || optionBytes()[optionbytes::rdpIndex] != optionbytes::stored(optionbytes::rdpNone);
}

bool inApplicationArea(uint32_t address, uint32_t size) {
   return size > 0 && address >= layout::applicationStart && address < memory::applicationEnd &&
          size <= memory::applicationEnd - address;
}

} // namespace

bool Flash::erasePage(uint32_t address) {
   if(address % memory::pageSize != 0 || !inApplicationArea(address, memory::pageSize)) {
      return false;
   }
   const ::Flash::writable_section unlocked;
   ::Flash::erase_sector(reinterpret_cast<void *>(address));
   const auto *word = reinterpret_cast<const volatile uint32_t *>(address);
   for(uint32_t i = 0; i < memory::pageSize / 4; ++i) {
      // An erased word of the CH32V307 reads 0xE339E339 through the bus
      // (the flash scrambling of the reads), not 0xFFFFFFFF.
      if(word[i] != 0xE339'E339u && word[i] != 0xFFFF'FFFFu) {
         return false;
      }
   }
   return true;
}

bool Flash::write(uint32_t address, std::span<const uint8_t> data) {
   const auto size = static_cast<uint32_t>(data.size());
   if(address % 16 != 0 || size % 4 != 0 || !inApplicationArea(address, size)) {
      return false;
   }
   {
      const ::Flash::writable_section unlocked;
      // write_buffer() does not change the data; its interface has no const.
      ::Flash::write_buffer(reinterpret_cast<void *>(address), { const_cast<uint8_t *>(data.data()), data.size() });
   }
   const auto *target = reinterpret_cast<const volatile uint8_t *>(address);
   for(uint32_t i = 0; i < size; ++i) {
      if(target[i] != data[i]) {
         return false;
      }
   }
   return true;
}

uint32_t Flash::writeProtectedGroups() const {
   // A clear FLASH_WPR bit is a protected sector.
   return ~FLASH->WPR;
}

bool Flash::readoutProtected() const {
   const SlowClock slow;
   return readoutProtectedNow();
}

bool Flash::setWriteProtectedGroups(uint32_t groups) {
   const SlowClock slow;
   // An RDPR write on a read-protected chip erases the flash, also the
   // bootloader (CH32FV2x_V3xRM 32.6.2).
   if(readoutProtectedNow()) {
      return false;
   }
   volatile uint16_t *const bytes = optionBytes();
   // USER and the data bytes from the option bytes, which also hold a
   // change since the last reset. FLASH_OBR bits 9..2 hold the USER byte
   // of the last reset: the fallback for a USER half-word that is not
   // valid. USER selects the split of the flash and the RAM, so it must
   // not change. USER bits 4:3 are reserved, 11b (RM table 32-4), but
   // FLASH_OBR does not give them (bits 6:5 reserved).
   const auto values =
   optionbytes::program(optionbytes::valueOr(bytes[optionbytes::userIndex], static_cast<uint8_t>((FLASH->OBR >> 2) | 0x18)),
                        optionbytes::valueOr(bytes[optionbytes::data0Index], 0xFF),
                        optionbytes::valueOr(bytes[optionbytes::data1Index], 0xFF), groups);

   while(FLASH->STATR & FLASH_STATR_BSY) {
   }
   if(FLASH->CTLR & FLASH_CTLR_LOCK) {
      FLASH->KEYR = key1;
      FLASH->KEYR = key2;
   }
   FLASH->OBKEYR = key1;
   FLASH->OBKEYR = key2;
   if((FLASH->CTLR & FLASH_CTLR_OPTWRE) == 0) {
      FLASH->CTLR = FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK;
      return false;
   }
   FLASH->STATR = FLASH_STATR_EOP | FLASH_STATR_WRPRTERR;
   // OPTWRE stays set in each write: a 0 clears it.
   FLASH->CTLR = FLASH_CTLR_OPTWRE | FLASH_CTLR_OPTER;
   FLASH->CTLR = FLASH_CTLR_OPTWRE | FLASH_CTLR_OPTER | FLASH_CTLR_STRT;
   bool ok = finished();
   // Program also after an error: RDPR comes first, and an erased RDPR is
   // read protection. Each byte is programmed, also 0xFF: an erased
   // half-word does not hold a valid value on the CH32V307. The write has
   // the complement too: the OpenOCD ch32v driver found that a write of the
   // low byte alone does not program the half-word.
   FLASH->CTLR = FLASH_CTLR_OPTWRE | FLASH_CTLR_OPTPG;
   for(std::size_t i = 0; i < optionbytes::count; ++i) {
      bytes[i] = optionbytes::stored(values[i]);
      ok = finished() && ok;
   }
   FLASH->CTLR = FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK;
   for(std::size_t i = 0; i < optionbytes::count; ++i) {
      ok = ok && bytes[i] == optionbytes::stored(values[i]);
   }
   return ok;
}

void Flash::read(uint32_t address, std::span<uint8_t> data) {
   const auto *source = reinterpret_cast<const volatile uint8_t *>(address);
   for(uint8_t &byte : data) {
      byte = *source++;
   }
}

} // namespace ch32
