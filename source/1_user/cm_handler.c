/*!
 * @file cm_handler.c
 *
 *  S2 bootloader command handler
 *  Handles HANDSHAKE, SET_ADDRESS, READ_FLASH, LOAD_FLASH, PROBE, baud rate
 *  switching and the jump to the application.
 *  Ported from the CMS32 bootloader architecture for F28E12 (C2000)
 */

#include "cm_handler.h"
#include "main.h"
#include "code_config.h"
#include "source/2_hal/hal_interface.h"
#include "source/3_hardware/F28E12X/flash_driver.h"

#include "driverlib.h"
#include "device.h"
#include "flash_programming_f28e12x.h"
#include "FlashTech_F28E1xx_C28x.h"
#include "Types.h"

//
// Flash command address (volatile: Flash words are 16-bit aligned).
// 0xFFFFFFFF means "address not set yet".
//
uint32_t Write_Read_Address = 0xFFFFFFFFU;

//
// True when the SCI is running at the fast baud rate (set by the '*' command)
//
static bool g_fast_baud_enable = false;

//
// Flash data buffer. Kept in global .bss so it does not consume scarce stack
// space and cause a stack overflow.
//
#pragma DATA_ALIGN(g_data_buf, 8)
static uint16_t g_data_buf[FLASH_PAGE_SIZE / 2];   /* 64 words = 128 bytes */

//
// Set_Address - Receive a 2-byte address and store it as an absolute Flash address
//   The host sends the address high byte followed by the low byte.
//   0xFFFF is a special marker (later used to read the version information).
//   Any other value: absolute address = FLASH_ENTRY_POINT + (offset << 1).
//   The bootloader area 0x080000-0x081FFF is write protected; any address
//   falling inside it is redirected to 0x082000.
//
static void Set_Address(void)
{
    uint8_t  addr_high;
    uint8_t  addr_low;
    uint16_t offset;

    addr_high = HAL_SCI_GetChar();
    addr_low  = HAL_SCI_GetChar();
    offset    = ((uint16_t)addr_high << 8U) | addr_low;

    if(offset == 0xFFFFU)
    {
        Write_Read_Address = 0xFFFFFFFFU;
    }
    else
    {
        Write_Read_Address = FLASH_ENTRY_POINT + ((uint32_t)offset << 1U);

        /* The bootloader area (0x080000-0x081FFF, Sector 0~7) holds the reset
           jump instruction, the Flash configuration words and the bootloader
           code itself; no erase/program may ever touch it. Once the target
           address falls into that area, redirect it to the first free sector
           at 0x082000. */
        if(Write_Read_Address < BL_REGION_END)
        {
            Write_Read_Address = BL_REGION_END;
        }
    }

    HAL_SCI_PutChar(ETX);
}

//
// Read_Version_Info - Send the version information
//   Protocol: total length (2B) + version string + module ID + release date + ETX
//
static void Read_Version_Info(void)
{
    uint16_t total;

    total = VERSION_INFO_TOTAL;

    HAL_SCI_PutChar((uint8_t)(total >> 8U));
    HAL_SCI_PutChar((uint8_t)(total & 0xFFU));

    HAL_SCI_PutString(VERSION_STR, VERSION_STR_LEN);
    HAL_SCI_PutString(MODULE_ID_STR, MODULE_ID_LEN);
    HAL_SCI_PutString(RELEASE_DATE_STR, RELEASE_DATE_LEN);

    HAL_SCI_PutChar(ETX);
}

//
// Read_Flash_Page - Read FLASH_PAGE_SIZE bytes starting at Write_Read_Address
//   F28E12 Flash is memory mapped, so a plain pointer read is enough
//
static void Read_Flash_Page(void)
{
    uint16_t i;
    const uint16_t *word_ptr;

    HAL_SCI_PutChar((uint8_t)(FLASH_PAGE_SIZE >> 8U));
    HAL_SCI_PutChar((uint8_t)(FLASH_PAGE_SIZE & 0xFFU));

    /* F28E12 Flash stores data as 16-bit words, so split each word into two
       bytes in little-endian order for transmission:
       byte[2k] = low byte of word[k], byte[2k+1] = high byte of word[k] */
    word_ptr = (const uint16_t *)Write_Read_Address;
    for(i = 0U; i < (FLASH_PAGE_SIZE / 2U); i++)
    {
        HAL_SCI_PutChar((uint8_t)(word_ptr[i] & 0xFFU));
        HAL_SCI_PutChar((uint8_t)(word_ptr[i] >> 8));
    }

    HAL_SCI_PutChar(ETX);
}

