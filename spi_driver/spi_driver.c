#include "spi_driver.h"
#include <stddef.h>
#include <stdint.h>

static volatile uint32_t *timer_ticks;
static volatile spi_error_t spi_err = SPI_NO_ERR;

/* ---------- transfer state (shared with the ISR) ---------- */
static volatile uint16_t len;
static uint8_t *volatile rx_buffer;
static uint8_t *volatile tx_buffer;
static volatile uint16_t rx_i, tx_i;
static volatile uint16_t done;

/* ---------- chip select (GPIOA) ---------- */
 void cs_pin_high(uint8_t cs_pin) {
  if (cs_pin < 16U) {
    GPIOA_BSRR = (1UL << cs_pin);
  }
}

void cs_pin_low(uint8_t cs_pin) {
  if (cs_pin < 16U) {
    GPIOA_BSRR = (1UL << (cs_pin + 16U));
  }
}

static int cs_pin_init(uint8_t cs_pin) {
  /* PA5..PA7 are SCK/MISO/MOSI */
  if (cs_pin > 15U || (cs_pin >= 5U && cs_pin <= 7U)) {
    return -1;
  }

  cs_pin_high(cs_pin); /* set ODR high before the pin becomes an output */

  if (cs_pin < 8U) {
    GPIOA_CRL &= ~(0xFUL << (cs_pin * 4U));
    GPIOA_CRL |= (0x3UL << (cs_pin * 4U)); /* GP push-pull, 50 MHz */
  } else {
    GPIOA_CRH &= ~(0xFUL << ((cs_pin - 8U) * 4U));
    GPIOA_CRH |= (0x3UL << ((cs_pin - 8U) * 4U));
  }
  return 0;
}

/* ---------- SPI1 pins ---------- */
static void initial_spi1_pins(void) {
  GPIOA_CRL &= ~((0xFUL << (5U * 4U)) | (0xFUL << (6U * 4U)) |
                 (0xFUL << (7U * 4U)));
  GPIOA_CRL |= ((0xBUL << (5U * 4U)) |  /* PA5 SCK  AF push-pull */
                (0x4UL << (6U * 4U)) |  /* PA6 MISO floating input */
                (0xBUL << (7U * 4U)));  /* PA7 MOSI AF push-pull */
}

/* ---------- recovery after an error or timeout ---------- */
static void spi_recover(void) {
  SPI_CR2 &= ~SPI_ALL_IRQS;
  SPI_CR1 &= ~(1UL << SPI_CR_SPE);
  (void)SPI_DR; /* clears OVR (read DR, then SR) and drains a stale byte */
  (void)SPI_SR;
  SPI_CR1 = CR1_CFG; /* write after reading SR clears MODF, restores MSTR */
  SPI_CR1 |= (1UL << SPI_CR_SPE);
}

/* ---------- init ---------- */
int init_spi(uint8_t cs_pin, volatile uint32_t *ticks) {
  if (ticks == NULL) {
    return -1;
  }

  RCC_APB2ENR |= (1UL << RCC_APB2ENR_SPI1EN) | (1UL << RCC_IOPAEN);

  if (cs_pin_init(cs_pin) != 0) {
    return -1;
  }

  initial_spi1_pins();

  SPI_CR1 = CR1_CFG; /* /32 of PCLK2, master, SSM+SSI, mode 0, MSB first, 8-bit */

  NVIC_ISER1 = (1UL << (SPI1_IRQ_NUM - 32U));

  SPI_CR1 |= (1UL << SPI_CR_SPE); /* enable last */

  timer_ticks = ticks;
  return 0;
}

/* ---------- interrupt-driven transfer ---------- */
static void spi1_xfer_start(uint16_t n, uint8_t *rx_buff, uint8_t *tx_buff) {
  spi_err = SPI_NO_ERR;
  rx_i = 0;
  tx_i = 0;
  done = 0;
  rx_buffer = rx_buff;
  tx_buffer = tx_buff;
  len = n;

  SPI_CR2 |= SPI_ALL_IRQS; /* RXNEIE | TXEIE | ERRIE */
}

void SPI1_IRQHandler(void) {
  uint32_t sr = SPI_SR;

  /* errors first, so a corrupted byte is never stored */
  if (sr & ((1UL << SPI_SR_OVR) | (1UL << SPI_SR_MODF))) {
    spi_err = (sr & (1UL << SPI_SR_OVR)) ? SPI_ERR_OVR : SPI_ERR_MODF;
    SPI_CR2 &= ~SPI_ALL_IRQS;
    done = 1; /* wake transit(); it does the recovery */
    return;
  }

  if (sr & (1UL << SPI_SR_RXNE)) {
    uint8_t b = (uint8_t)SPI_DR;
    if (rx_i < len) {
      if (rx_buffer != NULL) {
        rx_buffer[rx_i] = b;
      }
      rx_i++;
    }
    if (rx_i == len) {
      SPI_CR2 &= ~SPI_ALL_IRQS;
      done = 1;
    }
  }

  if ((sr & (1UL << SPI_SR_TXE)) && (SPI_CR2 & (1UL << SPI_CR_TXEIE))) {
    if (tx_i < len) {
      uint8_t out = (tx_buffer != NULL) ? tx_buffer[tx_i] : 0xFFU;
      tx_i++;
      SPI_DR = out;
    } else {
      SPI_CR2 &= ~(1UL << SPI_CR_TXEIE);
    }
  }
}

spi_error_t transit(uint8_t *rx_buff, uint8_t *tx_buff, uint8_t cs_pin,
                    uint16_t n) {
  if (n == 0U) {
    return SPI_NO_ERR;
  }

  uint32_t start = *timer_ticks;

  if(cs_pin != 0)
      cs_pin_high(cs_pin);
  
  spi1_xfer_start(n, rx_buff, tx_buff);

  while (!done) {
    if ((uint32_t)(*timer_ticks - start) > SPI_TIMEOUT_TICKS) {
      SPI_CR2 &= ~SPI_ALL_IRQS; /* stop the ISR touching the buffers */
      spi_err = SPI_ERR_TIMEOUT;
      break;
    }
  }

  if (spi_err == SPI_NO_ERR) {
    while (SPI_SR & (1UL << SPI_SR_BSY)) {
      if ((uint32_t)(*timer_ticks - start) > SPI_TIMEOUT_TICKS) {
        spi_err = SPI_ERR_TIMEOUT;
        break;
      }
    }
  }
  
  if(cs_pin != 0)
      cs_pin_high(cs_pin);

  spi_error_t ret = spi_err;
  if (ret != SPI_NO_ERR) {
    spi_recover();
  }
  spi_err = SPI_NO_ERR;
  return ret;
}