#include "mini_filesysteme.h"
#include "stddef.h"
#include "stdint.h"
#include "stdlib.h"
#include "string.h"
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "../dump_heap/dump_heap.h"

uint8_t sd_card_heap[1024] __attribute__((aligned(8))) = {0};

my_heap_t sd_heap = {
    .start = &sd_card_heap[0],
    .end = &sd_card_heap[0] + sizeof(sd_card_heap),
    .pos = &sd_card_heap[0],
};


// TODO: initialize this...
static device_cfg_t *cfg;
// TODO: make a small buffer so we don't need to read the sd_card each time
static file_index_list *file_map;
static sd_node_sector_t *rcv_buff;

//static file_index_t *file_to_be_s;

static uint8_t cs_pin;

static int init_count = 0;

extern int sd_write_single_block(uint8_t cs, uint32_t lba,
                                 const uint8_t *buf512);
extern int sd_read_single_block(uint8_t cs, uint32_t lba,
                                const uint8_t *buf512);
extern void *allocate_dumb(my_heap_t *heap, size_t size);
extern uint16_t destroy_dumb(my_heap_t *heap);

static int format_map_sector(uint8_t cs, uint32_t map_lba) {
  sd_node_sector_t sec;
  memset(&sec, 0, sizeof(sec));
  sec.next_lba = SEC_NO_NEXT;
  sec.payload_len = (uint32_t)sizeof(uint32_t); /* 0 entries initially */

  return sd_write_single_block(cs, map_lba, (const uint8_t *)&sec);
}

static void initialize_mem(void) {
  init_count += 1;
  if (rcv_buff == NULL) {
    rcv_buff = (sd_node_sector_t *)allocate_dumb(&sd_heap,sizeof(sd_node_sector_t));
  }

  /* 
  if (file_to_be_s == NULL) {

    file_to_be_s = (file_index_t *)allocate_dumb(&sd_heap,sizeof(file_index_t));
  }
   */

  if (cfg == NULL) {
    cfg = (device_cfg_t *)allocate_dumb(&sd_heap,sizeof(device_cfg_t));
  }
}

uint32_t crc32_calc(const void *data, size_t len) {
  const uint8_t *bytes = (const uint8_t *)data;
  uint32_t crc = 0xFFFFFFFFUL;

  for (size_t i = 0; i < len; i++) {
    crc ^= (uint32_t)bytes[i];

    for (uint8_t bit = 0; bit < 8U; bit++) {
      if ((crc & 1UL) != 0UL) {
        crc = (crc >> 1) ^ 0xEDB88320UL;
      } else {
        crc >>= 1;
      }
    }
  }

  return ~crc;
}

int cfg_save(uint8_t cs, device_cfg_t *cfg) {
  if (cfg == NULL) {
    return -1;
  }
  cfg->magic = CFG1;
  cfg->version = 1;
  cfg->seq += 1U;
  cfg->crc32 = crc32_calc(cfg, offsetof(device_cfg_t, crc32));

  uint8_t sec_buf[512];
  memset(sec_buf, 0, sizeof(sec_buf));
  memcpy(sec_buf, cfg, sizeof(*cfg));

  return sd_write_single_block(cs, CFG_MAIN_LBA, (const uint8_t *)sec_buf);
}

int cfg_init_load(uint8_t cs) {
  if (cs == 0U) {
    return -1;
  }
  cs_pin = cs;

  initialize_mem();

  if (sd_read_single_block(cs, CFG_MAIN_LBA, (uint8_t *)rcv_buff) == 0) {
    memcpy(cfg, rcv_buff, sizeof(device_cfg_t));
    if (cfg->magic == CFG1 && cfg->version == 1U &&
        crc32_calc(cfg, offsetof(device_cfg_t, crc32)) == cfg->crc32) {
      cfg->boot_count += 1U;
      return cfg_save(cs, cfg);
    }
  }
  memset(cfg, 0, sizeof(*cfg));

  cfg->magic = CFG1;
  cfg->version = 1;
  cfg->seq = 0;
  cfg->boot_count = 0;
  cfg->available_lba = MAP_LBA_ADD + 1;

  return cfg_save(cs, cfg);
}

