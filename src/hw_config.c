#include "hw_config.h"
#include "diskio.h"   // Adds the STA_NOINIT definition
#include "ff.h"

// Define the SPI configuration for the RP2040 Zero
static spi_t spi = {  
    .hw_inst = spi0,  // Using SPI0
    .miso_gpio = 0,   // GP0
    .mosi_gpio = 3,   // GP3
    .sck_gpio = 2,    // GP2
    .baud_rate = 1000 * 1000 // 12.5 MHz
};

// Define the SD Card configuration
static sd_card_t sd_card = {
    .pcName = "0:",           // Drive name
    .spi = &spi,              // Pointer to the SPI config
    .ss_gpio = 1,             // Chip Select (GP1)
    .use_card_detect = false, // Set to true if your module has a CD pin
    .m_Status = STA_NOINIT
};

size_t sd_get_num() { return 1; }

sd_card_t *sd_get_by_num(size_t num) {
   if (num == 0) return &sd_card;
   return NULL;
}

// --- Add these to the bottom of hw_config.c ---

// Returns the number of SPI buses we are using (just 1)
size_t spi_get_num() { 
    return 1; 
}

// Returns the pointer to our SPI configuration
spi_t *spi_get_by_num(size_t num) {
    if (num == 0) return &spi;
    return NULL;
}