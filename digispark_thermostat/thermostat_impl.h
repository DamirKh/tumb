/*
 * Digispark / ATtiny85 thermostat with interactive USB CDC console
 *
 * Hardware:
 *   P0 (PB0) - DS18B20 DQ (1-Wire, 4.7 kOhm pull-up to VCC)
 *   P2 (PB2) - SSR control input (active HIGH; 10 kOhm pulldown to GND advised)
 *   P1 (PB1) - onboard LED, mirrors SSR state
 *
 * Console (USB CDC, 8N1):
 *   Enter      - refresh current state line
 *   S          - prompt "Enter SETPOINT (-50.0..125.0)", type value with echo
 *   H          - prompt "Enter HYSTERESIS (0.1..10.0)", type value with echo
 *   F          - toggle forced SSR ON (overrides thermostat), refresh state
 *   ?          - show short help, firmware version and GitHub link
 *
 * Thermostat (when force is off):
 *   SSR ON  when T <= setpoint - hysteresis
 *   SSR OFF when T >= setpoint + hysteresis
 *   SSR OFF after 3 consecutive sensor errors (fail-safe)
 *   Force mode is volatile (does not persist across power cycle).
 *
 * Settings are stored in EEPROM (addresses 0..5).
 */

#include <Arduino.h>
#include <avr/pgmspace.h>
#include <avr/eeprom.h>
#include <util/delay.h>
#include <DigiCDC.h>

/* ----------------------------- Hardware pins ----------------------------- */

#define ONE_WIRE_PIN 0
#define SSR_PIN      2
#define LED_PIN      1

#define OW_BIT  (1 << ONE_WIRE_PIN)
#define OUT_BIT ((1 << SSR_PIN) | (1 << LED_PIN))

#define OW_PORT PORTB
#define OW_DDR  DDRB
#define OW_PINR PINB

/* ------------------------------ Settings --------------------------------- */

#define EEPROM_MAGIC_0 0x5A
#define EEPROM_MAGIC_1 0xA5

#define DEFAULT_SP_DC   250
#define DEFAULT_HYST_DC 50
#define MIN_SP_DC      -500
#define MAX_SP_DC       1250
#define MIN_HYST_DC     1
#define MAX_HYST_DC     100

/* DS18B20 power-on reset value in scratchpad: 85.0 deg C (raw 0x0550). */
#define DS18B20_POWERON_RAW 0x0550

static int16_t  setpoint_dC = DEFAULT_SP_DC;
static uint16_t hyst_dC     = DEFAULT_HYST_DC;

/* ----------------------------- State variables --------------------------- */

static int16_t  last_temp_dC = 0;
static uint32_t conv_start_ms = 0;
static uint32_t next_attempt_ms = 0;
static uint8_t  converting = 0;
static uint8_t  temp_valid = 0;
static uint8_t  sensor_error = 1;
static uint8_t  error_count = 0;
static uint8_t  ssr_state = 0;
static uint8_t  force_on = 0;

enum { MODE_IDLE = 0, MODE_SET = 1, MODE_HYST = 2 };
static uint8_t mode = MODE_IDLE;
static char line_buf[12];
static uint8_t line_len = 0;
static uint8_t last_cr = 0;

/* ------------------------------- Output ---------------------------------- */

static void out_P(const char *s)
{
    char c;
    while ((c = pgm_read_byte(s++)) != 0) {
        SerialUSB.write((uint8_t)c);
    }
}

