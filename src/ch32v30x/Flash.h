// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The flash driver of the bootloader on the CH32V307: erase of 4 KB sectors
// and fast programming of 256-byte pages (Flash of ch32v00x-system), with
// a verify.
//
// The driver checks each request again, also if the DFU protocol checked
// it: it erases and writes only in the application area. Other requests
// return false.
//
// The option byte update for the write protection (WRP) keeps RDPR, USER
// and the data bytes (CH32FV2x_V3xRM 32.6).

#include <cstdint>
#include <span>

#include "protocol/Hardware.h"

namespace ch32 {

class Flash : public protocol::FlashTarget, public protocol::MemoryReader, public protocol::OptionBytes {
   public:
   bool erasePage(uint32_t address) override;
   bool write(uint32_t address, std::span<const uint8_t> data) override;
   void read(uint32_t address, std::span<uint8_t> data) override;

   // Bit 31 stands for sectors 31 to 119 (WRPR3 bit 7).
   uint32_t writeProtectedGroups() const override;

   // Erases the option bytes and programs RDPR 0xA5 (no read protection),
   // the old USER and data bytes, and the WRP bytes. Then reads all option
   // bytes back. Returns false on an error, a read-back mismatch, or when
   // readoutProtected() is true.
   bool setWriteProtectedGroups(uint32_t groups) override;

   // True when the read protection is active, or when the option bytes
   // hold a read protection for the next reset. The update then does not
   // start: it would change the read protection.
   bool readoutProtected() const;
};

} // namespace ch32
