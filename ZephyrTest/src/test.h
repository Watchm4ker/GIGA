#pragma once
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "media.h"
extern atomic_t frames, touches, usb_ready, saved, wifi_up;
struct net_if *radio_iface(void);
enum radio_phase {
	RADIO_BOOT, RADIO_UP, RADIO_SCAN, RADIO_JOIN, RADIO_LINK, RADIO_IDLE, RADIO_PHASE_COUNT
};
void radio_phase_set(enum radio_phase phase);
void radio_report(void);
void network_start(void);
void network_report(void);
bool network_matches_ssid(const uint8_t *name, size_t length);
const char *storage_state(void);
void storage_start(void);
void storage_command(char cmd);
bool copy_frame(uint16_t *pixels);
extern uint8_t camera_dma_frame[FRAME_BYTES];
int camera_dma_poll(void);
void camera_dma_reset_stats(void);
void camera_dma_report(void);
void clock_check_start(void);
void clock_check_after_wifi(void);
void clock_check_report(void);
void tim5_clock_report(void);
void tim5_clock_reset(void);
void irq_probe_start(void);
void irq_probe_poll(void);
bool irq_probe_running(void);
int clock_check_read(uint32_t *us);
