cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(giga_test)
target_sources(app PRIVATE src/main.c src/partition.c src/media.c src/storage.c src/network.c)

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
