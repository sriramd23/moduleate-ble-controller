/*
 * t06_i2c1_dl.c - TARGET-ONLY raw register ops for I2C1 (SDK 2.11.00.07 DL).
 *
 * Each op is a fixed number of register accesses. The SDK blocking helpers
 * DL_I2C_flushController{TX,RX}FIFO (dl_i2c.c:74-90, unbounded while) are not
 * called. t06_i2c1_hw_init() is the ONLY function that powers I2C1 or muxes
 * pins; main calls it only behind the compile-time review gate.
 *
 * DESIGN CHOICES, unconfirmed on hardware: I2C1 on PB2 (SCL, PINCM15 func 4)
 * and PB3 (SDA, PINCM16 func 4) per mspm0g350x.h IOMUX; 100 kHz from BUSCLK
 * 32 MHz, TPR = 32e6/(100e3*10) - 1 = 31 (TRM eq. 27, 25.2.1.1 p1325).
 * No internal pull-ups enabled; external pull-ups unconfirmed.  The analog
 * glitch filter is explicitly 50 ns/enabled, matching the pinned SDK's
 * LP_MSPM0G3507 i2c_host_controller SysConfig output.  This is a candidate
 * configuration choice, not a measurement of the assembled bus.
 */
#include <ti/devices/msp/msp.h>
#include <ti/driverlib/driverlib.h>

#include "t06_i2c1_dl.h"

#define T06_RIS_MAP_TX  DL_I2C_INTERRUPT_CONTROLLER_TX_DONE
#define T06_RIS_MAP_RX  DL_I2C_INTERRUPT_CONTROLLER_RX_DONE
#define T06_RIS_MAP_NK  DL_I2C_INTERRUPT_CONTROLLER_NACK
#define T06_RIS_MAP_AL  DL_I2C_INTERRUPT_CONTROLLER_ARBITRATION_LOST
#define T06_RIS_ALL (T06_RIS_MAP_TX | T06_RIS_MAP_RX | T06_RIS_MAP_NK | T06_RIS_MAP_AL)

static uint32_t op_msr(void *reg)
{
    uint32_t m = DL_I2C_getControllerStatus((I2C_Regs *)reg);
    uint32_t r = 0u;
    if ((m & DL_I2C_CONTROLLER_STATUS_BUSY) != 0u) {
        r |= T06_MSR_BUSY;
    }
    if ((m & DL_I2C_CONTROLLER_STATUS_BUSY_BUS) != 0u) {
        r |= T06_MSR_BUSBSY;
    }
    return r;
}

static uint32_t op_events(void *reg)
{
    uint32_t v = DL_I2C_getRawInterruptStatus((I2C_Regs *)reg, T06_RIS_ALL);
    uint32_t r = 0u;
    r |= ((v & T06_RIS_MAP_TX) != 0u) ? T06_EV_TXDONE : 0u;
    r |= ((v & T06_RIS_MAP_RX) != 0u) ? T06_EV_RXDONE : 0u;
    r |= ((v & T06_RIS_MAP_NK) != 0u) ? T06_EV_NACK : 0u;
    r |= ((v & T06_RIS_MAP_AL) != 0u) ? T06_EV_ARBLOST : 0u;
    return r;
}

static void op_clear(void *reg, uint32_t ev)
{
    uint32_t m = 0u;
    m |= ((ev & T06_EV_TXDONE) != 0u) ? T06_RIS_MAP_TX : 0u;
    m |= ((ev & T06_EV_RXDONE) != 0u) ? T06_RIS_MAP_RX : 0u;
    m |= ((ev & T06_EV_NACK) != 0u) ? T06_RIS_MAP_NK : 0u;
    m |= ((ev & T06_EV_ARBLOST) != 0u) ? T06_RIS_MAP_AL : 0u;
    DL_I2C_clearInterruptStatus((I2C_Regs *)reg, m);
}

static void op_start(void *reg, uint8_t addr7, bool read, uint16_t len)
{
    DL_I2C_startControllerTransfer((I2C_Regs *)reg, addr7,
        read ? DL_I2C_CONTROLLER_DIRECTION_RX : DL_I2C_CONTROLLER_DIRECTION_TX,
        len);
}

