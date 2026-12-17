/*!
 * @file flash_driver.c
 *
 *  Flash driver for the F28E12 bootloader using the TI Flash API (FAPI)
 *  Fully aligned with the official flashapi_ex1 programming flow.
 *  Ported from the CMS32 bootloader architecture for F28E12 (C2000)
 */

#include "flash_driver.h"
#include "source/1_user/code_config.h"

#include "driverlib.h"
#include "device.h"
#include "flash_programming_f28e12x.h"
#include "FlashTech_F28E1xx_C28x.h"
#include "Types.h"

//
// True once Fapi_initializeAPI() has been called, so that HW_Jump_To_App()
// knows whether the Flash state machine can be polled safely.
//
static bool g_flash_api_init = false;

//
// Error trap for fatal Flash API failures (same as the TI examples).
//
void Flash_Drv_Error(Fapi_StatusType status);

//
// Wait_Fsm_Ready - bounded wait for the flash state machine to be idle
//   The ready criterion reads the STAT register directly (bit0 = BUSY,
//   bit1 = error), i.e. the "Fapi_getFsmStatus() == 3" combination used by
//   the TI examples. Fapi_checkFsmForReady() is deliberately NOT used here:
//   in the RAM kernel it once kept reporting "busy" although STAT already
//   read 3, which made erases fail spuriously with a timeout.
//
bool Flash_Drv_Wait_Fsm_Ready(uint32_t timeout_ms)
{
    uint32_t elapsed;

    if((Fapi_getFsmStatus() & 0x0003U) == 0x0003U)
    {
        return true;
    }

    for(elapsed = 0U; elapsed < timeout_ms; elapsed++)
    {
        DEVICE_DELAY_US(1000U);
        if((Fapi_getFsmStatus() & 0x0003U) == 0x0003U)
        {
            return true;
        }
    }

    return false;
}

//
// Clear_FSM_Status - Clear the Flash FSM status register
//   Exactly identical to the ClearFSMStatus implementation in all TI examples
//   Key point: issue Fapi_ClearStatus only when oFlashStatus != 0
//   Note: this function must run inside the caller's EALLOW block; it does not
//         perform EALLOW/EDIS itself
//
void Flash_Drv_Clear_FSM_Status(void)
{
    Fapi_FlashStatusType oFlashStatus;
    Fapi_StatusType oReturnCheck;
    uint16_t i;

    // Wait for the previous Flash operation to finish on the FSM
    // (bounded, so a stuck FSM cannot hang the bootloader)
    if(!Flash_Drv_Wait_Fsm_Ready(500U))
    {
        return;
    }

    oFlashStatus = Fapi_getFsmStatus();
    // All TI examples use the same rule: clear the status when it is non-zero
    if(oFlashStatus != 0)
    {
        oReturnCheck = Fapi_issueAsyncCommand(Fapi_ClearStatus);
        // TI does not call Fapi_checkFsmForReady() here; it polls the status
        // register directly until it reads zero (bounded here)
        for(i = 0U; (i < 500U) && (Fapi_getFsmStatus() != 0); i++)
        {
            DEVICE_DELAY_US(1000U);
        }
        (void)oReturnCheck;
    }
}