void *search_for_file_by_name(char *file_name) {

  uint32_t map_lba = MAP_LBA_ADD;
  while (map_lba != SEC_NO_NEXT) {
    if (sd_read_single_block(cs_pin, map_lba, (uint8_t *)rcv_buff) != 0) {
      return (void *)-1;
    }
    map_lba = rcv_buff->next_lba;

    file_map = (file_index_list *)rcv_buff->data;
    if (file_map->files == NULL || file_map->len > MAX_MAP_ENTRIES) {

      format_map_sector(cs_pin, MAP_LBA_ADD);
      return (void *)0;
    }
    for (uint32_t i = 0; i < file_map->len; i++) {
      if (strcmp(file_map->files[i]->file_name, file_name) == 0) {
        return (void *)file_map->files[i];
      }
    }
  }
  return 0;
}

void *search_for_file_by_id(uint8_t file_id) {
  uint32_t map_lba = MAP_LBA_ADD;

  while (map_lba != SEC_NO_NEXT) {
    if (sd_read_single_block(cs_pin, map_lba, (uint8_t *)rcv_buff) != 0) {
      return (void *)-1;
    }
    map_lba = rcv_buff->next_lba;

    file_map = (file_index_list *)rcv_buff->data;
    if (file_map->files == NULL || file_map->len > MAX_MAP_ENTRIES) {
      format_map_sector(cs_pin, MAP_LBA_ADD);
      return 0;
    }
    for (uint32_t i = 0; i < file_map->len; i++) {
      if (file_map->files[i]->file_id == file_id) {
        return file_map->files[i];
      }
    }
  }
  return 0;
}

int search_for_file_index_in_list(uint8_t file_id) {
  uint32_t map_lba = MAP_LBA_ADD;
  while (map_lba != SEC_NO_NEXT) {
    if (sd_read_single_block(cs_pin, map_lba, (uint8_t *)rcv_buff) != 0) {
      return -1;
    }
    map_lba = rcv_buff->next_lba;

    file_map = (file_index_list *)rcv_buff->data;

    if (file_map->files == NULL || file_map->len > MAX_MAP_ENTRIES) {
      break; /* or return 0 / -1 */
    }

    for (uint32_t i = 0; i < file_map->len; i++) {
      if (file_map->files[i]->file_id == file_id) {
        return i;
      }
    }
  }
  return -1;
}

int read_file(char *file_name, uint8_t *dst, uint32_t len) {
  if (file_name == NULL || dst == NULL || len == 0)
    return -1;

  void *f = search_for_file_by_name(file_name);

  if (f == (void *)-1) {
    return -1;
  }

  if (f == 0) {
    return -1;
  }

  file_index_t *file = (file_index_t *)f;

  uint32_t read_times = (len + SEC_DATA_SIZE - 1U) / SEC_DATA_SIZE;

  uint32_t lba_index = file->start_lba;
  uint32_t rcvd_bits = 0;
  uint32_t to_rcv = 0;

  for (uint32_t i = 0; i < read_times; i++) {
    if (len - rcvd_bits > 0) {

      if (sd_read_single_block(cs_pin, lba_index, (uint8_t *)rcv_buff) != 0) {
        return -1;
      }

      to_rcv = rcv_buff->payload_len > (len - rcvd_bits)
                   ? len - rcvd_bits
                   : rcv_buff->payload_len;
      for (uint32_t j = 0; j < to_rcv; j++) {
        *(dst + rcvd_bits + j) = rcv_buff->data[j];
      }

      rcvd_bits += to_rcv;

      if (rcv_buff->next_lba != SEC_NO_NEXT) {
        lba_index = rcv_buff->next_lba;
      } else {
        break;
      }
    }
  }

  return 0;
}

