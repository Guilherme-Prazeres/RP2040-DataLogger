#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/adc.h"
#include "ff.h"         
#include "sd_card.h"    
#include "hw_config.h"
#include "ws2812.pio.h"

// FreeRTOS Headers
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#define WS2812_PIN 16
#define IS_RGBW false 

// --- MULTIPLEXER CONFIGURATION ---
#define NUM_ADC_MULTI_CHANNELS 10
#define MUX_SIG_PIN 26 // ADC0
#define MUX_ADC_CH  0  // ADC channel for GPIO26
#define MUX_S0 2       
#define MUX_S1 3       
#define MUX_S2 4       
#define MUX_S3 5       

// --- ACS712 (3.3V OPERATION) CONSTANTS ---
const float VOLTS_PER_BIT = 3.3f / 4096.0f; 
const float ZERO_OFFSET = 1.65f;            // VCC / 2 (3.3V / 2)
const float ACS_SENS = 0.122f;              // Ratiometric sensitivity for 3.3V

volatile bool system_error = false;
volatile bool currently_writing = false;

static inline void set_led_color(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t pixel_grb = ((uint32_t)(r) << 16) | ((uint32_t)(g) << 24) | ((uint32_t)(b) << 8);
    pio_sm_put_blocking(pio0, 0, pixel_grb);
}

static inline void set_mux_channel(uint8_t channel) {
    gpio_put(MUX_S0, channel & 0x01);
    gpio_put(MUX_S1, (channel >> 1) & 0x01);
    gpio_put(MUX_S2, (channel >> 2) & 0x01);
    gpio_put(MUX_S3, (channel >> 3) & 0x01);
    sleep_us(1); 
}

#define SAMPLES_PER_CHUNK 20 

// Updated to use float for final Ampere values
typedef struct {
    uint32_t timestamp;
    float channels[NUM_ADC_MULTI_CHANNELS]; 
} SensorReading_t;

typedef struct {
    SensorReading_t readings[SAMPLES_PER_CHUNK];
} LogChunk_t;

QueueHandle_t xLogQueue;

// -------------------------------------------------------------
// TASK 1: The LED Status Monitor
// -------------------------------------------------------------
void led_status_task(void *pvParameters) {
    uint offset = pio_add_program(pio0, &ws2812_program);
    ws2812_init(pio0, 0, offset, WS2812_PIN, 800000, IS_RGBW);

    while (true) {
        if (system_error) {
            set_led_color(50, 0, 0);
            vTaskDelay(pdMS_TO_TICKS(100));
            set_led_color(0, 0, 0);
            vTaskDelay(pdMS_TO_TICKS(100));
        } else if (currently_writing) {
            set_led_color(0, 50, 0);
            vTaskDelay(pdMS_TO_TICKS(50));
            set_led_color(0, 0, 0);
            vTaskDelay(pdMS_TO_TICKS(950)); 
        } else {
            set_led_color(0, 0, 50);
            vTaskDelay(pdMS_TO_TICKS(500)); 
        }
    }
}

// -------------------------------------------------------------
// TASK 2: The Continuous DAQ Logger
// -------------------------------------------------------------
void daq_sensor_task(void *pvParameters) {
    adc_init();
    adc_gpio_init(MUX_SIG_PIN);
    adc_select_input(MUX_ADC_CH);

    gpio_init(MUX_S0); gpio_set_dir(MUX_S0, GPIO_OUT);
    gpio_init(MUX_S1); gpio_set_dir(MUX_S1, GPIO_OUT);
    gpio_init(MUX_S2); gpio_set_dir(MUX_S2, GPIO_OUT);
    gpio_init(MUX_S3); gpio_set_dir(MUX_S3, GPIO_OUT);

    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(10); 
    
    LogChunk_t current_chunk;
    uint8_t reading_index = 0;

    while (true) {
        current_chunk.readings[reading_index].timestamp = to_ms_since_boot(get_absolute_time());
        
        for (int i = 0; i < NUM_ADC_MULTI_CHANNELS; i++) {
            set_mux_channel(i);
            
            // Read raw ADC, convert to voltage, then convert to Amps using the constants
            uint16_t raw_adc = adc_read();
            float voltage = raw_adc * VOLTS_PER_BIT;
            current_chunk.readings[reading_index].channels[i] = (voltage - ZERO_OFFSET) / ACS_SENS;
        }

        reading_index++;

        if (reading_index >= SAMPLES_PER_CHUNK) {
            if (xQueueSend(xLogQueue, &current_chunk, 0) != pdPASS) {
                printf("Warning: Queue Full! Dropped a whole chunk.\n");
            }
            reading_index = 0;
        }

        vTaskDelayUntil(&xLastWakeTime, xFrequency); 
    }
}

