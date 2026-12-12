// Debug-module sequences and program-buffer opcodes are ported from ch32fun's
// minichlink/funprog/funprog_rvswdio.h (Copyright Charles Lohr, MIT licence), CH32V003 path only.
#include "ch32.h"

#include <Arduino.h>

#include "swio.h"

#define DM_DATA0 0x04
#define DM_DATA1 0x05
#define DM_CONTROL 0x10
#define DM_STATUS 0x11
#define DM_HARTINFO 0x12
#define DM_ABSTRACTCS 0x16
#define DM_COMMAND 0x17
#define DM_ABSTRACTAUTO 0x18
#define DM_PROGBUF0 0x20
#define DM_CFGR 0x7D
#define DM_SHDWCFGR 0x7E
#define DM_CHIPID 0x7F

// 0x5aa5 key plus bit 10, which lets the target drive SWIO when answering reads
#define DM_CFG_OUTPUT_EN (0x5aa50000UL | (1UL << 10))

#define DMCONTROL_ACTIVE 0x00000001UL
#define DMCONTROL_NDMRESET 0x00000002UL
#define DMCONTROL_RESUMEREQ 0x40000000UL
#define DMCONTROL_HALTREQ 0x80000000UL
#define DMSTATUS_ALLHALTED (1UL << 9)

#define FLASH_KEYR 0x40022004UL
#define FLASH_OBKEYR 0x40022008UL
#define FLASH_STATR 0x4002200CUL
#define FLASH_CTLR 0x40022010UL
#define FLASH_ADDR 0x40022014UL
#define FLASH_OBR 0x4002201CUL
#define FLASH_WPR 0x40022020UL
#define FLASH_MODEKEYR 0x40022024UL
#define FLASH_KEY1 0x45670123UL
#define FLASH_KEY2 0xCDEF89ABUL

#define STATR_BSY 0x01UL
#define STATR_WRPRTERR 0x10UL
#define CTLR_LOCK 0x0080UL
#define CTLR_FLOCK 0x8000UL
#define CTLR_STRT 0x0040UL
#define CTLR_PAGE_PG 0x00010000UL // fast page program (FTPG)
#define CTLR_PAGE_ER 0x00020000UL // fast page erase (FTER)
#define CTLR_BUF_LOAD 0x00040000UL
#define CTLR_BUF_RST 0x00080000UL
#define OBR_RDPRT 0x02UL

#define SAMPLE_SWEEP_MIN_NS 300
#define SAMPLE_SWEEP_MAX_NS 1200
#define SAMPLE_SWEEP_STEP_NS 50

// Which program the debug module's program buffer currently holds
enum ProgState { PROG_NONE, PROG_READ, PROG_WRITE };

static ProgState progState;
static bool progRegsLoaded;
static bool lastWriteFlash;
static bool autoIncrement;
static uint32_t currentAddr;
static bool flashUnlocked;

const char *ch32ResultName(Ch32Result r)
{
    switch (r) {
    case CH32_OK:
        return "ok";
    case CH32_NO_RESPONSE:
        return "no response on SWIO";
    case CH32_NOT_HALTED:
        return "core did not halt";
    case CH32_WRONG_CHIP:
        return "not a CH32V003";
    case CH32_PROTECTED:
        return "flash is read/write protected";
    case CH32_UNLOCK_FAILED:
        return "flash unlock failed";
    case CH32_DEBUG_ERROR:
        return "debug command failed";
    case CH32_FLASH_ERROR:
        return "flash operation failed";
    case CH32_VERIFY_FAILED:
        return "verify mismatch";
    }
    return "?";
}

static void resetState()
{
    progState = PROG_NONE;
    progRegsLoaded = false;
    lastWriteFlash = false;
    autoIncrement = false;
    currentAddr = 0;
    flashUnlocked = false;
}

static Ch32Result waitForDoneOp()
{
    uint32_t cs = 0;
    for (int timeout = 1000;; timeout--) {
        if (!swioRead(DM_ABSTRACTCS, &cs))
            return CH32_NO_RESPONSE;
        if (!(cs & (1UL << 12))) // busy
            break;
        if (timeout == 0)
            return CH32_DEBUG_ERROR;
    }
    if ((cs >> 8) & 7) { // cmderr
        swioWrite(DM_ABSTRACTCS, 0x00000700);
        return CH32_DEBUG_ERROR;
    }
    return CH32_OK;
}

