add_executable(${ProjectName}
    main.c
    hw_config.c
)

pico_generate_pio_header(${ProjectName} ${CMAKE_CURRENT_LIST_DIR}/ws2812.pio)

pico_enable_stdio_uart(${ProjectName} 0)
pico_enable_stdio_usb(${ProjectName} 1)

target_include_directories(${ProjectName} PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
)

target_link_libraries(${ProjectName} 
    pico_stdlib
    hardware_spi 
    hardware_adc
    FatFs_SPI
    hardware_pio
    FreeRTOS-Kernel-Heap4
)

pico_add_extra_outputs(${ProjectName})