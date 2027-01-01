cmake_minimum_required(VERSION 3.20.0)
option(GIGA_TERMINAL "Build the two-node operator terminal" OFF)
if(GIGA_TERMINAL)
  set(terminal_dir "${CMAKE_CURRENT_SOURCE_DIR}/../Terminal")
  list(APPEND EXTRA_CONF_FILE "${terminal_dir}/terminal.conf")
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(giga_test)
target_sources(app PRIVATE src/main.c src/partition.c src/media.c src/storage.c src/network.c
                           src/clock_check.c src/tim5_clock.c src/camera_dma.c)
if(GIGA_TERMINAL)
  if(EXISTS "${terminal_dir}/private/mars_config.h")
    target_compile_definitions(app PRIVATE GIGA_MARS=1)
    target_sources(app PRIVATE ${terminal_dir}/src/mars.c ${terminal_dir}/src/mars_wire.c)
  endif()
  target_compile_definitions(app PRIVATE GIGA_TERMINAL=1)
  target_include_directories(app PRIVATE ${terminal_dir}/src ${terminal_dir}/private)
  target_sources(app PRIVATE ${terminal_dir}/src/terminal.c ${terminal_dir}/src/dashboard.c
                             ${terminal_dir}/src/auth.c ${terminal_dir}/src/session.c)
else()
  target_sources(app PRIVATE src/irq_probe.c)
endif()

# Give just the pinned DCMI driver's two callbacks private names. The HAL
# resolves its weak callbacks to camera_dma.c. Good frames still use the
# driver's FIFO. Keep its synchronous stop/restart out of the DMA ISR.
set_property(SOURCE "${ZEPHYR_BASE}/drivers/video/video_stm32_dcmi.c"
             TARGET_DIRECTORY drivers__video APPEND PROPERTY COMPILE_DEFINITIONS
             HAL_DCMI_ErrorCallback=giga_dcmi_sync_error
             HAL_DCMI_FrameEventCallback=giga_dcmi_frame)

# Reuse the tickless core from the Zephyr revision pinned in west.yml.
set_property(SOURCE src/tim5_clock.c APPEND PROPERTY INCLUDE_DIRECTORIES
             "${ZEPHYR_BASE}/drivers/timer")

# WHD embeds the 1DX text as binary and converts only LF to NUL. A Windows
# checkout can insert CR bytes into the fields and change the RAM placement.
# Use the module's selected file and leave the west checkout untouched.
if(CONFIG_CYW4343W_MURATA_1DX)
  get_target_property(whd_defs zephyr_interface INTERFACE_COMPILE_DEFINITIONS)
  foreach(def IN LISTS whd_defs)
    if(def MATCHES "^NVRAM_IMAGE_NAME=\"([^\"]+)\"$")
      set(nvram_source "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  set(nvram_lf "${CMAKE_CURRENT_BINARY_DIR}/giga-1dx-nvram.txt")
  configure_file("${nvram_source}" "${nvram_lf}" @ONLY NEWLINE_STYLE LF)
  file(SIZE "${nvram_source}" input_bytes)
  file(SIZE "${nvram_lf}" nvram_bytes)
  message(STATUS "GIGA 1DX NVRAM input=${input_bytes} embedded=${nvram_bytes} bytes")
  if(NOT input_bytes EQUAL nvram_bytes)
    list(FILTER whd_defs EXCLUDE REGEX "^NVRAM_IMAGE_(NAME|SIZE)=")
    set_property(TARGET zephyr_interface PROPERTY INTERFACE_COMPILE_DEFINITIONS "${whd_defs}")
    zephyr_compile_definitions(NVRAM_IMAGE_NAME="${nvram_lf}" NVRAM_IMAGE_SIZE=${nvram_bytes})
  endif()
endif()

# The upstream GIGA board owns OTG_FS (USB-C). Use only the host side of
# TinyUSB for OTG_HS (USB-A), with no substitutions in Zephyr's source tree.
set(tusb ${ZEPHYR_BASE}/../modules/lib/tinyusb/src)
set(fat ${ZEPHYR_BASE}/../modules/fs/fatfs)
target_include_directories(app PRIVATE src ${tusb} ${fat}/include)
target_compile_definitions(app PRIVATE ZEPHYR_CONFIG_OVERRIDE=giga_ff.h)
target_sources(app PRIVATE
  ${tusb}/tusb.c ${tusb}/common/tusb_fifo.c ${tusb}/host/usbh.c
  ${tusb}/class/msc/msc_host.c
  ${tusb}/portable/synopsys/dwc2/hcd_dwc2.c
  ${tusb}/portable/synopsys/dwc2/dwc2_common.c
  ${fat}/ff.c ${fat}/option/ffunicode.c)

# sdhc_request is inline. Only the SD stack gets the GIGA timing adapter.
# Hook the external initialization calls so their original errors survive
# the AIROC driver's generic -EAGAIN and the late USB console connection.
target_sources(app PRIVATE src/radio.c)
set_property(SOURCE src/radio.c APPEND PROPERTY INCLUDE_DIRECTORIES "${ZEPHYR_BASE}")
target_compile_options(subsys__sd PRIVATE "-include${CMAKE_CURRENT_SOURCE_DIR}/src/sdio_request.h")
foreach(fn airoc_wifi_power_on sd_init sdio_card_init sdio_init_func sdio_set_block_size
           whd_init whd_bus_sdio_attach whd_wifi_on whd_get_resource_block
           whd_bus_transfer_backplane_bytes whd_bus_sdio_cmd53 whd_bus_read_frame
           whd_wifi_scan whd_wifi_join whd_management_set_event_handler
           SDMMC_ReadFIFO msch_xfer_cb HAL_DCMI_Suspend HAL_DCMI_Resume)
  target_link_options(app PUBLIC "-Wl,--wrap=${fn}")
endforeach()
