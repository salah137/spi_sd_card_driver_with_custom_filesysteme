#ifndef SDCARD_DRIVER_H
#define SDCARD_DRIVER_H

typedef enum {
  SD_TYPE_UNKNOWN = 0,
  SD_TYPE_V1,
  SD_TYPE_V2_SDSC,
  SD_TYPE_V2_SDHC_SDXC
} sd_card_type_t;

#endif