// -------------------------------------------------------------
// TASK 3: SD Card Writer Task
// -------------------------------------------------------------
void sd_writer_task(void *pvParameters) {
    LogChunk_t received_chunk;
    int chunks_written = 0;
    FIL fil;
    FATFS fs; 
    FRESULT fr;
    
    char filename[20]; 
    int file_index = 0;

    printf("Starting Continuous Logging...\n");

    fr = f_mount(&fs, "", 1);
    if (fr != FR_OK) {
        printf("Mount Error: %d\n", fr);
        system_error = true;
        vTaskDelete(NULL); 
    }

    while (file_index < 9999) {
        snprintf(filename, sizeof(filename), "%04d.csv", file_index);
        fr = f_open(&fil, filename, FA_WRITE | FA_CREATE_NEW);
        if (fr == FR_OK) {
            printf("Successfully created fresh file: %s\n", filename);
            break; 
        } else if (fr != FR_EXIST) {
            printf("File Open Error: %d\n", fr);
            system_error = true;
            vTaskDelete(NULL); 
        }
        file_index++;
    }

    if (file_index >= 9999) {
        system_error = true;
        vTaskDelete(NULL);
    }

    // CSV Header (Consider renaming Ch0, Ch1 to Motor1_A, Motor2_A, etc. later!)
    f_printf(&fil, "Timestamp_ms,Ch1,Ch2,Ch3,Ch4,Ch5,Ch6,Ch7,Ch8,Ch9,Ch10\n");
    f_sync(&fil);

    while (true) {
        if (xQueueReceive(xLogQueue, &received_chunk, portMAX_DELAY) == pdPASS) {
            
            currently_writing = true; 
            bool chunk_write_failed = false;

            for (int i = 0; i < SAMPLES_PER_CHUNK; i++) {
                // Formatting string updated to %.2f for all 10 channels
                int bytes_written = f_printf(&fil, "%lu,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f\n", 
                                         received_chunk.readings[i].timestamp, 
                                         received_chunk.readings[i].channels[0],
                                         received_chunk.readings[i].channels[1],
                                         received_chunk.readings[i].channels[2],
                                         received_chunk.readings[i].channels[3],
                                         received_chunk.readings[i].channels[4],
                                         received_chunk.readings[i].channels[5],
                                         received_chunk.readings[i].channels[6],
                                         received_chunk.readings[i].channels[7],
                                         received_chunk.readings[i].channels[8],
                                         received_chunk.readings[i].channels[9]);

                if (bytes_written < 0) {
                    system_error = true;
                    chunk_write_failed = true;
                    printf("Write Error! SD Card disconnected during f_printf?\n");
                    break; 
                }
            }

            if (!chunk_write_failed) {
                chunks_written++;
                if (chunks_written >= 5) {
                    FRESULT fr = f_sync(&fil);
                    if (fr != FR_OK) {
                        system_error = true;
                        printf("Sync Error (Code %d)! SD Card disconnected?\n", fr);
                    } else {
                        chunks_written = 0; 
                    }
                }
            }

            if (system_error) {
                printf("CRITICAL: Halting SD Writer task to prevent hard fault.\n");
                f_close(&fil); 
                vTaskDelete(NULL); 
            }
        }
    }
}

// -------------------------------------------------------------
// MAIN ENTRY POINT
// -------------------------------------------------------------
int main() {
    stdio_init_all();

    xLogQueue = xQueueCreate(10, sizeof(LogChunk_t));

    if (xLogQueue != NULL) {
        xTaskCreate(daq_sensor_task, "DAQ_Task", 512, NULL, 3, NULL); 
        xTaskCreate(sd_writer_task, "SD_Task", 1024, NULL, 2, NULL);
        xTaskCreate(led_status_task, "LED_Task", 256, NULL, 1, NULL);

        vTaskStartScheduler();
        
        // Safety net just in case FreeRTOS runs out of heap memory
        printf("FATAL: Insufficient FreeRTOS heap to start scheduler!\n");
        while (true) {
            sleep_ms(1000); 
        }
    } else {
        printf("Failed to create Queue!\n");
    }

    while (true) {} // Should never reach here
}