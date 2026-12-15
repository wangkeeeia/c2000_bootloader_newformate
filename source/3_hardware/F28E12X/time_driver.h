/*!
 * @file time_driver.h
 *
 *  Timeout timer driver for the F28E12 bootloader (CPUTimer0, 20ms period)
 */

#ifndef TIME_DRIVER_H_
#define TIME_DRIVER_H_

#include <stdint.h>
#include <stdbool.h>

void TMR_Init(void);
void TMR_Start(void);
void TMR_Stop(void);
bool TMR_Is_TimeOut(void);

#endif /* TIME_DRIVER_H_ */
