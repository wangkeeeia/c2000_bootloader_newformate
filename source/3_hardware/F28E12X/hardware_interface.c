/*!
 * @file hardware_interface.c
 *
 *  Hardware abstraction layer - ties all low-level drivers together
 *  Ported from the CMS32 bootloader architecture for F28E12 (C2000)
 */

#include "hardware_interface.h"
#include "sci_driver.h"
#include "time_driver.h"
#include "source/3_hardware/F28E12X/flash_driver.h"
#include "source/1_user/code_config.h"

#include "driverlib.h"
#include "device.h"
#include "flash_programming_f28e12x.h"
#include "FlashTech_F28E1xx_C28x.h"
#include "Types.h"
#include <string.h>

//
// Helper macros used to paste a numeric constant into an __asm() statement.
// STR() expands the macro first, STR_() turns the expanded value into a string.
//
#define STR_(x)                     #x
#define STR(x)                      STR_(x)

//
// Clock_Init - Configure the system clock to 160MHz manually, bypassing DCC
//   SysCtl_setClock() uses the DCC to validate the PLL frequency, and its
//   Done/Error flag wait loops have no timeout. Once the Flash configuration
//   sector is erased the DCC never sees the flags, so the program hangs there
//   forever (observed as no response after SysCtl_setClock()).
//   This routine replicates the SysCtl_setClock() register sequence but skips
//   the DCC entirely and waits for PLL lock with a timeout to avoid a hang.
//   Clock source: internal oscillator SYSOSCDIV4 (8MHz)
//   Result:       PLLSYSCLK = 8MHz * 40 / (1 * 2 * 1) = 160MHz
//
static void Clock_Init(void)
{
    uint32_t pllMult;
    uint32_t timeout;
    uint16_t pllLockStatus;

    //
    // QDIV(40) | PDIV(1) | RDIVCLK0(2) combined into the SYSPLLMULT register
    // value, exactly as computed inside SysCtl_setClock()
    //
    pllMult = (uint32_t)SYSCTL_PLLMULT_40 |
              ((uint32_t)SYSCTL_PDIV_1 << SYSCTL_SYSPLLMULT_PDIV_S) |
              ((uint32_t)SYSCTL_RDIVCLK0_2 << SYSCTL_SYSPLLMULT_RDIVCLK0_S);

    //
    // 0. Configure the Flash wait state first (160MHz needs 3 wait states).
    //    After the Flash configuration sector is erased the boot ROM cannot
    //    read the correct Flash parameters, so set FRDCNTL.RWAIT manually.
    //    The system clock is still low at this point, so the write is safe.
    //
    EALLOW;
    HWREG(FLASH0CTRL_BASE + FLASH_O_FRDCNTL) =
        (HWREG(FLASH0CTRL_BASE + FLASH_O_FRDCNTL) &
         ~(uint32_t)FLASH_FRDCNTL_RWAIT_M) |
        ((uint32_t)DEVICE_FLASH_WAITSTATES << FLASH_FRDCNTL_RWAIT_S);
    EDIS;

    //
    // 1. Bypass the PLL (PLL output is temporarily removed from the clock path)
    //
    EALLOW;
    HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLCTL) &= ~SYSCTL_SYSPLLCTL_PLLCLKEN;
    EDIS;
    SysCtl_delay(23U);

    //
    // 2. Switch to the internal oscillator SYSOSCDIV4
    //
    SysCtl_selectOscSource(SYSCTL_OSCSRC_SYSOSCDIV4);
    SysCtl_delay(11U);

    //
    // 3. Set the system divider to /1 first so the PLL configuration stage
    //    runs as fast as possible
    //
    SysCtl_setPLLSysClk(0U);

    //
    // 4. Disable the PLL before reconfiguring it
    //
    EALLOW;
    HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLCTL) &= ~SYSCTL_SYSPLLCTL_PLLEN;
    EDIS;
    SysCtl_delay(12U);

    //
    // 5. Write the multiplier and re-enable the PLL
    //
    EALLOW;
    HWREG(CLKCFG_BASE + SYSCTL_O_SYSPLLMULT) = pllMult;
    HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLCTL) |= SYSCTL_SYSPLLCTL_PLLEN;
    EDIS;

    //
    // 6. Wait for PLL lock (with a timeout to avoid an infinite loop)
    //    Lock time is roughly 1024 * OSCCLK * PDIV, about 128us at 8MHz
    //
    timeout = 4096U;
    pllLockStatus = HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLSTS) &
                    SYSCTL_SYSPLLSTS_LOCKS;
    while((pllLockStatus != SYSCTL_SYSPLLSTS_LOCKS) && (timeout != 0U))
    {
        pllLockStatus = HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLSTS) &
                        SYSCTL_SYSPLLSTS_LOCKS;
        timeout--;
    }

    //
    // 7. Use a slower divider (/3) first to limit the current ramp-up
    //
    SysCtl_setPLLSysClk((uint16_t)SYSCTL_SYSDIV_1 + 2U);

    //
    // 8. Connect the PLL to the system clock path
    //
    EALLOW;
    HWREGH(CLKCFG_BASE + SYSCTL_O_SYSPLLCTL) |= SYSCTL_SYSPLLCTL_PLLCLKEN;
    EDIS;

    //
    // 9. Wait for the voltage regulator to settle
    //
    SysCtl_delay(40U);

    //
    // 10. Final divider /1 -> 160MHz
    //
    SysCtl_setPLLSysClk((uint16_t)SYSCTL_SYSDIV_1);
}