//
// Set_Sector_Protection - Set the sector protection mask based on the target address
//   Mask rule: the value passed to Fapi_setupBankSectorEnable represents the bits
//   "prohibited from operation"; it is logically inverted internally to obtain the
//   bits "allowed to operate".
//   - F28E12: sectors 0-31 are controlled by CMDWEPROTA (1 bit per sector)
//   - F28E12: sectors 32-63 are controlled by CMDWEPROTB (1 bit per group of 8 sectors)
//     bit0=sectors32-39, bit1=sectors40-47, bit2=sectors48-55, bit3=sectors56-63
//   - Sector 0~7 (0x080000-0x081FFF) hold the reset jump, the Flash
//     configuration words and the bootloader itself, so they are permanently
//     protected and never take part in any erase.
//
void Flash_Drv_Set_Sector_Protection(uint32_t addr)
{
    uint32_t sector_num;
    uint32_t sectors1 = 0U;     /* flag: bit=1=want to erase sector_num(0-31) */
    uint32_t sectors2 = 0U;     /* flag: bit=1=want to erase sector_num_group(32+) */

    sector_num = (addr - FLASH_BASE_ADDR) / FLASH_SECTOR_SIZE;

    /* IMPORTANT: the shifts below must use 1UL, not 1U. On C2000 "unsigned int"
       is 16 bit, so "1U << n" is a 16-bit shift: for n >= 16 the result is 0.
       Sectors 16-31 would then end up with an empty mask and fall through to
       the "sectors1 == 0" fallback below, which erases Sector 8 (0x082000)
       instead of the requested sector. */
    if(sector_num < 32U)
    {
        /* target sector is in sectors 0~31 */
        sectors1 |= (1UL << sector_num);

        /* Never erase the bootloader area: bit0~bit7 are always cleared from
           the erase mask. If the target address itself falls inside the
           protected area, erase the first free sector instead
           (Sector 8 = 0x082000) rather than doing nothing. */
        /* NOTE: BL_SECTOR_MASK must be 32-bit (UL), otherwise ~BL_SECTOR_MASK
           is only 16 bits (0xFF00), and AND-ing it with sectors1 clears
           bit16~bit31 as well, so the mask for Sectors 16~31 becomes 0 and
           wrongly falls into the fallback branch below, erasing Sector 8. */
        sectors1 &= ~((uint32_t)BL_SECTOR_MASK);
        if(sectors1 == 0U)
        {
            sectors1 |= (1UL << BL_SECTOR_COUNT);
        }
    }
    else
    {
        /* target sector is in sectors 32-63 */
        sectors2 |= (1UL << ((sector_num - 32U) / 8U));
    }

    /* Critical! The value must be inverted before passing to the API! It means:
       prohibit operations on all sectors that are not flagged for erasure.
       Note: do not write EALLOW/EDIS here; this function must run inside the
       caller's EALLOW block. An EDIS here would clear the outer EALLOW
       protection (from Flash_Drv_Erase_Sector), causing the immediately
       following Fapi_issueBankEraseCommand to run without EALLOW and fail
       silently. */
    Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTA, ~sectors1);
    Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTB, ~sectors2);
}

//
// Flash_Drv_Erase_Sector - Erase the sector that contains the given address
//   Returns true on success, false on failure
//   Fully aligned with the official Example_EraseBanks in flashapi_ex1_programming.c
//
bool Flash_Drv_Erase_Sector(uint32_t addr)
{
    Fapi_StatusType oReturnCheck;
    Fapi_FlashStatusType oFlashStatus;

    EALLOW;
    // 0. The Flash pump is only started by FAPI when the first erase/program
    //    command arrives, so STAT may read back 0 before any command. Only do
    //    a 200 ms soft observation here; on timeout continue anyway and let
    //    the erase command drive the pump/clock itself. (A hard 5 s wait used
    //    to make the very first sector erase return failure right away.)
    (void)Flash_Drv_Wait_Fsm_Ready(200U);

    // 1. Call the official standard ClearFSMStatus() to clear any status
    //    left over from a previous operation
    Flash_Drv_Clear_FSM_Status();

    // 2. Set the sector erase mask (the function does no EALLOW/EDIS
    //    internally, keeping this outer block active)
    Flash_Drv_Set_Sector_Protection(addr);

    // 3. Issue the Bank Erase command
    oReturnCheck = Fapi_issueBankEraseCommand((uint32_t *)FLASH_BASE_ADDR);

    // 4. Wait for the erase to complete (bounded)
    if(!Flash_Drv_Wait_Fsm_Ready(800U))
    {
        EDIS;
        return false;
    }

    oFlashStatus = Fapi_getFsmStatus();
    EDIS;

    // 5. Verify the result
    if(oReturnCheck != Fapi_Status_Success || oFlashStatus != 3)
    {
        EALLOW;
        Flash_Drv_Clear_FSM_Status();
        EDIS;
        return false;
    }

    return true;
}

