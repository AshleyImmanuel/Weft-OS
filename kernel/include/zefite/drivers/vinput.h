#ifndef ZEFITE_DRIVERS_VINPUT_H
#define ZEFITE_DRIVERS_VINPUT_H

#include "zefite/device.h"
#include "zefite/input.h"

/* Virtual Input Device Types */
typedef enum vinput_type {
    VINPUT_TYPE_KEYBOARD = 1,
    VINPUT_TYPE_MOUSE    = 2,
    VINPUT_TYPE_TABLET   = 3
} vinput_type_t;

/* Fault Injection Modes */
typedef enum vinput_fault {
    VINPUT_FAULT_NONE       = 0,
    VINPUT_FAULT_DISCONNECT = 1,
    VINPUT_FAULT_IO_ERROR   = 2,
    VINPUT_FAULT_CORRUPT    = 3,
    VINPUT_FAULT_OVERFLOW   = 4
} vinput_fault_t;

/* Virtual Input IOCTL Commands */
#define VINPUT_IOCTL_GET_TYPE           0x4901
#define VINPUT_IOCTL_GET_QUEUE_COUNT    0x4902
#define VINPUT_IOCTL_GET_DROPPED_COUNT  0x4903
#define VINPUT_IOCTL_CLEAR_QUEUE        0x4904
#define VINPUT_IOCTL_SET_FAULT          0x4905
#define VINPUT_IOCTL_DISCONNECT         0x4906
#define VINPUT_IOCTL_RECONNECT          0x4907

/* Virtual Input Device Structure */
typedef struct vinput_device {
    device_t base;               /* Base device representation (dev_class = DEV_CLASS_INPUT) */
    vinput_type_t input_type;    /* Keyboard, mouse, or tablet */
    vinput_fault_t fault_mode;   /* Simulated hardware fault mode */
    input_queue_t queue;         /* FIFO event buffer */
    uint64_t events_injected;    /* Total count of injected events */
    uint64_t events_read;        /* Total count of successfully read events */
    bool is_connected;           /* True if online/plugged in */
    uint32_t mouse_buttons_down; /* Active button bitmask */
    int32_t current_abs_x;       /* Current absolute X (tablet) */
    int32_t current_abs_y;       /* Current absolute Y (tablet) */
} vinput_device_t;

/* Driver Lifecycle */
int vinput_device_create(vinput_device_t* dev, const char* name, vinput_type_t type, uint32_t flags);
int vinput_device_destroy(vinput_device_t* dev);
const device_ops_t* vinput_get_ops(void);

/* Event Injection Helpers */
int vinput_inject_event(vinput_device_t* dev, const input_event_t* ev);
int vinput_inject_key(vinput_device_t* dev, uint16_t keycode, int32_t state);
int vinput_inject_mouse_motion(vinput_device_t* dev, int32_t dx, int32_t dy, int32_t wheel);
int vinput_inject_mouse_button(vinput_device_t* dev, uint16_t button, int32_t state);
int vinput_poll_event(vinput_device_t* dev, input_event_t* out_ev);

/* Disconnect & Reconnect Lifecycle */
int vinput_disconnect(vinput_device_t* dev);
int vinput_reconnect(vinput_device_t* dev);
void vinput_set_fault(vinput_device_t* dev, vinput_fault_t fault);

/* Hardware Protocol Translation (PS/2 Set 1/2 Scancodes & Standard 3-byte Mouse) */
int ps2_decode_scancode(uint8_t scancode, bool* in_ext, input_event_t* out_ev);
int ps2_decode_mouse_packet(const uint8_t packet[3], input_event_t out_events[4], size_t* num_events);

#endif /* ZEFITE_DRIVERS_VINPUT_H */
