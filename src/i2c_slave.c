#include "i2c_slave.h"

#include "config.h"
#include "matrix.h"
#include "multitap.h"
#include "protocol.h"

KeyFifo g_fifo;

static volatile uint8_t regPtr;     // set by the first byte of a write
static volatile uint8_t writePtr;   // auto-incremented during a write
static volatile uint8_t rxFirst;    // next received byte is the register pointer
static volatile uint8_t txLoads;    // bytes loaded into DATAR this read
static volatile uint8_t pendingCmd; // executed by the main loop

static uint8_t reg_value(uint8_t reg, uint8_t offset)
{
    if (reg == KM_REG_FIFO)
        return keyfifo_peek(&g_fifo, offset);

    switch ((uint8_t)(reg + offset)) {
    case KM_REG_ID:
        return KM_ID_VALUE;
    case KM_REG_VERSION:
        return KM_FW_VERSION;
    case KM_REG_FIFO_COUNT:
        return keyfifo_count(&g_fifo);
    case KM_REG_KEYS_L:
        return (uint8_t)(matrix_state() & 0xFF);
    case KM_REG_KEYS_H:
        return (uint8_t)(matrix_state() >> 8);
    case KM_REG_STATUS:
        return (uint8_t)(multitap_status() | (g_fifo.overflow ? KM_STATUS_OVERFLOW : 0));
    case KM_REG_TAP_TIMEOUT:
        return (uint8_t)(multitap_tap_timeout() / 10);
    case KM_REG_LONG_PRESS:
        return (uint8_t)(multitap_long_press() / 10);
    default:
        return 0;
    }
}

// Applies side effects of the bytes the master actually clocked out.
static void commit_read(uint8_t reg, uint8_t sent)
{
    if (reg == KM_REG_FIFO) {
        keyfifo_drop(&g_fifo, sent);
        return;
    }
    if (reg <= KM_REG_STATUS && (uint8_t)(reg + sent) > KM_REG_STATUS)
        g_fifo.overflow = 0;
}

static void reg_write(uint8_t reg, uint8_t value)
{
    switch (reg) {
    case KM_REG_TAP_TIMEOUT:
        multitap_set_tap_timeout((uint16_t)value * 10);
        break;
    case KM_REG_LONG_PRESS:
        multitap_set_long_press((uint16_t)value * 10);
        break;
    case KM_REG_CMD:
        pendingCmd = value;
        break;
    default:
        break;
    }
}

uint8_t i2c_slave_take_cmd(void)
{
    uint8_t cmd = pendingCmd;
    pendingCmd = 0;
    return cmd;
}

void i2c_slave_init(uint8_t addr7)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C1, ENABLE);

    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Pin = GPIO_Pin_1 | GPIO_Pin_2; // SDA, SCL
    gpio.GPIO_Mode = GPIO_Mode_AF_OD;
    gpio.GPIO_Speed = GPIO_Speed_30MHz;
    GPIO_Init(GPIOC, &gpio);

    // Register-level set-up as ch32fun's I2C slave does it: reset, configure, then enable, with the
    // buffer interrupt left on for good. (The SDK's I2C_Init enables the peripheral before the
    // address is set.)
    RCC_APB1PeriphResetCmd(RCC_APB1Periph_I2C1, ENABLE);
    RCC_APB1PeriphResetCmd(RCC_APB1Periph_I2C1, DISABLE);
    I2C1->CTLR1 |= I2C_CTLR1_SWRST;
    I2C1->CTLR1 &= (uint16_t)~I2C_CTLR1_SWRST;

    I2C1->CTLR2 = (uint16_t)((SystemCoreClock / 2000000UL) & I2C_CTLR2_FREQ) | I2C_CTLR2_ITBUFEN |
                  I2C_CTLR2_ITEVTEN | I2C_CTLR2_ITERREN;
    I2C1->CKCFGR = (uint16_t)(((SystemCoreClock / (3 * 400000UL)) & I2C_CKCFGR_CCR) | I2C_CKCFGR_FS); // master only
    I2C1->OADDR1 = (uint16_t)(addr7 << 1);
    I2C1->OADDR2 = 0;
    I2C1->CTLR1 |= I2C_CTLR1_PE;
    I2C1->CTLR1 |= I2C_CTLR1_ACK; // ACK is cleared while PE = 0

    NVIC_EnableIRQ(I2C1_EV_IRQn);
    NVIC_EnableIRQ(I2C1_ER_IRQn);
}

static void rx_byte(uint8_t b)
{
    if (rxFirst) {
        rxFirst = 0;
        regPtr = b;
        writePtr = b;
    } else {
        reg_write(writePtr, b);
        if (writePtr != KM_REG_FIFO)
            writePtr++;
    }
}

void I2C1_EV_IRQHandler(void) __attribute__((interrupt));
void I2C1_EV_IRQHandler(void)
{
    uint16_t star1 = I2C1->STAR1;
    uint16_t star2 = I2C1->STAR2; // STAR1 then STAR2 read clears ADDR

    // The register byte of a write-then-read can still be waiting when the repeated START of the
    // read has already matched our address. Take it first, or the read would answer from the
    // previous register. (A write's own data can't be waiting yet: SCL is stretched until ADDR is
    // cleared.)
    if (star1 & I2C_STAR1_RXNE)
        rx_byte((uint8_t)I2C1->DATAR);

    if (star1 & I2C_STAR1_ADDR) {
        if (star2 & I2C_STAR2_TRA)
            txLoads = 0;
        else
            rxFirst = 1;
    }

    // Each TXE loads the next byte, so one byte is always loaded ahead; the host's NACK of the
    // last byte leaves it unsent (see the AF handler).
    if ((star1 & I2C_STAR1_TXE) && (star2 & I2C_STAR2_TRA))
        I2C1->DATAR = reg_value(regPtr, txLoads++);

    if (star1 & I2C_STAR1_STOPF)
        I2C1->CTLR1 &= (uint16_t)~I2C_CTLR1_STOP; // STAR1 read + CTLR1 write clears STOPF
}

void I2C1_ER_IRQHandler(void) __attribute__((interrupt));
void I2C1_ER_IRQHandler(void)
{
    uint16_t star1 = I2C1->STAR1;

    if (star1 & I2C_STAR1_AF) {
        // Master NACKed the last byte of a read: everything loaded except the byte loaded ahead
        // was transmitted.
        if (txLoads > 0)
            commit_read(regPtr, (uint8_t)(txLoads - 1));
        txLoads = 0;
    }

    I2C1->STAR1 = (uint16_t)~(star1 & (I2C_STAR1_AF | I2C_STAR1_BERR | I2C_STAR1_ARLO | I2C_STAR1_OVR));
}