//
// Program_512bit - Program a single 512-bit (64 bytes, 32 words) block
//   Returns true on success, false on failure
//   Fully aligned with the programming flow in the official
//   f28e12x_flash_kernel_ex3_boot.c
//
static bool Program_512bit(uint32_t addr, const uint16_t *data)
{
    Fapi_StatusType oReturnCheck;
    Fapi_FlashStatusType oFlashStatus;
    uint32_t retry;

    for(retry = 0U; retry < MAX_PROGRAM_RETRY; retry++)
    {
        EALLOW;
        // 1. Call the official standard ClearFSMStatus(); must run inside
        //    the EALLOW block
        Flash_Drv_Clear_FSM_Status();

        // 2. Unprotect all sectors before the programming operation
        //    (exactly as in the official code)
        Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTA, 0x00000000U);
        Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTB, 0x00000000U);

        // 3. Issue the AutoEcc512 programming command
        //    The third parameter u16DataBufferSizeInWords is in 16-bit words.
        //    On C28x, sizeof is measured in 16-bit words, so the official
        //    miniBuffer(uint16_t[32]) has a sizeof of 32 (not 64), meaning
        //    512 bits corresponds to 32 words.
        oReturnCheck = Fapi_issueAutoEcc512ProgrammingCommand(
                    (uint32_t *)addr,
                    (uint16_t *)data,
                    32
                 );

        // 4. Wait for programming to complete; the official code uses == FsmBusy
        while(Fapi_checkFsmForReady() == Fapi_Status_FsmBusy)
        {
        }

        oFlashStatus = Fapi_getFsmStatus();
        EDIS;

        // 5. Verify the result
        if(oReturnCheck != Fapi_Status_Success || oFlashStatus != 3)
        {
            continue;
        }

        return true;
    }

    return false;
}

//
// Flash_Drv_Program_Page - Program a page of data and verify it by read-back
//   Returns true on success, false on failure
//
bool Flash_Drv_Program_Page(uint32_t addr, const uint16_t *data, uint16_t count)
{
    Fapi_StatusType oReturnCheck;
    Fapi_FlashStatusWordType oFlashStatusWord;
    uint16_t words_done = 0U;

    /* count is the actual number of 16-bit words to program (1~64).
       The Flash minimum programming unit is 512 bits (32 words); the short
       remainder has already been padded with 0xFFFF, so programming proceeds
       in 32-word steps to avoid programming invalid all-0xFFFF blocks. */

    while(words_done < count)
    {
        if(!Program_512bit(addr + words_done, &data[words_done]))
        {
            return false;
        }

        /* Verify the current 32 words with the official Fapi_doVerify;
           in the official boot.c, doVerify runs inside the EALLOW block of
           the whole programming flow */
        EALLOW;
        oReturnCheck = Fapi_doVerify((uint32_t *)(addr + words_done), 16U,
                                     (uint32_t *)&data[words_done], &oFlashStatusWord);
        EDIS;
        if(oReturnCheck != Fapi_Status_Success)
        {
            return false;
        }

        words_done += 32U;
    }

    return true;
}

//
// Flash_Drv_Restore_Sector_Protection - Protect all sectors again
//   Called after every programming operation to prevent accidental erasure.
//
void Flash_Drv_Restore_Sector_Protection(void)
{
    EALLOW;
    Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTA, 0xFFFFFFFFU);
    Fapi_setupBankSectorEnable(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTB, 0xFFFFFFFFU);
    EDIS;
}

