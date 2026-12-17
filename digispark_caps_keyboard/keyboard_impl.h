/*
 * Digispark / ATtiny85: USB HID keyboard with Caps Lock LED.
 *
 * The onboard LED follows the Caps Lock LED state sent by the host in the
 * HID keyboard OUTPUT report (bit 1 of the LED bitmap).
 *
 * Requires the VUSB library installed in ~/Arduino/libraries/VUSB.
 * Board clock: 16.5 MHz (Digispark bootloader/micronucleus).
 *
 * LED pin:
 *   Digispark Model A / Pro : P1 (PB1)  -> LED_PIN 1 (default)
 *   Digispark Model B       : P0 (PB0)  -> change to 0
 */

#include <Arduino.h>
#include <avr/pgmspace.h>
#include <avr/interrupt.h>
#include <util/delay.h>
#include <usbdrv.h>

#ifndef LED_PIN
#define LED_PIN 1
#endif

#define CAPS_LOCK_BIT 0x02

static uchar keyboard_report[8];  // modifiers, reserved, 6 keycodes
static uchar led_state = 0;       // HID LED bitmap: bit1 = Caps Lock
static uchar idle_rate = 0;
static uchar protocol = 1;        // 1 = report protocol, 0 = boot protocol

#define LED_SET(on) do { \
    if (on) PORTB |= (1 << LED_PIN); \
    else    PORTB &= ~(1 << LED_PIN); \
} while (0)

/* Standard HID boot keyboard report descriptor with an LED output report. */
const PROGMEM char usbHidReportDescriptor[63] = {
    0x05, 0x01,        // USAGE_PAGE (Generic Desktop)
    0x09, 0x06,        // USAGE (Keyboard)
    0xA1, 0x01,        // COLLECTION (Application)
    0x05, 0x07,        //   USAGE_PAGE (Keyboard)
    0x19, 0xE0,        //   USAGE_MINIMUM (Keyboard LeftControl)
    0x29, 0xE7,        //   USAGE_MAXIMUM (Keyboard Right GUI)
    0x15, 0x00,        //   LOGICAL_MINIMUM (0)
    0x25, 0x01,        //   LOGICAL_MAXIMUM (1)
    0x75, 0x01,        //   REPORT_SIZE (1)
    0x95, 0x08,        //   REPORT_COUNT (8)
    0x81, 0x02,        //   INPUT (Data,Var,Abs) - modifier bits
    0x95, 0x01,        //   REPORT_COUNT (1)
    0x75, 0x08,        //   REPORT_SIZE (8)
    0x81, 0x01,        //   INPUT (Const) - reserved byte
    0x95, 0x05,        //   REPORT_COUNT (5)
    0x75, 0x01,        //   REPORT_SIZE (1)
    0x05, 0x08,        //   USAGE_PAGE (LEDs)
    0x19, 0x01,        //   USAGE_MINIMUM (Num Lock)
    0x29, 0x05,        //   USAGE_MAXIMUM (Kana)
    0x91, 0x02,        //   OUTPUT (Data,Var,Abs) - LED bits
    0x95, 0x01,        //   REPORT_COUNT (1)
    0x75, 0x03,        //   REPORT_SIZE (3)
    0x91, 0x01,        //   OUTPUT (Const) - LED padding
    0x95, 0x06,        //   REPORT_COUNT (6)
    0x75, 0x08,        //   REPORT_SIZE (8)
    0x15, 0x00,        //   LOGICAL_MINIMUM (0)
    0x25, 0x65,        //   LOGICAL_MAXIMUM (101)
    0x05, 0x07,        //   USAGE_PAGE (Keyboard)
    0x19, 0x00,        //   USAGE_MINIMUM (Reserved)
    0x29, 0x65,        //   USAGE_MAXIMUM (Keyboard Application)
    0x81, 0x00,        //   INPUT (Data,Ary,Abs) - key array
    0xC0               // END_COLLECTION
};

extern "C" usbMsgLen_t usbFunctionSetup(uchar data[8])
{
    usbRequest_t *rq = (usbRequest_t *)(void *)data;

    if ((rq->bmRequestType & USBRQ_TYPE_MASK) == USBRQ_TYPE_CLASS) {
        if (rq->bRequest == USBRQ_HID_GET_REPORT) {
            // wValue high byte is the report type: 1 = input, 2 = output
            if (rq->wValue.bytes[1] == 2) {
                usbMsgPtr = &led_state;
                return 1;
            }
            usbMsgPtr = keyboard_report;
            return sizeof(keyboard_report);
        } else if (rq->bRequest == USBRQ_HID_SET_REPORT) {
            // Host sends the LED bitmap here (data stage via usbFunctionWrite)
            if (rq->wValue.bytes[1] == 2) {
                return USB_NO_MSG;
            }
            return 0;
        } else if (rq->bRequest == USBRQ_HID_GET_IDLE) {
            usbMsgPtr = &idle_rate;
            return 1;
        } else if (rq->bRequest == USBRQ_HID_SET_IDLE) {
            idle_rate = rq->wValue.bytes[1];
            return 0;
        } else if (rq->bRequest == USBRQ_HID_GET_PROTOCOL) {
            usbMsgPtr = &protocol;
            return 1;
        } else if (rq->bRequest == USBRQ_HID_SET_PROTOCOL) {
            protocol = rq->wValue.bytes[0];
            return 0;
        }
    }
    return 0;
}

extern "C" uchar usbFunctionWrite(uchar *data, uchar len)
{
    if (len >= 1) {
        led_state = data[0];
        LED_SET((led_state & CAPS_LOCK_BIT) != 0);
    }
    return 1;  // all data received
}

void setup()
{
    DDRB |= (1 << LED_PIN);
    LED_SET(0);

    // Make sure the LED state is cleared on enumeration.
    memset(keyboard_report, 0, sizeof(keyboard_report));

    usbDeviceDisconnect();
    _delay_ms(250);
    usbDeviceConnect();

    usbInit();
    sei();

    usbSetInterrupt(keyboard_report, sizeof(keyboard_report));
}

void loop()
{
    usbPoll();

    if (usbInterruptIsReady()) {
        usbSetInterrupt(keyboard_report, sizeof(keyboard_report));
    }
}
