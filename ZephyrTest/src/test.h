#pragma once
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "media.h"
extern atomic_t frames, touches, usb_ready, saved, wifi_up;
struct net_if *radio_iface(void);
void radio_report(void);
void network_start(void);
void network_report(void);
const char *storage_state(void);
void storage_start(void);
void storage_command(char cmd);
bool copy_frame(uint16_t *pixels);
