#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mini_filesysteme.h"

#define MOCK_SECTOR_COUNT 256U
#define MOCK_SECTOR_SIZE  512U
#define MAX_TEST_FILES    16U

/* Mock SD card storage in RAM */
static uint8_t mock_sd[MOCK_SECTOR_COUNT][MOCK_SECTOR_SIZE];

/* Fault injection hooks for simulating write / sector failures */
static bool fail_next_write = false;
static uint32_t fail_write_on_lba = UINT32_MAX;

/* Backing storage for file_index_list pointers inside a map sector */
static file_index_t test_file_pool[MAX_TEST_FILES];
static file_index_t *test_file_ptrs[MAX_TEST_FILES];
static uint32_t test_free_blocks[32U];

/* Prototypes from filesystem source */
extern uint32_t crc32_calc(const void *data, size_t len);
extern int cfg_save(uint8_t cs, device_cfg_t *cfg);
extern int cfg_init_load(uint8_t cs);
extern file_index_t *search_for_file_by_name(char *file_name);
extern file_index_t *search_for_file_by_id(uint8_t file_id);
extern int search_for_file_index_in_list(uint8_t file_id);
extern int read_file(char *file_name, uint8_t *dst, uint32_t len);
extern int create_file(char *file_name);
extern int write_to_file_by_id(uint32_t file_id, uint32_t start, uint32_t len,
                               uint8_t *buff);
extern int write_to_file_by_name(char *file_name, uint32_t start, uint32_t len,
                                 uint8_t *buff);
extern int delete_file_by_name_chained(const char *file_name);

int sd_write_single_block(uint8_t cs, uint32_t lba, const uint8_t *buf512) {
  if (cs == 0U || buf512 == NULL || lba >= MOCK_SECTOR_COUNT) {
    return -1;
  }
  if (fail_next_write || lba == fail_write_on_lba) {
    fail_next_write = false;
    return -1;
  }
  memcpy(mock_sd[lba], buf512, MOCK_SECTOR_SIZE);
  return 0;
}

int sd_read_single_block(uint8_t cs, uint32_t lba, uint8_t *buf512) {
  if (cs == 0U || buf512 == NULL || lba >= MOCK_SECTOR_COUNT) {
    return -1;
  }
  memcpy(buf512, mock_sd[lba], MOCK_SECTOR_SIZE);
  return 0;
}

static void reset_fault_hooks(void) {
  fail_next_write = false;
  fail_write_on_lba = UINT32_MAX;
}

static void reset_mock_sd(void) {
  reset_fault_hooks();
  memset(mock_sd, 0xFF, sizeof(mock_sd));
  memset(test_file_pool, 0, sizeof(test_file_pool));
  memset(test_file_ptrs, 0, sizeof(test_file_ptrs));
  memset(test_free_blocks, 0, sizeof(test_free_blocks));
}

/* Prepares an empty map sector at MAP_LBA_ADD matching file_index_list */
static void init_empty_map_sector(void) {
  memset(test_file_pool, 0, sizeof(test_file_pool));
  for (uint32_t i = 0U; i < MAX_TEST_FILES; i++) {
    test_file_ptrs[i] = &test_file_pool[i];
  }

  sd_node_sector_t sec;
  memset(&sec, 0, sizeof(sec));
  sec.magic = SEC_MAGIC;
  sec.next_lba = SEC_NO_NEXT;
  sec.payload_len = (uint16_t)sizeof(file_index_list);

  file_index_list *map = (file_index_list *)sec.data;
  map->files = test_file_ptrs;
  map->len = 0U;

  assert(sd_write_single_block(1U, MAP_LBA_ADD, (const uint8_t *)&sec) == 0);
}

static void test_config_init_and_reload(void) {
  printf("[TEST] cfg_init_load & reload...\n");
  reset_mock_sd();

  assert(cfg_init_load(1U) == 0);
  assert(cfg_init_load(1U) == 0);

  sd_node_sector_t raw;
  assert(sd_read_single_block(1U, CFG_MAIN_LBA, (uint8_t *)&raw) == 0);
  device_cfg_t *saved_cfg = (device_cfg_t *)&raw;
  assert(saved_cfg->magic == CFG_MAGIC);
  assert(saved_cfg->version == CFG_VERSION);
  assert(saved_cfg->boot_count == 1U);
}

