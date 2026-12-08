#include "stdint.h"
#include <stddef.h>
#include <stdint.h>

#define CFG1 0x43464731UL

#define SEC_MAGIC     0x4E4F4431UL /* "NOD1" */
#define SEC_NO_NEXT   0xFFFFFFFFUL
#define SEC_HDR_SIZE  16U
#define SEC_DATA_SIZE (512U - SEC_HDR_SIZE) /* 496 bytes per sector */


#define CFG_MAGIC      0x43464731UL /* "CFG1" */
#define CFG_VERSION    1U
#define CFG_MAIN_LBA   2U         /* Inside your LBA 2..15 settings range */

#define FLAG_LOG_RAW   (1U << 0)
#define FLAG_ALERTS_EN (1U << 1)

#define MAP_LBA_ADD 16

#define INITIAL_FREE_BLOCKS_CAP 17U

#define CFG_SECTOR_SIZE   512U
#define CFG_HEADER_FIXED  (sizeof(uint32_t) * 3U + sizeof(uint8_t) + sizeof(uint32_t) * 2U)
#define MAX_FREE_LBAS     ((CFG_SECTOR_SIZE - 25U) / sizeof(uint32_t))

#define MAX_MAP_ENTRIES \
  ((uint32_t)((SEC_DATA_SIZE - sizeof(file_index_list)) / sizeof(file_index_t)))

typedef struct {
  uint32_t magic;                  
  uint32_t file_id;                 
  uint32_t next_lba;               
  uint16_t payload_len;            
  uint16_t flags;                  
  uint8_t  data[SEC_DATA_SIZE];    
} sd_node_sector_t; 

typedef struct {
    uint32_t file_id;
    char* file_name;
    size_t size;
    uint8_t start_lba;
} file_index_t ;

typedef struct{
    file_index_t **files; 
    uint32_t len;
} file_index_list;

typedef struct {
  uint32_t magic;          /* e.g. 0x43464731UL ("CFG1") */
  uint32_t version;
  uint8_t  seq;
  uint32_t boot_count;
  uint32_t available_lba;
  uint32_t free_blocks[MAX_FREE_LBAS];
  uint32_t free_blocks_len;
  uint32_t crc32;
} device_cfg_t;