int create_file(char *file_name) {
  if (file_name == 0) {
    return -1;
  }
  initialize_mem();

  void *f = search_for_file_by_name(file_name);

  if (f == (void *)-1) {
    return -1;
  }

  if (f != 0) {
    return -1;
  }

  uint32_t searching_for_sec = 0;


  if (cfg->free_blocks_len != 0) {
    searching_for_sec = cfg->free_blocks[0];
  }

  if (searching_for_sec != 0) {
    int idx = search_for_file_index_in_list(searching_for_sec);
    if (idx == -1)
      return -1;

    //*(file_to_be_s) = *(file_map->files[idx]);

    file_map->files[idx]->file_name = file_name;
   // file_to_be_s->file_name = file_name;

    if (sd_read_single_block(cs_pin, file_map->files[idx]->start_lba,
                             (uint8_t *)rcv_buff) != 0) {
      return -1;
    }

    if (rcv_buff->next_lba == SEC_NO_NEXT) {
      if (cfg->free_blocks_len > 0U) {
        for (uint32_t i = 0U; i + 1U < cfg->free_blocks_len; i++) {
          cfg->free_blocks[i] = cfg->free_blocks[i + 1U];
        }
        cfg->free_blocks_len--;
      }
    } else {
      file_index_t *file = search_for_file_by_id(cfg->free_blocks[0]);
      if (file == 0)
        return -1;
      file->start_lba = rcv_buff->next_lba;
    }

    file_map = (file_index_list *)rcv_buff->data;
    cfg_save(cs_pin, cfg);

  } else {

    uint32_t lba_add = MAP_LBA_ADD;

    do {
      if (sd_read_single_block(cs_pin, lba_add, (uint8_t *)rcv_buff) != 0) {
        return -1;
      }
      file_map = (file_index_list *)rcv_buff->data;
      uint32_t count =
          (rcv_buff->payload_len < sizeof(uint32_t))
              ? 0U
              : (rcv_buff->payload_len - (uint32_t)sizeof(uint32_t)) /
                    (uint32_t)sizeof(file_index_t);

      uint32_t list_size = (uint32_t)sizeof(uint32_t) +
                           (count + 1U) * (uint32_t)sizeof(file_index_t);
      if (list_size > SEC_DATA_SIZE) {
        if (rcv_buff->next_lba != SEC_NO_NEXT) {
          lba_add = rcv_buff->next_lba;
        } else {
          uint32_t old_lba = lba_add;
          uint32_t new_lba = cfg->available_lba;
          cfg->available_lba += 1U;

          rcv_buff->next_lba = new_lba;
          if (sd_write_single_block(cs_pin, old_lba,
                                    (const uint8_t *)rcv_buff) != 0) {
            return -1;
          }

          memset(rcv_buff, 0, sizeof(*rcv_buff));
          rcv_buff->next_lba = SEC_NO_NEXT;
          rcv_buff->payload_len = (uint32_t)sizeof(uint32_t);
          if (sd_write_single_block(cs_pin, new_lba,
                                    (const uint8_t *)rcv_buff) != 0) {
            return -1;
          }

          if (cfg_save(cs_pin, cfg) != 0) {
            return -1;
          }

          lba_add = new_lba;
        }
      } else {
        uint8_t next_id =
            (count == 0U)
                ? 1U
                : (uint8_t)(file_map->files[count - 1U]->file_id + 1U);

        uint32_t data_lba = cfg->available_lba;
        cfg->available_lba += 1U;

        file_map->files[count]->file_name = file_name;
        file_map->files[count]->file_id = next_id;
        file_map->files[count]->start_lba = data_lba;
        file_map->len += 1;

        count += 1U;
        rcv_buff->payload_len =
            (uint32_t)sizeof(uint32_t) + count * (uint32_t)sizeof(file_index_t);
        if (sd_write_single_block(cs_pin, lba_add, (const uint8_t *)rcv_buff) !=
            0) {
          return -1;
        }
        if (cfg_save(cs_pin, cfg) != 0) {
          return -1;
        }
     
        format_map_sector(cs_pin, file_map->files[count - 1]->start_lba);

        lba_add = 0U;
      }
    } while (lba_add != 0U);
  }

  return 0;
}

