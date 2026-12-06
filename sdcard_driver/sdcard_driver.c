#include "../spi_driver/spi_driver.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern void cs_pin_high(uint8_t cs_pin);
extern void cs_pin_low(uint8_t cs_pin);

#define SD_CMD0_CRC        0x95U
#define SD_CMD8_CRC        0x87U
#define SD_CMD8_ARG        0x000001AAUL
#define SD_ACMD41_HCS_ARG  0x40000000UL
#define SD_TOKEN_START_BLK 0xFEU
#define SD_DATA_RESP_MASK  0x1FU
#define SD_DATA_ACCEPTED   0x05U

#define SD_R1_POLL_MAX     16U
#define SD_READ_POLL_MAX   10000U
#define SD_WRITE_BUSY_MAX  200000U

typedef enum {
  SD_TYPE_UNKNOWN = 0,
  SD_TYPE_V1,
  SD_TYPE_V2_SDSC,
  SD_TYPE_V2_SDHC_SDXC
} sd_card_type_t;

/* ---------- low-level SPI helpers ---------- */

static void sd_release_cs(uint8_t cs) {
  cs_pin_high(cs);
  (void)transit(NULL, NULL, 0U, 1U); /* 8 trailing clock cycles */
}

static int sd_poll_r1(uint8_t *r1_out) {
  if (r1_out == NULL) {
    return -1;
  }

  for (uint32_t i = 0U; i < SD_R1_POLL_MAX; i++) {
    uint8_t b = 0xFFU;
    if (transit(&b, NULL, 0U, 1U) != SPI_NO_ERR) {
      return -1;
    }
    if ((b & 0x80U) == 0U) {
      *r1_out = b;
      return 0;
    }
  }
  return -1;
}

/* Caller manages CS low/high around the full transaction. */
static int sd_send_cmd(uint8_t cmd, uint32_t arg, uint8_t crc, uint8_t *r1_out) {
  uint8_t pkt[6] = {
      (uint8_t)(0x40U | cmd),
      (uint8_t)(arg >> 24),
      (uint8_t)(arg >> 16),
      (uint8_t)(arg >> 8),
      (uint8_t)(arg),
      crc
  };

  if (transit(NULL, pkt, 0U, 6U) != SPI_NO_ERR) {
    return -1;
  }
  return sd_poll_r1(r1_out);
}

/* Waits until MISO returns `target` (or `fail_on_non_ff` sees an error token). */
static int sd_wait_byte(uint8_t target, uint32_t max_polls, bool fail_on_error_token) {
  for (uint32_t i = 0U; i < max_polls; i++) {
    uint8_t b = 0xFFU;
    if (transit(&b, NULL, 0U, 1U) != SPI_NO_ERR) {
      return -1;
    }
    if (b == target) {
      return 0;
    }
    if (fail_on_error_token && b != 0xFFU) {
      return -1;
    }
  }
  return -1;
}

/* ---------- initialization ---------- */