//
// Probe_Erase - Diagnostic only: run one erase at Write_Read_Address and report
//   what the hardware really did.
//   Reply: 'p' + WEP-A(4B) + WEP-B(4B) + FSM status(2B) + word0 after erase(2B) + ETX
//   All multi-byte values are MSB first. WEP-A/B are read back from the command
//   write/erase protect registers, so they show whether the 32-bit mask really
//   landed in the register (bit16 must be 0 for Sector 16).
//
static void Probe_Erase(void)
{
    uint32_t mask_a;
    uint32_t mask_b;
    uint32_t probe_addr;
    uint16_t word0;
    Fapi_StatusType oReturnCheck;
    Fapi_FlashStatusType oFlashStatus;

    /* ack first: the FSM checks below can legitimately take a couple of
       seconds (500 + 500 + 800 ms worst case), the host must not treat that
       as a dead link and give up before the status bytes arrive */
    HAL_SCI_PutChar('p');
    HAL_SCI_PutChar('A');   /* entered Probe_Erase */

    /* latch the target address and sample the word before the erase, so a
       failure of the post-erase read-back still leaves a valid value */
    probe_addr = Write_Read_Address;
    word0 = *(volatile uint16_t *)probe_addr;

    /* The Flash pump is only started by FAPI when the first erase/program
       command arrives: before that STAT may read back 0, which must not be
       interpreted as "busy forever". Only do one short observation here
       (waits 200 ms when a stale erase/program is still running), then send
       the erase command as usual; the command itself drives pump and clock. */
    Flash_Drv_Init();
    (void)Flash_Drv_Wait_Fsm_Ready(200U);

    EALLOW;
    Flash_Drv_Clear_FSM_Status();
    HAL_SCI_PutChar('B');   /* FSM status cleared */

    Flash_Drv_Set_Sector_Protection(Write_Read_Address);

    mask_a = *(volatile uint32_t *)(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTA);
    mask_b = *(volatile uint32_t *)(FLASH_WRAPPER_PROGRAM_BASE + FLASH_O_CMDWEPROTB);
    HAL_SCI_PutChar('C');   /* mask written to CMDWEPROTA/B */

    oReturnCheck = Fapi_issueBankEraseCommand((uint32_t *)FLASH_BASE_ADDR);
    HAL_SCI_PutChar('D');   /* erase command issued */

    if(!Flash_Drv_Wait_Fsm_Ready(800U))
    {
        /* 0x7Fxx: wait timed out, low 8 bits carry the raw STAT value
           0x7F01 = FSM stuck BUSY (erase really did not finish)
           0x7F03 = STAT already ready (the wait criterion/timing was wrong) */
        oFlashStatus = (Fapi_FlashStatusType)(0x7F00U |
                      ((uint16_t)Fapi_getFsmStatus() & 0x00FFU));
        HAL_SCI_PutChar('T');   /* timeout waiting for the FSM */
    }
    else
    {
        oFlashStatus = Fapi_getFsmStatus();
        HAL_SCI_PutChar('E');   /* FSM reported ready again */
    }

    EDIS;
    HAL_SCI_PutChar('1');   /* EDIS done, out of the EALLOW window */

    if(oReturnCheck != Fapi_Status_Success)
    {
        oFlashStatus |= 0x8000U;
    }
    HAL_SCI_PutChar('2');   /* FAPI return code checked */

    /* Do not read back the just-erased sector here: reading that area right
       after the erase triggers an uncorrectable Flash ECC error, and the NMI
       is not masked by DINT, which would take down a RAM-resident kernel.
       Blank verification is done host-side by programming + overall Verify
       (which reads already-programmed pages where ECC is valid). word0 keeps
       the pre-erase sample so the host can judge the change across the erase. */
    HAL_SCI_PutChar('F');   /* status captured, 14 bytes follow */

    HAL_SCI_PutChar((uint8_t)((mask_a >> 24U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((mask_a >> 16U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((mask_a >> 8U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)(mask_a & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((mask_b >> 24U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((mask_b >> 16U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((mask_b >> 8U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)(mask_b & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((oFlashStatus >> 8U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)(oFlashStatus & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((word0 >> 8U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)(word0 & 0xFFU));
    /* Raw STAT value (absolute read, via the FAPI STAT access): 0x0000 =
       pump/clock not driven, 0x0003 = ready without error, 0x0001 = BUSY */
    HAL_SCI_PutChar((uint8_t)(((uint16_t)Fapi_getFsmStatus() >> 8U) & 0xFFU));
    HAL_SCI_PutChar((uint8_t)((uint16_t)Fapi_getFsmStatus() & 0xFFU));
    HAL_SCI_PutChar(ETX);
}

//
// Load_Flash_Page - Write Flash data protocol (strictly follows the CMS32 protocol):
//   - Host sends 'M' + 2-byte length + N bytes of data (no separate echo first)
//   - Length = 0 means erase the current page only; the checksum returns 0xFE00
//   - Length > 0 means program data; the checksum returns the byte-wise sum of
//     all received data
//   - Response format: 'M' + 0x00 + 0x02 + checksum_H + checksum_L + ETX
//
static void Load_Flash_Page(void)
{
    uint16_t byte_count;
    uint16_t ram_checksum = 0U;
    uint16_t i;
    uint8_t  rx_byte;
    bool blank_check;
    const uint16_t *flash_word_ptr;

    /* ----- Receive the data length (2 bytes: high, low) ----- */
    byte_count  = ((uint16_t)HAL_SCI_GetChar() << 8);
    byte_count |= HAL_SCI_GetChar();

    if(byte_count > FLASH_PAGE_SIZE)
    {
        byte_count = FLASH_PAGE_SIZE;
    }

    /* ----- Pre-fill the buffer with 0xFFFF (unreceived parts stay in the
           Flash erased state) ----- */
    for(i = 0U; i < (FLASH_PAGE_SIZE / 2U); i++)
    {
        g_data_buf[i] = 0xFFFFU;
    }

    /* ----- Receive data and pack it into 16-bit words ----- */
    /* F28E12 Flash uses the 16-bit word as its smallest unit; the host sends
       bytes in order, packed little-endian: word[k] = byte[2k] | (byte[2k+1] << 8) */
    for(i = 0U; i < byte_count; i++)
    {
        rx_byte = HAL_SCI_GetChar();
        ram_checksum += rx_byte;

        if((i & 1U) == 0U)
        {
            /* low byte, keep the high byte (still 0xFF) */
            g_data_buf[i >> 1] = (g_data_buf[i >> 1] & 0xFF00U) | (uint16_t)rx_byte;
        }
        else
        {
            /* high byte, keep the low byte */
            g_data_buf[i >> 1] = (g_data_buf[i >> 1] & 0x00FFU) | ((uint16_t)rx_byte << 8);
        }
    }

    /* ----- Initialize the Flash API (first time only) ----- */
    Flash_Drv_Init();

    /* ----- Length = 0: erase the corresponding page only ----- */
    if(byte_count == 0U)
    {
        if(!Flash_Drv_Erase_Sector(Write_Read_Address))
        {
            HAL_SCI_PutChar(COMMAND_ERROR);
            return;
        }
        ram_checksum = 0xFE00U;
    }
    else
    {
        /* ----- First check whether the target region is all 0xFFFF (erased) ----- */
        blank_check = true;
        flash_word_ptr = (const uint16_t *)Write_Read_Address;
        for(i = 0U; i < (FLASH_PAGE_SIZE / 2U); i++)
        {
            if(flash_word_ptr[i] != 0xFFFFU)
            {
                blank_check = false;
                break;
            }
        }

        /* ----- Erase the sector only if the region is not blank ----- */
        if(!blank_check)
        {
            if(!Flash_Drv_Erase_Sector(Write_Read_Address))
            {
                HAL_SCI_PutChar(COMMAND_ERROR);
                return;
            }
        }

        /* ----- Program the data and verify -----
           The actual number of valid 16-bit words = ceil(byte_count / 2);
           only valid data blocks are programmed to avoid issuing programming
           on invalid all-0xFFFF blocks */
        {
            uint16_t word_count = (byte_count + 1U) / 2U;

            if(!Flash_Drv_Program_Page(Write_Read_Address, g_data_buf, word_count))
            {
                HAL_SCI_PutChar(COMMAND_ERROR);
                return;
            }
        }
    }

    /* ----- Restore protection on all sectors (prevent accidental erasure) ----- */
    Flash_Drv_Restore_Sector_Protection();

    /* ----- Response: 'M' + 00 + 02 + checksum_high + checksum_low + ETX ----- */
    HAL_SCI_PutChar(COMMAND_LOAD_FLASH);
    HAL_SCI_PutChar(0);
    HAL_SCI_PutChar(2);
    HAL_SCI_PutChar((uint8_t)(ram_checksum >> 8));
    HAL_SCI_PutChar((uint8_t)(ram_checksum & 0xFF));
    HAL_SCI_PutChar(ETX);
}

//
// CM_Jump_To_App - Release the bootloader resources and start the application.
//   Called from main() after the command loop has ended (COMMAND_NACK).
//
void CM_Jump_To_App(void)
{
    //
    // Acknowledge the command while the serial port is still alive, then wait
    // until the byte has really been shifted out: SCIA and UARTA are reset
    // inside HAL_Jump_To_App() and a byte still in the transmit buffer would
    // be lost.
    //
    HAL_SCI_PutChar(0x00);
    HAL_SCI_Wait_Tx_Idle();

    HAL_Jump_To_App();
}

//
// Datalog_Read_Slot_Header - Read the 24-bit LOG_CNTR snapshot of one slot
//   Same criterion as the APP's Fee_Read_Slot_Header: the head block is valid
//   when the magic word (head word2) is present and the LOG_CNTR snapshot is
//   not 0xFFFFFF. Returns DATALOG_COUNT_ERASED for invalid/empty slots.
//
static uint32_t Datalog_Read_Slot_Header(uint16_t slot)
{
    uint32_t base;
    uint32_t count;

    base = DATALOG_BASE + ((uint32_t)slot * DATALOG_SLOT_WORDS * 2U);

    /* word0 = LOG_CNTR bits 0~15, word1 = LOG_CNTR bits 16~23 */
    count = (uint32_t)(*(volatile uint16_t *)base)
          | ((uint32_t)(*(volatile uint16_t *)(base + 2U) & 0x00FFU) << 16);

    /* word2 = magic word, written last by the APP as the commit marker */
    if((*(volatile uint16_t *)(base + 4U) != DATALOG_MAGIC_HEAD) ||
       (count == DATALOG_COUNT_ERASED))
    {
        count = DATALOG_COUNT_ERASED;
    }

    return count;
}

//
// Datalog_Send_Last_Record - Send the latest committed datalog record
//   Framing identical to the CMS32 READ_EEPROM command:
//     size (2 bytes, high then low) + DATALOG_SIZE data bytes + ETX
//   The record bytes are sent little-endian per 16-bit word (low byte first),
//   matching the APP's Fee_Read_Slot_Data packing. When no slot is valid the
//   payload is all 0xFF (erased look).
//   The head blocks of interrupted (never committed) slots can be partially
//   programmed, so the ECC NMI recovery handler must be installed first.
//
static void Datalog_Send_Last_Record(void)
{
    uint16_t slot;
    uint16_t last_valid = DATALOG_SLOT_NONE;
    uint16_t i;
    uint16_t value;
    const volatile uint16_t *src;

    Flash_Drv_Enable_Ecc_Nmi_Recovery();

    /* Sequential scan, last valid slot wins (append order is monotonic,
       same semantics as the APP's FEE_Init). */
    for(slot = 0U; slot < DATALOG_SLOT_COUNT; slot++)
    {
        if(Datalog_Read_Slot_Header(slot) != DATALOG_COUNT_ERASED)
        {
            last_valid = slot;
        }
    }

    HAL_SCI_PutChar((uint8_t)(DATALOG_SIZE >> 8U));
    HAL_SCI_PutChar((uint8_t)(DATALOG_SIZE & 0xFFU));

    if(last_valid == DATALOG_SLOT_NONE)
    {
        /* Region empty: send the erased pattern */
        for(i = 0U; i < DATALOG_SIZE; i++)
        {
            HAL_SCI_PutChar(0xFFU);
        }
    }
    else
    {
        /* Data area starts after the 64-byte head block */
        src = (const volatile uint16_t *)(DATALOG_BASE +
              ((uint32_t)last_valid * DATALOG_SLOT_WORDS * 2U) +
              DATALOG_HEAD_BYTES);

        for(i = 0U; i < (DATALOG_SIZE / 2U); i++)
        {
            value = src[i];
            HAL_SCI_PutChar((uint8_t)(value & 0xFFU));
            HAL_SCI_PutChar((uint8_t)(value >> 8));
        }
    }

    HAL_SCI_PutChar(ETX);
}

//
// CM_Handler - Dispatch one command received while the bootloader is active
//
// The acknowledgement is a plain echo of the received command, exactly like
// the CMS32 bootloader: the host sends 'B'/'D'/'N'/'M'/'F'/'E' and the MCU
// answers with the same upper-case character before the payload is exchanged.
//
bool CM_Handler(uint16_t command)
{
    switch(command)
    {
        case COMMAND_HANDSHAKE:
        {
            //
            // Handshake accepted: echo 'B' and stop the 20ms timeout, the
            // bootloader now waits for commands without any time limit.
            //
            HAL_SCI_PutChar(COMMAND_HANDSHAKE);
            HAL_TimeOut_Stop();
            break;
        }
        case COMMAND_READ_EEPROM:
        {
            HAL_SCI_PutChar(COMMAND_READ_EEPROM);
            Datalog_Send_Last_Record();
            break;
        }
        case COMMAND_LOAD_EEPROM:
        {
            HAL_SCI_PutChar(COMMAND_LOAD_EEPROM);
            break;
        }
        case COMMAND_READ_FLASH:
        {
            HAL_SCI_PutChar(COMMAND_READ_FLASH);
            if(Write_Read_Address == 0xFFFFFFFFU)
            {
                Read_Version_Info();
            }
            else
            {
                Read_Flash_Page();
            }
            break;
        }
        case COMMAND_LOAD_FLASH:
        {
            Load_Flash_Page();
            break;
        }
        case COMMAND_SET_ADDRESS:
        {
            HAL_SCI_PutChar(COMMAND_SET_ADDRESS);
            Set_Address();
            break;
        }
        case COMMAND_PROBE:
        {
            Probe_Erase();
            break;
        }
        case COMMAND_CHANGE_BAUD:
        {
            //
            // Same as the CMS32 standard: echo '*' using the current baud
            // rate first, then switch to the fast baud rate. The host only
            // switches after it receives the echo, so echoing before
            // switching guarantees the host receives '*' correctly.
            // Sending '*' again keeps the fast baud rate unchanged.
            //
            HAL_SCI_PutChar(COMMAND_CHANGE_BAUD);
            if(g_fast_baud_enable == false)
            {
                HAL_SCI_SetBaud(BAUD_FAST);
                g_fast_baud_enable = true;
            }
            break;
        }
        case COMMAND_NACK:
        {
            //
            // Host finished the download, or the 20ms handshake timeout
            // expired: tell main() to leave the command loop. The final
            // acknowledgement and the jump to the application are done by
            // CM_Jump_To_App().
            //
            return true;
        }
        default:
        {
            HAL_SCI_PutChar(COMMAND_ERROR);
            break;
        }
    }

    return false;
}

//
// End of file
//