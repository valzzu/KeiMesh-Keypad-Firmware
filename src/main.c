// KeiMesh 4x3 keypad firmware for CH32V003F4U6.
// Scans the matrix, turns taps into text with phone-style multi-tap, and
// serves the resulting key codes to an I2C host (see include/protocol.h).

#include "config.h"
#include "i2c_slave.h"
#include "matrix.h"
#include "multitap.h"
#include "protocol.h"

static volatile uint32_t msTicks;

void SysTick_Handler(void) __attribute__((interrupt));
void SysTick_Handler(void)
{
    SysTick->SR = 0;
    msTicks++;
}

static void systick_init(void)
{
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = SystemCoreClock / 1000 - 1;
    SysTick->CTLR = 0x0F; // enable, interrupt, HCLK source, auto-reload
    NVIC_EnableIRQ(SysTicK_IRQn);
}

static void watchdog_init(void)
{
    // LSI 128 kHz / 32 = 4 kHz; 4000 counts = ~1 s.
    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
    IWDG_SetPrescaler(IWDG_Prescaler_32);
    IWDG_SetReload(4000);
    IWDG_ReloadCounter();
    IWDG_Enable();
}

#ifdef INT_PIN
static const PinDef intPin = INT_PIN;

static void int_pin_init(void)
{
    RCC_APB2PeriphClockCmd(intPin.port == GPIOA ? RCC_APB2Periph_GPIOA
                           : intPin.port == GPIOC ? RCC_APB2Periph_GPIOC
                                                  : RCC_APB2Periph_GPIOD,
                           ENABLE);
    GPIO_SetBits(intPin.port, intPin.pin);
    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Pin = intPin.pin;
    gpio.GPIO_Mode = GPIO_Mode_Out_OD;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    GPIO_Init(intPin.port, &gpio);
}

static void int_pin_update(void)
{
    GPIO_WriteBit(intPin.port, intPin.pin, keyfifo_count(&g_fifo) ? Bit_RESET : Bit_SET);
}
#else
static void int_pin_init(void) {}
static void int_pin_update(void) {}
#endif

static void emit_key(uint8_t code)
{
    keyfifo_push(&g_fifo, code);
}

static void on_matrix_event(uint8_t key, uint8_t pressed)
{
    if (pressed)
        multitap_key_down(key, msTicks);
    else
        multitap_key_up(key, msTicks);
}

static void reset_state(void)
{
    __disable_irq();
    g_fifo.tail = g_fifo.head;
    g_fifo.overflow = 0;
    __enable_irq();
    multitap_reset();
}

int main(void)
{
    SystemCoreClockUpdate();
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);

    matrix_init();
    int_pin_init();
    multitap_init(emit_key);
    i2c_slave_init(KM_I2C_ADDR);
    systick_init();
    watchdog_init();

    uint32_t lastTick = 0;
    while (1) {
        uint32_t now = msTicks;
        if (now != lastTick) {
            lastTick = now;
            matrix_scan(on_matrix_event);
            multitap_tick(now);
            if (i2c_slave_take_cmd() == KM_CMD_RESET)
                reset_state();
            int_pin_update();
            IWDG_ReloadCounter();
        }
        // No sleep. With the core in wfi the CH32V003's I2C slave misbehaves: the register byte
        // of a write lands in DATAR with no RXNE, so reads answer from the previous register,
        // and sleeping only while the bus is idle still stalls the bus now and then. (The SDK's
        // __WFI() is no better: it sleeps with interrupts masked until an event.)
    }
}