int init_sdcard(uint8_t cs, sd_card_type_t *type_out) {
  uint8_t r1 = 0xFFU;
  uint8_t r7[4] = {0};
  uint8_t ocr[4] = {0};
  bool is_v2 = false;
  sd_card_type_t detected_type = SD_TYPE_UNKNOWN;

  if (type_out != NULL) {
    *type_out = SD_TYPE_UNKNOWN;
  }

  /* 1. 80 dummy clocks with CS high (SPI clock <= 400 kHz) */
  cs_pin_high(cs);
  if (transit(NULL, NULL, 0U, 10U) != SPI_NO_ERR) {
    return -1;
  }

  /* 2. CMD0: enter SPI idle state */
  cs_pin_low(cs);
  if (sd_send_cmd(0U, 0UL, SD_CMD0_CRC, &r1) != 0 || r1 != 0x01U) {
    goto fail;
  }
  sd_release_cs(cs);

  /* 3. CMD8: check SD v2.0+ and 2.7-3.6V support */
  cs_pin_low(cs);
  if (sd_send_cmd(8U, SD_CMD8_ARG, SD_CMD8_CRC, &r1) != 0) {
    goto fail;
  }
  if ((r1 & 0x04U) == 0U) {
    if (r1 != 0x01U) {
      goto fail;
    }
    if (transit(r7, NULL, 0U, 4U) != SPI_NO_ERR) {
      goto fail;
    }
    if (r7[2] != 0x01U || r7[3] != 0xAAU) {
      goto fail;
    }
    is_v2 = true;
  }
  sd_release_cs(cs);

  /* 4. Poll CMD55 + ACMD41 until card exits idle state (R1 == 0x00) */
  uint32_t acmd41_arg = is_v2 ? SD_ACMD41_HCS_ARG : 0UL;
  bool ready = false;

  for (uint32_t i = 0U; i < 1000U; i++) {
    cs_pin_low(cs);
    if (sd_send_cmd(55U, 0UL, 0xFFU, &r1) != 0) {
      goto fail;
    }
    sd_release_cs(cs);

    cs_pin_low(cs);
    if (sd_send_cmd(41U, acmd41_arg, 0xFFU, &r1) != 0) {
      goto fail;
    }
    sd_release_cs(cs);

    if (r1 == 0x00U) {
      ready = true;
      break;
    }
    if ((r1 & 0xFEU) != 0x00U) {
      return -1;
    }
  }
  if (!ready) {
    return -1;
  }

  /* 5. CMD58: read OCR to check block vs. byte addressing (CCS bit 30) */
  if (is_v2) {
    cs_pin_low(cs);
    if (sd_send_cmd(58U, 0UL, 0xFFU, &r1) != 0 || r1 != 0x00U) {
      goto fail;
    }
    if (transit(ocr, NULL, 0U, 4U) != SPI_NO_ERR) {
      goto fail;
    }
    sd_release_cs(cs);

    detected_type = ((ocr[0] & 0x40U) != 0U) ? SD_TYPE_V2_SDHC_SDXC : SD_TYPE_V2_SDSC;
  } else {
    detected_type = SD_TYPE_V1;
  }

  if (type_out != NULL) {
    *type_out = detected_type;
  }
  return 0;

fail:
  sd_release_cs(cs);
  return -1;
}

/* ---------- block read / write ---------- */

int sd_read_single_block(uint8_t cs, uint32_t lba, uint8_t *buf512) {
  uint8_t r1 = 0xFFU;
  uint8_t crc[2];

  if (buf512 == NULL) {
    return -1;
  }

  cs_pin_low(cs);
  if (sd_send_cmd(17U, lba, 0xFFU, &r1) != 0 || r1 != 0x00U) {
    goto fail;
  }
  if (sd_wait_byte(SD_TOKEN_START_BLK, SD_READ_POLL_MAX, true) != 0) {
    goto fail;
  }
  if (transit(buf512, NULL, 0U, 512U) != SPI_NO_ERR) {
    goto fail;
  }
  if (transit(crc, NULL, 0U, 2U) != SPI_NO_ERR) {
    goto fail;
  }

  sd_release_cs(cs);
  return 0;

fail:
  sd_release_cs(cs);
  return -1;
}

int sd_write_single_block(uint8_t cs, uint32_t lba, const uint8_t *buf512) {
  uint8_t r1 = 0xFFU;
  uint8_t start_token = SD_TOKEN_START_BLK;
  uint8_t dummy_crc[2] = {0xFFU, 0xFFU};
  uint8_t data_resp = 0xFFU;

  if (buf512 == NULL) {
    return -1;
  }

  cs_pin_low(cs);
  if (sd_send_cmd(24U, lba, 0xFFU, &r1) != 0 || r1 != 0x00U) {
    goto fail;
  }

  /* 8 clock cycles + start token + 512-byte payload + 2 dummy CRC bytes */
  if (transit(NULL, NULL, 0U, 1U) != SPI_NO_ERR) {
    goto fail;
  }
  if (transit(NULL, &start_token, 0U, 1U) != SPI_NO_ERR) {
    goto fail;
  }
  if (transit(NULL, (uint8_t *)buf512, 0U, 512U) != SPI_NO_ERR) {
    goto fail;
  }
  if (transit(NULL, dummy_crc, 0U, 2U) != SPI_NO_ERR) {
    goto fail;
  }

  /* Verify data accepted response token */
  if (transit(&data_resp, NULL, 0U, 1U) != SPI_NO_ERR) {
    goto fail;
  }
  if ((data_resp & SD_DATA_RESP_MASK) != SD_DATA_ACCEPTED) {
    goto fail;
  }

  /* Wait until card finishes writing internal flash (MISO returns to 0xFF) */
  if (sd_wait_byte(0xFFU, SD_WRITE_BUSY_MAX, false) != 0) {
    goto fail;
  }

  sd_release_cs(cs);
  return 0;

fail:
  sd_release_cs(cs);
  return -1;
}