static bool op_txfull(void *reg) { return DL_I2C_isControllerTXFIFOFull((I2C_Regs *)reg); }
static bool op_txempty(void *reg) { return DL_I2C_isControllerTXFIFOEmpty((I2C_Regs *)reg); }
static bool op_rxempty(void *reg) { return DL_I2C_isControllerRXFIFOEmpty((I2C_Regs *)reg); }
static void op_tx(void *reg, uint8_t b) { DL_I2C_transmitControllerData((I2C_Regs *)reg, b); }
static uint8_t op_rx(void *reg) { return DL_I2C_receiveControllerData((I2C_Regs *)reg); }

static void op_flush_begin(void *reg)
{
    DL_I2C_startFlushControllerTXFIFO((I2C_Regs *)reg);
    DL_I2C_startFlushControllerRXFIFO((I2C_Regs *)reg);
}

static void op_flush_end(void *reg)
{
    DL_I2C_stopFlushControllerTXFIFO((I2C_Regs *)reg);
    DL_I2C_stopFlushControllerRXFIFO((I2C_Regs *)reg);
}

static void op_enable(void *reg, bool on)
{
    if (on) {
        DL_I2C_enableController((I2C_Regs *)reg);
    } else {
        DL_I2C_disableController((I2C_Regs *)reg);
    }
}

static void op_mctr_clear(void *reg) { DL_I2C_resetControllerTransfer((I2C_Regs *)reg); }

const t06_i2c_raw_t t06_i2c1_raw = {
    op_msr, op_events, op_clear, op_start, op_txfull, op_txempty, op_rxempty,
    op_tx, op_rx, op_flush_begin, op_flush_end, op_enable, op_mctr_clear
};

void *t06_i2c1_regs(void)
{
    return (void *)I2C1;
}

void t06_i2c1_hw_init(void)
{
    static const DL_I2C_ClockConfig cc = {DL_I2C_CLOCK_BUSCLK, DL_I2C_CLOCK_DIVIDE_1};
    DL_I2C_reset(I2C1);
    DL_I2C_enablePower(I2C1);
    {
        volatile uint32_t n;
        for (n = 0u; n < 16u; ++n) {
        }
    }
    DL_GPIO_initPeripheralInputFunctionFeatures(IOMUX_PINCM15,
        IOMUX_PINCM15_PF_I2C1_SCL, DL_GPIO_INVERSION_DISABLE,
        DL_GPIO_RESISTOR_NONE, DL_GPIO_HYSTERESIS_DISABLE, DL_GPIO_WAKEUP_DISABLE);
    DL_GPIO_initPeripheralInputFunctionFeatures(IOMUX_PINCM16,
        IOMUX_PINCM16_PF_I2C1_SDA, DL_GPIO_INVERSION_DISABLE,
        DL_GPIO_RESISTOR_NONE, DL_GPIO_HYSTERESIS_DISABLE, DL_GPIO_WAKEUP_DISABLE);
    DL_GPIO_enableHiZ(IOMUX_PINCM15);
    DL_GPIO_enableHiZ(IOMUX_PINCM16);
    DL_I2C_setClockConfig(I2C1, &cc);
    DL_I2C_setAnalogGlitchFilterPulseWidth(I2C1,
        DL_I2C_ANALOG_GLITCH_FILTER_WIDTH_50NS);
    DL_I2C_enableAnalogGlitchFilter(I2C1);
    DL_I2C_resetControllerTransfer(I2C1);
    DL_I2C_setTimerPeriod(I2C1, 31u);
    DL_I2C_setControllerTXFIFOThreshold(I2C1, DL_I2C_TX_FIFO_LEVEL_EMPTY);
    DL_I2C_setControllerRXFIFOThreshold(I2C1, DL_I2C_RX_FIFO_LEVEL_BYTES_1);
    DL_I2C_enableControllerClockStretching(I2C1);
    DL_I2C_enableController(I2C1);
}