static void out_uint(uint16_t v)
{
    char buf[5];
    uint8_t n = 0;
    do {
        buf[n++] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    while (n) SerialUSB.write((uint8_t)buf[--n]);
}

static void out_tenths(int16_t v)
{
    if (v < 0) {
        SerialUSB.write((uint8_t)'-');
        v = -v;
    }
    out_uint((uint16_t)(v / 10));
    SerialUSB.write((uint8_t)'.');
    SerialUSB.write((uint8_t)('0' + (v % 10)));
}

static void print_status(void)
{
    out_P(PSTR("T="));
    if (sensor_error || !temp_valid) out_P(PSTR("ERR"));
    else out_tenths(last_temp_dC);
    out_P(PSTR(" SP="));
    out_tenths(setpoint_dC);
    out_P(PSTR(" HYST="));
    out_tenths((int16_t)hyst_dC);
    out_P(PSTR(" SSR="));
    out_P(ssr_state ? PSTR("ON") : PSTR("OFF"));
    out_P(PSTR(" F="));
    out_P(force_on ? PSTR("ON\r\n") : PSTR("OFF\r\n"));
}

static void print_prompt(void)
{
    if (mode == MODE_SET) {
        out_P(PSTR("Enter SETPOINT (-50.0..125.0)\r\n"));
    } else {
        out_P(PSTR("Enter HYSTERESIS (0.1..10.0)\r\n"));
    }
}

static void print_help(void)
{
    out_P(PSTR("Thermostat v1.1\r\n"
               "Enter=state S=setpoint H=hysteresis F=force\r\n"
               "https://github.com/DamirKh/tumb/tree/main/digispark_thermostat\r\n"));
}

/* ------------------------------ SSR control ------------------------------ */

static void ssr_set(uint8_t on)
{
    ssr_state = on ? 1 : 0;
    if (ssr_state) PORTB |= OUT_BIT;
    else           PORTB &= (uint8_t)~OUT_BIT;
}

static void thermostat_update(void)
{
    if (force_on) {
        ssr_set(1);
        return;
    }
    if (sensor_error || !temp_valid) {
        ssr_set(0);
        return;
    }
    int16_t low  = setpoint_dC - (int16_t)hyst_dC;
    int16_t high = setpoint_dC + (int16_t)hyst_dC;
    if (last_temp_dC <= low) ssr_set(1);
    else if (last_temp_dC >= high) ssr_set(0);
}

/* ------------------------------- EEPROM ---------------------------------- */

static void settings_load(void)
{
    uint8_t  m0 = eeprom_read_byte((const uint8_t *)0);
    uint8_t  m1 = eeprom_read_byte((const uint8_t *)1);
    int16_t  sp;
    uint16_t hy;
    eeprom_read_block(&sp, (const void *)2, sizeof(sp));
    eeprom_read_block(&hy, (const void *)4, sizeof(hy));

    if (m0 == EEPROM_MAGIC_0 && m1 == EEPROM_MAGIC_1 &&
        sp >= MIN_SP_DC && sp <= MAX_SP_DC &&
        hy >= MIN_HYST_DC && hy <= MAX_HYST_DC) {
        setpoint_dC = sp;
        hyst_dC = hy;
    } else {
        setpoint_dC = DEFAULT_SP_DC;
        hyst_dC = DEFAULT_HYST_DC;
        eeprom_update_byte((uint8_t *)0, EEPROM_MAGIC_0);
        eeprom_update_byte((uint8_t *)1, EEPROM_MAGIC_1);
        eeprom_update_block(&setpoint_dC, (void *)2, sizeof(setpoint_dC));
        eeprom_update_block(&hyst_dC, (void *)4, sizeof(hyst_dC));
    }
}

static void settings_save(void)
{
    eeprom_update_byte((uint8_t *)0, EEPROM_MAGIC_0);
    eeprom_update_byte((uint8_t *)1, EEPROM_MAGIC_1);
    eeprom_update_block(&setpoint_dC, (void *)2, sizeof(setpoint_dC));
    eeprom_update_block(&hyst_dC, (void *)4, sizeof(hyst_dC));
}

/* ------------------------------- 1-Wire ---------------------------------- */

static inline void ow_low(void)
{
    OW_PORT &= (uint8_t)~OW_BIT;
    OW_DDR  |= OW_BIT;
}

static inline void ow_release(void)
{
    OW_DDR  &= (uint8_t)~OW_BIT;
    OW_PORT |= OW_BIT;
}

static uint8_t ow_reset(void)
{
    uint8_t present = 0;
    uint8_t i;

    ow_low();
    _delay_us(480);
    ow_release();
    _delay_us(40);
    for (i = 0; i < 60; i++) {
        if (!(OW_PINR & OW_BIT)) {
            present = 1;
            break;
        }
        _delay_us(2);
    }
    _delay_us(410);
    return present;
}

static void ow_write_bit(uint8_t b)
{
    ow_low();
    if (b) {
        _delay_us(6);
        ow_release();
        _delay_us(64);
    } else {
        _delay_us(60);
        ow_release();
        _delay_us(4);
    }
}

static uint8_t ow_read_bit(void)
{
    uint8_t b;
    ow_low();
    _delay_us(2);
    ow_release();
    _delay_us(9);
    b = (OW_PINR & OW_BIT) ? 1 : 0;
    _delay_us(55);
    return b;
}

static void ow_write_byte(uint8_t b)
{
    uint8_t i;
    for (i = 0; i < 8; i++) {
        ow_write_bit(b & 1);
        b >>= 1;
    }
}

static uint8_t ow_read_byte(void)
{
    uint8_t b = 0;
    uint8_t i;
    for (i = 0; i < 8; i++) {
        b >>= 1;
        if (ow_read_bit()) b |= 0x80;
    }
    return b;
}

static uint8_t ow_crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0;
    uint8_t i;
    while (len--) {
        uint8_t in = *data++;
        for (i = 0; i < 8; i++) {
            uint8_t mix = (crc ^ in) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
            in >>= 1;
        }
    }
    return crc;
}

static uint8_t ds_start_convert(void)
{
    if (!ow_reset()) return 0;
    ow_write_byte(0xCC);
    ow_write_byte(0x44);
    return 1;
}

static int16_t ds_read_raw(void)
{
    uint8_t sp[9];
    uint8_t attempt, i;

    for (attempt = 0; attempt < 4; attempt++) {
        if (!ow_reset()) continue;
        ow_write_byte(0xCC);
        ow_write_byte(0xBE);
        for (i = 0; i < 9; i++) {
            sp[i] = ow_read_byte();
        }
        if (ow_crc8(sp, 8) == sp[8]) {
            return (int16_t)((uint16_t)sp[0] | ((uint16_t)sp[1] << 8));
        }
    }
    return INT16_MIN;
}

