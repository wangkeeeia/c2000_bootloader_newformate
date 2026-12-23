/*!
 * @file code_config.h
 *
 *  S2 C2000 bootloader module configuration for F28E12
 *  Ported from the CMS32 bootloader architecture
 */

#ifndef CODE_CONFIG_H_
#define CODE_CONFIG_H_

#include <stdint.h>
#include <stdbool.h>

//********************* Version information ***********************************
// The version string must be exactly VERSION_STR_LEN (14) characters: the
// protocol transmits 14 bytes, so a 15-character string such as
// "F28E12_BL_V1.10" would be truncated to "F28E12_BL_V1.1" and look like an
// older kernel to the host.

#define VERSION_STR                 "F28E12_BL_V2.3"
#define MODULE_ID_STR               "F28E12X"
#define RELEASE_DATE_STR            "20261126"
#define VERSION_STR_LEN             14U
#define MODULE_ID_LEN                7U
#define RELEASE_DATE_LEN             8U
#define VERSION_INFO_TOTAL          (VERSION_STR_LEN + MODULE_ID_LEN + RELEASE_DATE_LEN)

//********************* Flash geometry ****************************************

#define FLASH_PAGE_SIZE             128U
#define FLASH_SECTOR_SIZE           0x400U    /* 1K words = 2KB, each F28E12 sector is 2KB */
#define FLASH_BASE_ADDR             0x080000U
#define FLASH_ENTRY_POINT           0x080000U

//
// Bootloader reserved area: 0x080000 - 0x081FFF (Sector 0~7, 8K words).
//   Sector 0 (0x080000) also contains the reset jump instruction and the
//   Flash configuration words, so the whole area is write protected:
//   Set_Address() redirects any address falling inside this region to
//   BL_REGION_END, and Set_Sector_Protection() masks Sector 0~7 in every
//   erase command.
//
#define BL_REGION_START             0x080000U
#define BL_REGION_END               0x082000U
#define BL_SECTOR_COUNT             8U          /* Sector 0~7, 8K words total */
#define BL_SECTOR_MASK              0x000000FFUL

//
// Application entry point. The bootloader branches here, so the APP image
// must be linked starting at Sector 8 (0x082000).
//   This value must match the BEGIN origin in the APP linker script and the
//   default BaseAddr of download_app.ps1.
//
#define APP_ENTRY_POINT             0x082000U

//********************* DataLog area (APP-managed append-slot scheme) *********
// Layout identical to the APP fee_api_handler (TMS320 branch):
//   Region 0x08C000 - 0x08FFFF (Sector 48~55, 16KB), 28 append slots,
//   576 bytes (288 words) per slot:
//     word 0~31   : head block (word0~1 = 24-bit LOG_CNTR snapshot,
//                   word2 = magic 0x5A5A, rest 0xFFFF)
//     word 32~287 : data area (512B record packed little-endian, 256 words)
//   A slot is committed (valid) when the magic word is present and the
//   LOG_CNTR snapshot is not 0xFFFFFF. The APP always writes the head block
//   last, so a slot without a valid head is an interrupted write and is
//   ignored. The latest record is the LAST valid slot in append order.
#define DATALOG_SIZE                512U
#define DATALOG_BASE                0x08C000U   /* Sector 48~55 group base */
#define DATALOG_SLOT_WORDS          288U        /* 576 bytes per slot */
#define DATALOG_SLOT_COUNT          28U
#define DATALOG_SLOT_NONE           0xFFFFU     /* no valid slot sentinel */
#define DATALOG_HEAD_BYTES          64U         /* head block size in bytes */
#define DATALOG_MAGIC_HEAD          0x5A5AU
#define DATALOG_COUNT_ERASED        0xFFFFFFUL

//********************* Protocol / timing parameters **************************

#define MAX_PROGRAM_RETRY           3U
#define APP_START_FSM_TIMEOUT       1000000U

#define TIMEOUT_MS                  200000U
#define SYSCLK_FREQ                 160000000U
#define TIMEOUT_PERIOD              ((SYSCLK_FREQ / 1000U) * TIMEOUT_MS)

//
// Baud rates: identical to the CMS32 standard. The handshake phase runs at
// 9600, the '*' command switches to 38400.
//
#define BAUD_SLOW                   9600U
#define BAUD_FAST                   38400U
#define BAUD_WAIT_TX_TIMEOUT        100000U

#endif /* CODE_CONFIG_H_ */
