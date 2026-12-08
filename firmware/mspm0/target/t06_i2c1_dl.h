/* t06_i2c1_dl.h - TARGET-ONLY I2C1 raw ops (see t06_i2c1_dl.c). */
#ifndef T06_I2C1_DL_H
#define T06_I2C1_DL_H

#include "t06_i2c_mspm0.h"

extern const t06_i2c_raw_t t06_i2c1_raw;
void *t06_i2c1_regs(void);
/* Powers I2C1 and muxes PB2/PB3. Call only behind the review gate. */
void t06_i2c1_hw_init(void);

#endif /* T06_I2C1_DL_H */
