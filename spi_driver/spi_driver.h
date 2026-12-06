#ifndef SPI_DRIVER
#define SPI_DRIVER

#include <stdint.h>

#define SPI_BASE   0x40013000UL   // SPI1
#define GPIOA_BASE 0x40010800UL
#define RCC_BASE   0x40021000UL

#define REG32(addr) (*(volatile uint32_t *)(addr))

#define SPI_CR1     REG32(SPI_BASE + 0x00UL)
#define SPI_CR2     REG32(SPI_BASE + 0x04UL)
#define SPI_SR      REG32(SPI_BASE + 0x08UL)
#define SPI_DR      REG32(SPI_BASE + 0x0CUL)

#define GPIOA_CRL   REG32(GPIOA_BASE + 0x00UL)
#define GPIOA_CRH   REG32(GPIOA_BASE + 0x04UL)
#define GPIOA_BSRR  REG32(GPIOA_BASE + 0x10UL)

#define RCC_APB2ENR REG32(RCC_BASE + 0x18UL)
#define NVIC_ISER1  REG32(0xE000E104UL)

/* CR1 */
#define SPI_CR_CPHA     0
#define SPI_CR_CPOL     1
#define SPI_CR_MSTR     2   /* was 3 */
#define SPI_CR_SPE      6
#define SPI_CR_LSBFIRST 7
#define SPI_CR_SSI      8
#define SPI_CR_SSM      9
#define SPI_CR_DFF      11

/* CR2 */
#define SPI_CR2_ERRIE   5U
#define SPI_CR_RXNEIE   6
#define SPI_CR_TXEIE    7

/* SR */
#define SPI_SR_RXNE 0
#define SPI_SR_TXE  1
#define SPI_SR_MODF 5       /* was 7 */
#define SPI_SR_OVR  6
#define SPI_SR_BSY  7

#define RCC_APB2ENR_SPI1EN 12
#define RCC_IOPAEN         2
#define SPI1_IRQ_NUM       35

#define SPI_TIMEOUT_TICKS 1000U

#define SPI_ALL_IRQS ((1UL << SPI_CR_RXNEIE) | (1UL << SPI_CR_TXEIE) | \
                      (1UL << SPI_CR2_ERRIE))
#define CR1_CFG ((4UL << 3) | (1UL << SPI_CR_MSTR) | \
                 (1UL << SPI_CR_SSM) | (1UL << SPI_CR_SSI))

typedef enum {
  SPI_NO_ERR = 0,
  SPI_ERR_OVR,
  SPI_ERR_MODF,
  SPI_ERR_TIMEOUT
} spi_error_t;

int init_spi(uint8_t cs_pin, volatile uint32_t *ticks);
spi_error_t transit(uint8_t *rx_buff, uint8_t *tx_buff, uint8_t cs_pin, uint16_t n);
void SPI1_IRQHandler(void);

#endif