//
// Flash_Drv_Init - Initialize flash API and active flash bank sectors
//
void Flash_Drv_Init(void)
{
    static bool initialized = false;

    if(initialized)
    {
        return;
    }
    initialized = true;

    EALLOW;

    Fapi_StatusType oReturnCheck;
    // The second parameter must match the actual system clock frequency
    // (Clock_Init configures 160MHz), matching the semantics of the official
    // flashapi_ex1 DEVICE_SYSCLK_FREQ/1000000U.
    oReturnCheck = Fapi_initializeAPI(FlashTech_CPU0_BASE_ADDRESS, 160);
    if(oReturnCheck != Fapi_Status_Success)
    {
        Flash_Drv_Error(oReturnCheck);
    }

    g_flash_api_init = true;

    EDIS;
}

//
// Flash_Drv_Is_Api_Initialized - True once Fapi_initializeAPI() has succeeded
//
bool Flash_Drv_Is_Api_Initialized(void)
{
    return g_flash_api_init;
}

//
// Flash_Drv_NMI_ISR - NMI handler that clears the flash uncorrectable ECC
//   error flag. Reading the DataLog area can hit partially programmed blocks
//   left behind by a power loss during the APP's datalog writes; without this
//   handler the default NMI path would hang the bootloader.
//   Same scheme as the APP's Fee_NMI_ISR. The handler stays registered after
//   the jump to the application (it lives in the resident bootloader area)
//   until the APP installs its own handler in FEE_Init.
//
__interrupt void Flash_Drv_NMI_ISR(void)
{
    if(SysCtl_isNMIFlagSet(SYSCTL_NMI_UNCERR))
    {
        SysCtl_clearNMIStatus((uint16_t)(SYSCTL_NMI_UNCERR | SYSCTL_NMI_NMIINT));
    }
}

//
// Flash_Drv_Enable_Ecc_Nmi_Recovery - Install the ECC NMI recovery handler.
//   Must be called before reading flash regions that may contain partially
//   programmed blocks (DataLog area).
//
void Flash_Drv_Enable_Ecc_Nmi_Recovery(void)
{
    Interrupt_register(INT_NMI, &Flash_Drv_NMI_ISR);
    Interrupt_enable(INT_NMI);
    SysCtl_enableNMIGlobalInterrupt();
}

//
// The flash helper functions below must run from RAM while Flash is busy.
// They are placed into .TI.ramfunc, which the linker loads from Flash and
// which Hardware_Initialization() copies into RAMM0 at startup.
//
#ifdef __TI_COMPILER_VERSION__
    #if __TI_COMPILER_VERSION__ >= 15009000
        #pragma CODE_SECTION(Flash_Drv_Clear_FSM_Status, ".TI.ramfunc");
        #pragma CODE_SECTION(Flash_Drv_Set_Sector_Protection, ".TI.ramfunc");
        #pragma CODE_SECTION(Flash_Drv_Erase_Sector, ".TI.ramfunc");
        #pragma CODE_SECTION(Program_512bit, ".TI.ramfunc");
        #pragma CODE_SECTION(Flash_Drv_Wait_Fsm_Ready, ".TI.ramfunc");
        #pragma CODE_SECTION(Flash_Drv_Error,".TI.ramfunc");
    #else
        #pragma CODE_SECTION(Flash_Drv_Clear_FSM_Status, "ramfuncs");
        #pragma CODE_SECTION(Flash_Drv_Set_Sector_Protection, "ramfuncs");
        #pragma CODE_SECTION(Flash_Drv_Erase_Sector, "ramfuncs");
        #pragma CODE_SECTION(Program_512bit, "ramfuncs");
        #pragma CODE_SECTION(Flash_Drv_Wait_Fsm_Ready, "ramfuncs");
        #pragma CODE_SECTION(Flash_Drv_Error,"ramfuncs");
    #endif
#endif
void Flash_Drv_Error(Fapi_StatusType status)
{
    __asm("    ESTOP0");
}

//
// End of file
//