// x10/x11 = addresses of DATA0/DATA1, x12 = FLASH_STATR, x13 = PAGE_PG | BUF_LOAD
static Ch32Result loadProgRegs()
{
    swioWrite(DM_ABSTRACTAUTO, 0);
    uint32_t hartinfo = 0;
    if (!swioRead(DM_HARTINFO, &hartinfo))
        return CH32_NO_RESPONSE;
    uint32_t data0 = 0xe0000000UL | (hartinfo & 0x7ff);
    swioWrite(DM_DATA0, data0);
    swioWrite(DM_COMMAND, 0x0023100a);
    swioWrite(DM_DATA0, data0 + 4);
    swioWrite(DM_COMMAND, 0x0023100b);
    swioWrite(DM_DATA0, FLASH_STATR);
    swioWrite(DM_COMMAND, 0x0023100c);
    swioWrite(DM_DATA0, CTLR_PAGE_PG | CTLR_BUF_LOAD);
    swioWrite(DM_COMMAND, 0x0023100d);
    progRegsLoaded = true;
    return CH32_OK;
}

Ch32Result ch32ReadWord(uint32_t addr, uint32_t *value)
{
    // Polling flash registers must not auto-increment
    bool inc = !(addr == FLASH_CTLR || addr == FLASH_STATR);

    if (progState != PROG_READ || addr != currentAddr || inc != autoIncrement) {
        if (progState != PROG_READ || inc != autoIncrement) {
            if (!progRegsLoaded) {
                Ch32Result r = loadProgRegs();
                if (r != CH32_OK)
                    return r;
            }
            swioWrite(DM_ABSTRACTAUTO, 0);
            swioWrite(DM_PROGBUF0 + 0, 0x40044180); // c.lw x8,0(x11); c.lw x9,0(x8)
            // c.addi x8,4 (or c.nop); c.sw x9,0(x10)
            swioWrite(DM_PROGBUF0 + 1, inc ? 0xc1040411 : 0xc1040001);
            swioWrite(DM_PROGBUF0 + 2, 0x9002c180); // c.sw x8,0(x11); c.ebreak
            swioWrite(DM_ABSTRACTAUTO, 1);          // reading DATA0 re-runs the program
            autoIncrement = inc;
        }
        swioWrite(DM_DATA1, addr);
        swioWrite(DM_COMMAND, 0x00240000); // execute program buffer
        progState = PROG_READ;
        currentAddr = addr;
    }
    if (autoIncrement)
        currentAddr += 4;

    Ch32Result r = waitForDoneOp();
    if (r != CH32_OK)
        return r;
    return swioRead(DM_DATA0, value) ? CH32_OK : CH32_NO_RESPONSE;
}

static Ch32Result writeWord(uint32_t addr, uint32_t value)
{
    bool isFlash = (addr & 0xff000000UL) == 0x08000000UL;

    if (progState != PROG_WRITE || isFlash != lastWriteFlash) {
        bool restarted = false;
        if (progState != PROG_WRITE) {
            swioWrite(DM_ABSTRACTAUTO, 0);
            restarted = true;
            if (!progRegsLoaded) {
                Ch32Result r = loadProgRegs();
                if (r != CH32_OK)
                    return r;
            }
            swioWrite(DM_PROGBUF0 + 0, 0x41844100); // c.lw x8,0(x10); c.lw x9,0(x11)
            swioWrite(DM_PROGBUF0 + 1, 0x0491c080); // c.sw x8,0(x9); c.addi x9,4
        }
        if (isFlash) {
            // Store, ack with BUF_LOAD into FLASH_CTLR, then spin on BSY before ebreak
            swioWrite(DM_PROGBUF0 + 2, 0x0001c184); // c.sw x9,0(x11); c.nop
            swioWrite(DM_PROGBUF0 + 3, 0x4200c254); // c.sw x13,4(x12); c.lw x8,0(x12)
            swioWrite(DM_PROGBUF0 + 4, 0xfc758805); // c.andi x8,1; c.bnez x8,-4
            swioWrite(DM_PROGBUF0 + 5, 0x90029002); // c.ebreak; c.ebreak
        } else {
            swioWrite(DM_PROGBUF0 + 2, 0x9002c184); // c.sw x9,0(x11); c.ebreak
        }
        swioWrite(DM_DATA1, addr);
        swioWrite(DM_DATA0, value);
        if (restarted) {
            swioWrite(DM_COMMAND, 0x00240000);
            swioWrite(DM_ABSTRACTAUTO, 1); // writing DATA0 re-runs the program
        }
        lastWriteFlash = isFlash;
        progState = PROG_WRITE;
        currentAddr = addr;
    } else {
        if (addr != currentAddr)
            swioWrite(DM_DATA1, addr);
        swioWrite(DM_DATA0, value);
    }
    currentAddr += 4;
    return isFlash ? waitForDoneOp() : CH32_OK;
}

