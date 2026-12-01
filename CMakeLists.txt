# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()

set(PICO_BOARD pico CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(usbnet C CXX ASM)

pico_sdk_init()

option(USE_ECM "Use ECM/RNDIS instead of NCM" OFF)

add_executable(usbnet
    main.c
    usb_network.c
    uart_bridge.c
    usb_descriptors.c
    hid_keyboard.c
)

pico_set_program_name(usbnet "usbnet")
pico_set_program_version(usbnet "0.3")

pico_enable_stdio_uart(usbnet 0)
pico_enable_stdio_usb(usbnet 0)

target_link_libraries(usbnet
    pico_stdlib
    hardware_uart
    hardware_irq
    tinyusb_device
    pico_unique_id
)

target_include_directories(usbnet PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
)

if(USE_ECM)
    target_compile_definitions(usbnet PRIVATE USE_ECM=1)
    target_sources(usbnet PRIVATE ${PICO_TINYUSB_PATH}/lib/networking/rndis_reports.c)
    target_include_directories(usbnet PRIVATE
        ${PICO_TINYUSB_PATH}/lib/networking
        ${CMAKE_CURRENT_LIST_DIR}/compat
    )
endif()

pico_add_extra_outputs(usbnet)
