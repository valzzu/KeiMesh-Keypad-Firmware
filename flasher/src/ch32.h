// CH32V003 flash programming through the QingKe V2 debug module over SWIO.
#pragma once

#include <stdint.h>

#define CH32_FLASH_BASE 0x08000000UL
#define CH32_FLASH_SIZE 16384UL
#define CH32_PAGE_SIZE 64UL

enum Ch32Result {
    CH32_OK = 0,
    CH32_NO_RESPONSE,  // nothing answered on SWIO
    CH32_NOT_HALTED,   // halt request ignored
    CH32_WRONG_CHIP,   // something other than a CH32V003
    CH32_PROTECTED,    // read or write protection is set
    CH32_UNLOCK_FAILED,
    CH32_DEBUG_ERROR,  // abstract command error or timeout
    CH32_FLASH_ERROR,  // flash busy timeout or write-protect error
    CH32_VERIFY_FAILED,
};

const char *ch32ResultName(Ch32Result r);

// Sets up SWIO and checks the debug module answers. Call after the target is powered.
// Reports the read sample window (ns) that worked; the middle of it is used from then on.
Ch32Result ch32Attach(uint32_t swioPin, int *windowLo, int *windowHi);

// Resets the target and holds it halted at the reset vector, then checks it is a CH32V003.
Ch32Result ch32HaltAndReset(uint32_t *chipId);

// Erases and programs one 64-byte page. addr must be page aligned.
Ch32Result ch32WritePage(uint32_t addr, const uint8_t *data);

Ch32Result ch32ReadWord(uint32_t addr, uint32_t *value);
// Writes a peripheral or RAM word of the halted target (not flash).
Ch32Result ch32WriteWord(uint32_t addr, uint32_t value);

// Resets the target and lets it run.
void ch32Run();

// Halts the running core where it is, without a reset. Reports DMSTATUS from before the halt.
Ch32Result ch32Halt(uint32_t *statusBefore);

// Lets a halted core carry on. Only safe if nothing but ch32ReadCpuReg ran while it was halted:
// ch32ReadWord borrows s0, s1 and a0-a3.
void ch32Resume();

// Reads a CPU register of the halted core: a CSR number (0x7b1 = dpc), or 0x1000 + n for xn.
Ch32Result ch32ReadCpuReg(uint16_t regno, uint32_t *value);
Ch32Result ch32WriteCpuReg(uint16_t regno, uint32_t value);

// Saves and puts back the registers ch32ReadWord borrows, so a halted core can be inspected and
// then resumed.
Ch32Result ch32SaveRegs();
Ch32Result ch32RestoreRegs();