static Ch32Result waitForFlash()
{
    uint32_t statr = 0;
    for (int timeout = 0; timeout < 2000; timeout++) {
        Ch32Result r = ch32ReadWord(FLASH_STATR, &statr);
        if (r != CH32_OK)
            return r;
        if (!(statr & STATR_BSY))
            break;
    }
    writeWord(FLASH_STATR, 0);
    if (statr & (STATR_WRPRTERR | STATR_BSY))
        return CH32_FLASH_ERROR;
    return CH32_OK;
}

static Ch32Result unlockFlash()
{
    uint32_t ctlr = 0;
    Ch32Result r = ch32ReadWord(FLASH_CTLR, &ctlr);
    if (r != CH32_OK)
        return r;
    if (ctlr & (CTLR_LOCK | CTLR_FLOCK)) {
        writeWord(FLASH_KEYR, FLASH_KEY1);
        writeWord(FLASH_KEYR, FLASH_KEY2);
        writeWord(FLASH_OBKEYR, FLASH_KEY1);
        writeWord(FLASH_OBKEYR, FLASH_KEY2);
        writeWord(FLASH_MODEKEYR, FLASH_KEY1);
        writeWord(FLASH_MODEKEYR, FLASH_KEY2);
        r = ch32ReadWord(FLASH_CTLR, &ctlr);
        if (r != CH32_OK)
            return r;
        if (ctlr & (CTLR_LOCK | CTLR_FLOCK))
            return CH32_UNLOCK_FAILED;
    }
    flashUnlocked = true;
    return CH32_OK;
}

Ch32Result ch32Attach(uint32_t swioPin, int *windowLo, int *windowHi)
{
    resetState();
    swioBegin(swioPin);
    for (int i = 0; i < 2; i++) {
        swioWrite(DM_SHDWCFGR, DM_CFG_OUTPUT_EN);
        swioWrite(DM_CFGR, DM_CFG_OUTPUT_EN);
    }
    swioWrite(DM_CONTROL, DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_ACTIVE);

    // Sweep the read sample point over the known CFGR value and settle in the middle of what works
    int first = -1, last = -1;
    for (int ns = SAMPLE_SWEEP_MIN_NS; ns <= SAMPLE_SWEEP_MAX_NS; ns += SAMPLE_SWEEP_STEP_NS) {
        swioSetSampleNs(ns);
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            uint32_t cfg = 0;
            ok = swioRead(DM_CFGR, &cfg) && (cfg & 0xffff0000UL) == 0x5aa50000UL && (cfg & (1UL << 10));
        }
        if (ok) {
            if (first < 0)
                first = ns;
            last = ns;
        } else if (first >= 0) {
            break;
        }
    }
    if (first < 0)
        return CH32_NO_RESPONSE;
    swioSetSampleNs((first + last) / 2);
    if (windowLo)
        *windowLo = first;
    if (windowHi)
        *windowHi = last;
    return CH32_OK;
}

Ch32Result ch32HaltAndReset(uint32_t *chipId)
{
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_NDMRESET | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    delay(10);
    resetState();

    uint32_t status = 0;
    if (!swioRead(DM_STATUS, &status))
        return CH32_NO_RESPONSE;
    if (!(status & DMSTATUS_ALLHALTED))
        return CH32_NOT_HALTED;

    swioWrite(DM_ABSTRACTCS, 0x08000700); // clear stale command errors

    uint32_t id = 0;
    if (!swioRead(DM_CHIPID, &id))
        return CH32_NO_RESPONSE;
    if (chipId)
        *chipId = id;
    if ((id & 0xfff00f00UL) != 0x00300500UL)
        return CH32_WRONG_CHIP;

    uint32_t obr = 0, wpr = 0;
    Ch32Result r = ch32ReadWord(FLASH_OBR, &obr);
    if (r == CH32_OK)
        r = ch32ReadWord(FLASH_WPR, &wpr);
    if (r != CH32_OK)
        return r;
    if ((obr & OBR_RDPRT) || wpr != 0xffffffffUL)
        return CH32_PROTECTED;
    return CH32_OK;
}

