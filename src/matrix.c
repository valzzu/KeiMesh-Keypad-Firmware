#include "matrix.h"

#include "config.h"

static const PinDef rowPins[MATRIX_ROWS] = ROW_PINS;
static const PinDef colPins[MATRIX_COLS] = COL_PINS;

static uint16_t stable;
static uint8_t debounce[MATRIX_KEYS];

static void delay_us(uint32_t us)
{
    // ~4 cycles per iteration; precision is irrelevant, it only lets lines settle.
    volatile uint32_t n = us * (SystemCoreClock / 4000000UL);
    while (n--) {
    }
}

static uint32_t port_clock(GPIO_TypeDef *port)
{
    if (port == GPIOA)
        return RCC_APB2Periph_GPIOA;
    if (port == GPIOC)
        return RCC_APB2Periph_GPIOC;
    return RCC_APB2Periph_GPIOD;
}

void matrix_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    gpio.GPIO_Speed = GPIO_Speed_2MHz;

    for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
        RCC_APB2PeriphClockCmd(port_clock(rowPins[r].port), ENABLE);
        gpio.GPIO_Pin = rowPins[r].pin;
        gpio.GPIO_Mode = GPIO_Mode_IPU;
        GPIO_Init(rowPins[r].port, &gpio);
    }
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        RCC_APB2PeriphClockCmd(port_clock(colPins[c].port), ENABLE);
        GPIO_SetBits(colPins[c].port, colPins[c].pin); // released = high-Z
        gpio.GPIO_Pin = colPins[c].pin;
        gpio.GPIO_Mode = GPIO_Mode_Out_OD;
        GPIO_Init(colPins[c].port, &gpio);
    }
}

static uint16_t read_raw(void)
{
    uint16_t raw = 0;
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        GPIO_ResetBits(colPins[c].port, colPins[c].pin);
        delay_us(SCAN_SETTLE_US);
        for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
            if (!GPIO_ReadInputDataBit(rowPins[r].port, rowPins[r].pin))
                raw |= (uint16_t)1 << (r * MATRIX_COLS + c);
        }
        GPIO_SetBits(colPins[c].port, colPins[c].pin);
    }
    return raw;
}

void matrix_scan(MatrixEventFn cb)
{
    uint16_t raw = read_raw();
    for (uint8_t k = 0; k < MATRIX_KEYS; k++) {
        uint16_t bit = (uint16_t)1 << k;
        if ((raw & bit) == (stable & bit)) {
            debounce[k] = 0;
            continue;
        }
        if (++debounce[k] < DEBOUNCE_MS)
            continue;
        debounce[k] = 0;
        stable ^= bit;
        cb(k, (stable & bit) != 0);
    }
}

uint16_t matrix_state(void)
{
    return stable;
}