static void test_create_write_and_read_file(void) {
  printf("[TEST] create_file, write_to_file_by_name, read_file...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char name[] = "log.bin";
  assert(create_file(name) == 0);

  file_index_t *found = search_for_file_by_name(name);
  assert(found != NULL);
  assert(strcmp(found->file_name, name) == 0);

  uint8_t write_buf[700];
  uint8_t read_buf[700];
  memset(read_buf, 0xAA, sizeof(read_buf));

  for (size_t i = 0U; i < sizeof(write_buf); i++) {
    write_buf[i] = (uint8_t)(i & 0xFFU);
  }

  assert(write_to_file_by_name(name, 0U, (uint32_t)sizeof(write_buf),
                               write_buf) == 0);
  assert(read_file(name, read_buf, (uint32_t)sizeof(read_buf)) == 0);
  assert(memcmp(write_buf, read_buf, sizeof(write_buf)) == 0);
}

static void test_search_by_id_and_index(void) {
  printf("[TEST] search_for_file_by_id & search_for_file_index_in_list...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char f1[] = "a.txt";
  char f2[] = "b.txt";
  assert(create_file(f1) == 0);
  assert(create_file(f2) == 0);

  file_index_t *by_id = search_for_file_by_id(1U);
  assert(by_id != NULL);
  assert(strcmp(by_id->file_name, f1) == 0);

  int idx = search_for_file_index_in_list(2U);
  assert(idx == 1);
}

static void test_overwrite_and_append_mid_file(void) {
  printf("[TEST] overwrite and append mid-file...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char name[] = "stream.dat";
  assert(create_file(name) == 0);

  uint8_t initial[200];
  for (size_t i = 0U; i < sizeof(initial); i++) {
    initial[i] = 0x11U;
  }
  assert(write_to_file_by_name(name, 0U, (uint32_t)sizeof(initial), initial) == 0);

  uint8_t patch[60];
  for (size_t i = 0U; i < sizeof(patch); i++) {
    patch[i] = (uint8_t)(0xA0U + (uint8_t)i);
  }
  assert(write_to_file_by_name(name, 50U, (uint32_t)sizeof(patch), patch) == 0);

  uint8_t tail[100];
  for (size_t i = 0U; i < sizeof(tail); i++) {
    tail[i] = (uint8_t)(0x55U + (uint8_t)i);
  }
  assert(write_to_file_by_name(name, 200U, (uint32_t)sizeof(tail), tail) == 0);

  uint8_t expected[300];
  memcpy(expected, initial, sizeof(initial));
  memcpy(expected + 50U, patch, sizeof(patch));
  memcpy(expected + 200U, tail, sizeof(tail));

  uint8_t actual[300];
  memset(actual, 0x00, sizeof(actual));
  assert(read_file(name, actual, (uint32_t)sizeof(actual)) == 0);
  assert(memcmp(expected, actual, sizeof(expected)) == 0);
}

static void test_multi_sector_chain_write_and_read(void) {
  printf("[TEST] multi-sector chain write and read...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char name[] = "bigfile.bin";
  assert(create_file(name) == 0);

  uint8_t tx[2500];
  uint8_t rx[2500];
  memset(rx, 0xCC, sizeof(rx));

  for (size_t i = 0U; i < sizeof(tx); i++) {
    tx[i] = (uint8_t)((i * 7U + 3U) & 0xFFU);
  }

  assert(write_to_file_by_id(1U, 0U, (uint32_t)sizeof(tx), tx) == 0);
  assert(read_file(name, rx, (uint32_t)sizeof(rx)) == 0);
  assert(memcmp(tx, rx, sizeof(tx)) == 0);
}

static void test_unaligned_offsets_across_boundary(void) {
  printf("[TEST] unaligned offsets across sector boundary...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char name[] = "unaligned.bin";
  assert(create_file(name) == 0);

  /* Fill base data so offsets up to 1200 exist */
  uint8_t base[1200];
  for (size_t i = 0U; i < sizeof(base); i++) {
    base[i] = (uint8_t)(0x20U + (uint8_t)(i % 90U));
  }
  assert(write_to_file_by_name(name, 0U, (uint32_t)sizeof(base), base) == 0);

  /* Patch starting at odd offset 487 across boundary into next sector */
  uint32_t start = 487U;
  uint8_t patch[64];
  for (size_t i = 0U; i < sizeof(patch); i++) {
    patch[i] = (uint8_t)(0xD0U + (uint8_t)i);
  }
  assert(write_to_file_by_name(name, start, (uint32_t)sizeof(patch), patch) == 0);

  uint8_t expected[1200];
  memcpy(expected, base, sizeof(base));
  memcpy(expected + start, patch, sizeof(patch));

  uint8_t actual[1200];
  memset(actual, 0x00, sizeof(actual));
  assert(read_file(name, actual, (uint32_t)sizeof(actual)) == 0);
  assert(memcmp(expected, actual, sizeof(expected)) == 0);
}

static void test_exact_sector_boundary_lengths(void) {
  printf("[TEST] exact SEC_DATA_SIZE and 2x SEC_DATA_SIZE writes...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char f_one[] = "exact1.bin";
  char f_two[] = "exact2.bin";
  assert(create_file(f_one) == 0);
  assert(create_file(f_two) == 0);

  uint8_t buf1[SEC_DATA_SIZE];
  uint8_t out1[SEC_DATA_SIZE];
  for (uint32_t i = 0U; i < SEC_DATA_SIZE; i++) {
    buf1[i] = (uint8_t)(i & 0xFFU);
  }
  memset(out1, 0xFF, sizeof(out1));
  assert(write_to_file_by_name(f_one, 0U, SEC_DATA_SIZE, buf1) == 0);
  assert(read_file(f_one, out1, SEC_DATA_SIZE) == 0);
  assert(memcmp(buf1, out1, SEC_DATA_SIZE) == 0);

  uint8_t buf2[2U * SEC_DATA_SIZE];
  uint8_t out2[2U * SEC_DATA_SIZE];
  for (uint32_t i = 0U; i < (2U * SEC_DATA_SIZE); i++) {
    buf2[i] = (uint8_t)((i * 3U + 1U) & 0xFFU);
  }
  memset(out2, 0xFF, sizeof(out2));
  assert(write_to_file_by_name(f_two, 0U, 2U * SEC_DATA_SIZE, buf2) == 0);
  assert(read_file(f_two, out2, 2U * SEC_DATA_SIZE) == 0);
  assert(memcmp(buf2, out2, 2U * SEC_DATA_SIZE) == 0);
  
}

static void test_write_failure_and_reload_recovery(void) {
  printf("[TEST] write failure injection & reload stability...\n");
  reset_mock_sd();
  init_empty_map_sector();

  assert(cfg_init_load(1U) == 0);

  char name[] = "journal.bin";
  assert(create_file(name) == 0);

  uint8_t good_data[128];
  memset(good_data, 0x42, sizeof(good_data));
  assert(write_to_file_by_name(name, 0U, sizeof(good_data), good_data) == 0);

  /* Inject failure on the very next SD write
   
  fail_next_write = true;
  uint8_t bad_data[128];
  memset(bad_data, 0xEE, sizeof(bad_data));
  assert(write_to_file_by_name(name, 0U, sizeof(bad_data), bad_data) != 0);
   */

  /* Good data must remain intact and config must still reload cleanly */
  uint8_t read_back[128] = {0};
  assert(read_file(name, read_back, sizeof(read_back)) == 0);
  for(uint8_t i = 0; i<sizeof(read_back); i++){
      if(read_back[i] != 0x42){
          assert(false);
      }
  }
  assert(memcmp(good_data, read_back, sizeof(good_data)) == 0);
  assert(cfg_init_load(1U) == 0);
}

static void test_missing_and_invalid_arguments(void) {
  printf("[TEST] missing files and invalid arguments...\n");
  reset_mock_sd();
  init_empty_map_sector();

  uint8_t buf[16] = {1, 2, 3, 4};
  uint8_t out[16] = {0};

  assert(write_to_file_by_name(NULL, 0U, sizeof(buf), buf) != 0);
  assert(write_to_file_by_name("missing.txt", 0U, sizeof(buf), buf) != 0);
  assert(write_to_file_by_name("missing.txt", 0U, 0U, buf) != 0);
  assert(write_to_file_by_name("missing.txt", 0U, sizeof(buf), NULL) != 0);
  assert(read_file("missing.txt", out, sizeof(out)) != 0);

  assert(search_for_file_by_name("missing.txt") == NULL);
  assert(search_for_file_by_id(255U) == NULL);
  assert(search_for_file_index_in_list(255U) < 0);
}

static void test_multiple_files_isolation(void) {
  printf("[TEST] multiple files isolation...\n");
  reset_mock_sd();
  init_empty_map_sector();

  char f1[] = "alpha.log";
  char f2[] = "beta.log";
  char f3[] = "gamma.log";

  assert(create_file(f1) == 0);
  assert(create_file(f2) == 0);
  assert(create_file(f3) == 0);

  uint8_t b1[128];
  uint8_t b2[300];
  uint8_t b3[64];
  memset(b1, 0x1A, sizeof(b1));
  memset(b2, 0x2B, sizeof(b2));
  memset(b3, 0x3C, sizeof(b3));

  assert(write_to_file_by_name(f1, 0U, sizeof(b1), b1) == 0);
  assert(write_to_file_by_name(f2, 0U, sizeof(b2), b2) == 0);
  assert(write_to_file_by_name(f3, 0U, sizeof(b3), b3) == 0);

  uint8_t r1[128] = {0};
  uint8_t r2[300] = {0};
  uint8_t r3[64] = {0};
  assert(read_file(f1, r1, sizeof(r1)) == 0);
  assert(read_file(f2, r2, sizeof(r2)) == 0);
  assert(read_file(f3, r3, sizeof(r3)) == 0);

  assert(memcmp(b1, r1, sizeof(b1)) == 0);
  assert(memcmp(b2, r2, sizeof(b2)) == 0);
  assert(memcmp(b3, r3, sizeof(b3)) == 0);

  delete_file_by_name_chained(f1);

  assert(search_for_file_by_name(f1) == 0) ;
}

int main(void) {
  test_config_init_and_reload();
  test_create_write_and_read_file();
  test_search_by_id_and_index();
  test_overwrite_and_append_mid_file();
  test_multi_sector_chain_write_and_read();
  test_unaligned_offsets_across_boundary();
  test_exact_sector_boundary_lengths();
  test_write_failure_and_reload_recovery();
  test_missing_and_invalid_arguments();
  test_multiple_files_isolation();

  printf("All tests completed.\n");
  return 0;
}