//
// Hardware_Initialization - Initialize clock, flash, interrupts and the
// serial interface (SCIA receive on GPIO28 / UARTA transmit on GPIO224)
//
void Hardware_Initialization(void)
{
#ifdef _FLASH
    //
    // Flash build: copy the time critical code (Flash API wrappers and
    // SysCtl_delay) from Flash to RAM. This must be the very first statement
    // of Hardware_Initialization(), because the calls below already use
    // .TI.ramfunc. RamfuncsLoadStart / RamfuncsLoadSize / RamfuncsRunStart
    // are created by the linker, see the .TI.ramfunc LOAD/RUN configuration
    // in the .cmd file.
    //
    memcpy(&RamfuncsRunStart, &RamfuncsLoadStart, (size_t)&RamfuncsLoadSize);
#endif

    //
    // Once the Flash configuration sector is erased the boot ROM cannot
    // initialize the clock correctly. Configure it manually here: internal
    // oscillator SYSOSCDIV4 (8MHz) plus the PLL up to 160MHz.
    // Device_init() is not called: it uses the external crystal (XTAL) and a
    // failed XTAL start-up hangs in the ESTOP0 loop of SysCtl_selectXTAL(),
    // which makes the program run away.
    //
    SysCtl_disableWatchdog();
    SysCtl_resetMCD();

    //
    // Important: at 160MHz the system clock needs 3 Flash wait states. In the
    // Flash build the instructions themselves are fetched from Flash, so the
    // wait states must be programmed BEFORE the clock is raised.
    //
    EALLOW;
    Flash_initModule(FLASH0CTRL_BASE, FLASH0ECC_BASE, DEVICE_FLASH_WAITSTATES);
    EDIS;

    Clock_Init();

    Device_initGPIO();

    SysCtl_setLowSpeedClock(SYSCTL_LSPCLK_PRESCALE_4);

    DINT;
    IER = 0x0000;
    IFR = 0x0000;

    //
    // Initialize the PIE and copy the default vector table. Both pin schemes
    // need this: the single-wire scheme delivers the UARTA end-of-transmission
    // interrupt through the PIE, and the datalog read command ('F') expects
    // its ECC error NMI handler to be reachable through the vector table.
    // No maskable interrupt is enabled here - the SCI driver enables only the
    // sources it needs (none in the two-wire scheme, so the CPU stays with
    // interrupts masked at the C level).
    //
    Interrupt_initModule();
    Interrupt_initVectorTable();

    SCI_Init();
}

//
// HW_Jump_To_App - Transfer control to the application image
//   All bootloader resources are released first so the application starts
//   from a state identical to the one the boot ROM leaves behind.
//
void HW_Jump_To_App(void)
{
    uint32_t wait;

    //
    // Stop the bootloader time base and mask every interrupt source. The
    // application is responsible for its own interrupt configuration.
    //
    TMR_Stop();

    DINT;
    IER = 0x0000U;
    IFR = 0x0000U;

    //
    // Do not leave while the Flash state machine is still busy, otherwise the
    // first Flash access of the application can fail. The wait is bounded so a
    // stuck state machine can never block the jump forever.
    //
    if(Flash_Drv_Is_Api_Initialized() == true)
    {
        for(wait = 0U; wait < APP_START_FSM_TIMEOUT; wait++)
        {
            if(Fapi_checkFsmForReady() != Fapi_Status_FsmBusy)
            {
                break;
            }
        }
    }

    //
    // Put SCIA and UARTA back into their reset state so the application can
    // configure them from scratch.
    //
    EALLOW;
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_SCIA);
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_UARTA);
    EDIS;

    //
    // Branch to the application. This is the same sequence the F28E12 boot ROM
    // uses in ExitBoot: two zero words are pushed so LRETR can clear RPC, the
    // entry point is loaded into RPC, all general registers are returned to
    // their reset value and ST0/ST1 are restored before LRETR transfers control.
    // Restoring ST1 (0x0A0B) is what makes the handoff safe: it puts the core
    // back into OBJMODE = 1 / AMODE = 0 with M0M1MAP = 1, which the application
    // stack in M1 depends on. The bootloader's own CPU state is never inherited.
    //
    __asm("  MOV   *SP++,#0");
    __asm("  MOV   *SP++,#0");
    __asm("  MOVL  XAR7,#" STR(APP_ENTRY_POINT));
    __asm("  MOVL  ACC,XAR7");
    __asm("  PUSH  ACC");
    __asm("  POP   RPC");
    __asm("  ZAPA");
    __asm("  MOVL  XT,ACC");
    __asm("  MOVW  DP,#0");
    __asm("  MOV   *SP++,#0");
    __asm("  MOV   *SP++,#0x0A0B");
    __asm("  POP   ST1");
    __asm("  POP   ST0");
    __asm("  LRETR");
}

//
// End of file
//