Ch32Result ch32WritePage(uint32_t addr, const uint8_t *data)
{
    Ch32Result r;
    if (!flashUnlocked && (r = unlockFlash()) != CH32_OK)
        return r;

    // Fast page erase (64 bytes)
    if ((r = waitForFlash()) != CH32_OK)
        return r;
    writeWord(FLASH_CTLR, CTLR_PAGE_ER);
    writeWord(FLASH_ADDR, addr);
    writeWord(FLASH_CTLR, CTLR_PAGE_ER | CTLR_STRT);
    if ((r = waitForFlash()) != CH32_OK)
        return r;
    writeWord(FLASH_CTLR, 0);

    // Fast page program: reset the page buffer, load 16 words, then start
    writeWord(FLASH_CTLR, CTLR_PAGE_PG);
    writeWord(FLASH_CTLR, CTLR_BUF_RST | CTLR_PAGE_PG);
    if ((r = waitForFlash()) != CH32_OK)
        return r;
    for (uint32_t i = 0; i < CH32_PAGE_SIZE; i += 4) {
        uint32_t w;
        memcpy(&w, data + i, 4);
        if ((r = writeWord(addr + i, w)) != CH32_OK)
            return r;
    }
    writeWord(FLASH_ADDR, addr);
    writeWord(FLASH_CTLR, CTLR_PAGE_PG | CTLR_STRT);
    return waitForFlash();
}

void ch32Run()
{
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_NDMRESET | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_RESUMEREQ | DMCONTROL_ACTIVE);
    delay(10);
    resetState();
}

Ch32Result ch32Halt(uint32_t *statusBefore)
{
    uint32_t status = 0;
    if (!swioRead(DM_STATUS, &status))
        return CH32_NO_RESPONSE;
    if (statusBefore)
        *statusBefore = status;
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    swioWrite(DM_CONTROL, DMCONTROL_HALTREQ | DMCONTROL_ACTIVE);
    for (int i = 0; i < 100 && !(status & DMSTATUS_ALLHALTED); i++)
        if (!swioRead(DM_STATUS, &status))
            return CH32_NO_RESPONSE;
    resetState();
    if (!(status & DMSTATUS_ALLHALTED))
        return CH32_NOT_HALTED;
    swioWrite(DM_ABSTRACTCS, 0x08000700); // clear stale command errors
    return CH32_OK;
}

void ch32Resume()
{
    swioWrite(DM_ABSTRACTAUTO, 0);
    swioWrite(DM_CONTROL, DMCONTROL_RESUMEREQ | DMCONTROL_ACTIVE);
    resetState();
}

Ch32Result ch32ReadCpuReg(uint16_t regno, uint32_t *value)
{
    swioWrite(DM_ABSTRACTAUTO, 0);
    progState = PROG_NONE; // the read program relies on autoexec, which is now off
    swioWrite(DM_COMMAND, 0x00220000UL | regno); // access register, 32 bit, transfer, read
    Ch32Result r = waitForDoneOp();
    if (r != CH32_OK)
        return r;
    return swioRead(DM_DATA0, value) ? CH32_OK : CH32_NO_RESPONSE;
}

Ch32Result ch32WriteCpuReg(uint16_t regno, uint32_t value)
{
    swioWrite(DM_ABSTRACTAUTO, 0);
    progState = PROG_NONE;
    swioWrite(DM_DATA0, value);
    swioWrite(DM_COMMAND, 0x00230000UL | regno); // access register, 32 bit, transfer, write
    return waitForDoneOp();
}

#define SAVED_FIRST 8 // s0, s1, a0..a3 (x8..x13)
#define SAVED_COUNT 6
static uint32_t savedRegs[SAVED_COUNT];

Ch32Result ch32SaveRegs()
{
    for (int i = 0; i < SAVED_COUNT; i++) {
        Ch32Result r = ch32ReadCpuReg(0x1000 + SAVED_FIRST + i, &savedRegs[i]);
        if (r != CH32_OK)
            return r;
    }
    return CH32_OK;
}

Ch32Result ch32RestoreRegs()
{
    for (int i = 0; i < SAVED_COUNT; i++) {
        Ch32Result r = ch32WriteCpuReg(0x1000 + SAVED_FIRST + i, savedRegs[i]);
        if (r != CH32_OK)
            return r;
    }
    progRegsLoaded = false;
    return CH32_OK;
}

Ch32Result ch32WriteWord(uint32_t addr, uint32_t value)
{
    Ch32Result r = writeWord(addr, value);
    if (r != CH32_OK)
        return r;
    return waitForDoneOp();
}
