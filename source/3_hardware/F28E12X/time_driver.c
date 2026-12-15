/*!
 * @file time_driver.c
 *
 *  Timeout timer driver for the F28E12 bootloader
 *  Uses CPUTimer0 as the 20ms handshake timeout timer
 */

#include "time_driver.h"
#include "source/1_user/code_config.h"

#include "driverlib.h"

//
// TMR_Init - Configure CPUTimer0 as the 20ms timeout timer
//
void TMR_Init(void)
{
    CPUTimer_setPeriod(CPUTIMER0_BASE, TIMEOUT_PERIOD);
    CPUTimer_setPreScaler(CPUTIMER0_BASE, 0);
    CPUTimer_stopTimer(CPUTIMER0_BASE);
}

//
// TMR_Start - Start the timeout timer
//
void TMR_Start(void)
{
    CPUTimer_reloadTimerCounter(CPUTIMER0_BASE);
    CPUTimer_startTimer(CPUTIMER0_BASE);
}

//
// TMR_Stop - Stop the timeout timer
//   Writing 1 to TCR.TIF clears the pending overflow flag so that a later
//   TMR_Is_TimeOut() does not report a stale timeout.
//
void TMR_Stop(void)
{
    CPUTimer_stopTimer(CPUTIMER0_BASE);
    HWREGH(CPUTIMER0_BASE + CPUTIMER_O_TCR) |= CPUTIMER_TCR_TIF;
}

//
// TMR_Is_TimeOut - Check whether the timeout timer has overflowed
//
bool TMR_Is_TimeOut(void)
{
    return CPUTimer_getTimerOverflowStatus(CPUTIMER0_BASE);
}

//
// End of file
//
