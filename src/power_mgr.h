#ifndef POWER_MGR_H
#define POWER_MGR_H

#include <stdbool.h>
#include <stdint.h>

void power_mgr_init(void);
bool power_mgr_usb_present(void);
bool power_mgr_diag_strap_active(void);
bool power_mgr_rtc_sqw_level(void);
void power_mgr_buzzer_chirp(uint32_t ms);
void power_mgr_ip5306_pulse(uint32_t ms);

#endif // POWER_MGR_H