static int write(uint32_t start, uint32_t len, uint8_t *buff,
                 file_index_t *file) {
  uint32_t start_lba = file->start_lba;
  uint32_t c = 0;

  while (c + SEC_DATA_SIZE <= start) {
    if (sd_read_single_block(cs_pin, start_lba, (const uint8_t *)rcv_buff) !=
        0) {
      return -1;
    }

    c += rcv_buff->payload_len;

    if (rcv_buff->next_lba == SEC_NO_NEXT) {
      return -1;
    }

    start_lba = rcv_buff->next_lba;
  }

  if (sd_read_single_block(cs_pin, start_lba, (const uint8_t *)rcv_buff) != 0) {
    return -1;
  }

  // start writing
  uint32_t current_idx = 0;
  uint32_t st = 0;

  while (current_idx < len) {

    st = current_idx == 0 ? start - c : 0;

    if (st == 0) {
      format_map_sector(cs_pin, start_lba);
    }

    uint32_t bytes_to_write = (len - current_idx) < (SEC_DATA_SIZE - st)
                                  ? (len - current_idx)
                                  : (SEC_DATA_SIZE - st);


    for (uint32_t k = 0; k < bytes_to_write; k++) {
      rcv_buff->data[st + k] = buff[current_idx + k];
    }

    current_idx += bytes_to_write;

    uint32_t new_end = st + bytes_to_write;

    if (new_end > rcv_buff->payload_len) {
      rcv_buff->payload_len = new_end;
    }


    if (rcv_buff->next_lba == SEC_NO_NEXT && current_idx < len) {
      rcv_buff->next_lba = cfg->available_lba;
      format_map_sector(cs_pin, rcv_buff->next_lba);
      cfg->available_lba++;
      cfg_save(cs_pin, cfg);
    }

    if (sd_write_single_block(cs_pin, start_lba, (uint8_t *)rcv_buff) != 0) {
      return -1;
    }

    if (current_idx < len) {
      start_lba = rcv_buff->next_lba;
      if (start_lba != SEC_NO_NEXT) {
        if (sd_read_single_block(cs_pin, start_lba,
                                 (const uint8_t *)rcv_buff) != 0) {
          return -1;
        }
      }
    }
  }

  return 0;
}

int write_to_file_by_id(uint32_t file_id, uint32_t start, uint32_t len,
                        uint8_t *buff) {
  if (len == 0)
    return -1;
  if (buff == NULL)
    return -1;
  file_index_t *file = search_for_file_by_id(file_id);
  if (file == 0)
    return -1;

  return write(start, len, buff, file);
}

int write_to_file_by_name(char *file_name, uint32_t start, uint32_t len,
                          uint8_t *buff) {
  if (file_name == NULL)
    return -1;
  if (len == 0)
    return -1;
  if (buff == NULL)
    return -1;

  void *f = search_for_file_by_name(file_name);


  if (f == (void *)-1) {
    return -1;
  }

  if (f == 0) {
    return -1;
  }

  file_index_t *file = (file_index_t *)f;

  return write(start, len, buff, file);
}

int delete_file_by_name_chained(const char *file_name) {
  if (!file_name || !file_name[0] || !cfg || !rcv_buff) {
    return -1;
  }
  if (cfg->free_blocks_len >= MAX_FREE_LBAS) {
    return -1;
  }

  uint32_t cur_lba = MAP_LBA_ADD;

  while (cur_lba != SEC_NO_NEXT) {
    if (sd_read_single_block(cs_pin, cur_lba, (uint8_t *)rcv_buff) != 0) {
      return -1;
    }

    uint32_t next_lba = rcv_buff->next_lba;
    file_index_list *sec_map = (file_index_list *)rcv_buff->data;
    if (!sec_map->files) {
      return -1;
    }

    uint32_t count = sec_map->len > MAX_MAP_ENTRIES ? MAX_MAP_ENTRIES
                                                      : sec_map->len;

    for (uint32_t i = 0U; i < count; i++) {
      file_index_t *entry = sec_map->files[i];
      if (entry && entry->file_name && strcmp(entry->file_name, file_name) == 0) {
        uint32_t reclaimed_lba = entry->start_lba;

        for (uint32_t j = i; j + 1U < count; j++) {
          sec_map->files[j] = sec_map->files[j + 1U];
        }
        sec_map->len = count - 1U;
        sec_map->files[sec_map->len] = NULL;

        if (sd_write_single_block(cs_pin, cur_lba, (const uint8_t *)rcv_buff) !=
            0) {
          return -1;
        }

        cfg->free_blocks[cfg->free_blocks_len++] = reclaimed_lba;
        return cfg_save(cs_pin, cfg);
      }
    }

    cur_lba = next_lba;
  }

  return -1;
}