/* --------------------------- Console input ------------------------------- */

static uint8_t parse_tenths(const char *s, int16_t *out)
{
    uint8_t neg = 0;
    int32_t v = 0;
    int16_t frac = 0;
    uint8_t nd = 0;

    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;

    if (*s < '0' || *s > '9') return 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        if (v > 3000) return 0;
        s++;
    }
    v *= 10;

    if (*s == '.' || *s == ',') {
        s++;
        while (*s >= '0' && *s <= '9') {
            if (nd == 0) frac = (int16_t)(*s - '0');
            else if (nd == 1 && *s >= '5') frac++;
            nd++;
            s++;
        }
        if (nd == 0) return 0;
        v += frac;
    }
    if (*s != 0) return 0;
    if (neg) v = -v;
    if (v < -32768 || v > 32767) return 0;
    *out = (int16_t)v;
    return 1;
}

static void handle_enter(void)
{
    if (mode == MODE_IDLE) {
        print_status();
        return;
    }
    if (line_len == 0) {
        print_prompt();
        return;
    }

    line_buf[line_len] = 0;
    out_P(PSTR("\r\n"));

    int16_t v;
    if (!parse_tenths(line_buf, &v)) {
        out_P(PSTR("ERR\r\n"));
        mode = MODE_IDLE;
        print_status();
        return;
    }

    if (mode == MODE_SET) {
        if (v < MIN_SP_DC || v > MAX_SP_DC) {
            out_P(PSTR("ERR\r\n"));
            mode = MODE_IDLE;
            print_status();
            return;
        }
        setpoint_dC = v;
    } else {
        if (v < MIN_HYST_DC || v > MAX_HYST_DC) {
            out_P(PSTR("ERR\r\n"));
            mode = MODE_IDLE;
            print_status();
            return;
        }
        hyst_dC = (uint16_t)v;
    }

    mode = MODE_IDLE;
    settings_save();
    thermostat_update();
    print_status();
}

static void handle_byte(char c)
{
    if (c == '\r') {
        last_cr = 1;
        handle_enter();
        return;
    }
    if (c == '\n') {
        if (last_cr) {
            last_cr = 0;
            return;
        }
        handle_enter();
        return;
    }
    last_cr = 0;

    if (mode == MODE_IDLE) {
        if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
        if (c == 'S') {
            mode = MODE_SET;
            line_len = 0;
            print_prompt();
        } else if (c == 'H') {
            mode = MODE_HYST;
            line_len = 0;
            print_prompt();
        } else if (c == 'F') {
            force_on ^= 1;
            thermostat_update();
            print_status();
        } else if (c == '?') {
            print_help();
        }
    } else {
        if (c == 8 || c == 127) {
            if (line_len > 0) {
                line_len--;
                out_P(PSTR("\b \b"));
            }
        } else if ((c >= '0' && c <= '9') || c == '.' || c == ',' ||
                   c == '-' || c == '+') {
            if (line_len < sizeof(line_buf) - 1) {
                line_buf[line_len++] = c;
                SerialUSB.write((uint8_t)c);
            }
        }
    }
}

static void serial_poll(void)
{
    while (SerialUSB.available() > 0) {
        handle_byte((char)SerialUSB.read());
    }
}

/* ------------------------------- Arduino --------------------------------- */

void setup()
{
    PORTB &= (uint8_t)~OUT_BIT;
    DDRB  |= OUT_BIT;

    /* 1-Wire bus idle high with internal pull-up enabled (weak, ~20-50 kOhm;
     * an external 4.7 kOhm pull-up to VCC is still required by DS18B20). */
    PORTB |= OW_BIT;
    DDRB  &= (uint8_t)~OW_BIT;

    settings_load();
    SerialUSB.begin();
    print_status();
}

void loop()
{
    serial_poll();

    uint32_t now = millis();

    if (!converting) {
        if ((int32_t)(now - next_attempt_ms) >= 0) {
            if (ds_start_convert()) {
                conv_start_ms = millis();
                converting = 1;
            } else {
                if (error_count < 3) error_count++;
                if (error_count >= 3) sensor_error = 1;
                thermostat_update();
                next_attempt_ms = millis() + 1000UL;
            }
        }
    } else if ((uint32_t)(now - conv_start_ms) >= 1000UL) {
        int16_t raw = ds_read_raw();
        if (raw != INT16_MIN && raw != DS18B20_POWERON_RAW) {
            last_temp_dC = (int16_t)(((int32_t)raw * 10) / 16);
            temp_valid = 1;
            sensor_error = 0;
            error_count = 0;
        } else {
            /* Sensor error or power-on 85.0 C: do not accept the reading.
             * Restart conversion on the next loop; after 3 failures in a row
             * report T=ERR and switch SSR off (fail-safe). */
            if (error_count < 3) error_count++;
            if (error_count >= 3) sensor_error = 1;
        }
        converting = 0;
        next_attempt_ms = millis();
        thermostat_update();
    }
}
