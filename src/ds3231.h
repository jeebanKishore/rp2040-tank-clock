#ifndef DS3231_H
#define DS3231_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t sec;
    uint8_t min;
    uint8_t hour;
    uint8_t day;
    uint8_t date;
    uint8_t month;
    uint8_t year;   // 00..99 (2000..2099)
    bool osf;          // Oscillator Stop Flag (DS3231 0x0F bit 7)
    int16_t temp_c_q2; // Signed quarter-degrees Celsius (raw * 4)
} ds3231_state_t;

typedef struct {
    bool ds3231_found;  // 0x68 ACKed
    bool eeprom_found;  // 0x57 ACKed
    uint8_t total_found;
} i2c_scan_result_t;

void rtc_i2c_init(void);
void rtc_i2c_recover(void);
i2c_scan_result_t rtc_i2c_scan(bool verbose);
bool ds3231_read_state(ds3231_state_t *out);
bool ds3231_set_time(uint8_t hour24, uint8_t min, uint8_t sec);
bool ds3231_set_date(uint8_t year00_99, uint8_t month, uint8_t date, uint8_t dow);

#endif // DS3231_H
