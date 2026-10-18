#ifndef ZEFITE_DRIVERS_INPUT_H
#define ZEFITE_DRIVERS_INPUT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

/* Input Event Types */
#define INPUT_EV_NONE       0x0000
#define INPUT_EV_KEY        0x0001 /* Keyboard or button event */
#define INPUT_EV_REL        0x0002 /* Relative pointer movement (mouse) */
#define INPUT_EV_ABS        0x0003 /* Absolute pointer position (touch/tablet) */
#define INPUT_EV_STATUS     0x0004 /* Hardware status / connect / disconnect */
#define INPUT_EV_SYNC       0x0005 /* Event synchronization batch marker */

/* Key / Button States */
#define KEY_STATE_RELEASE   0
#define KEY_STATE_PRESS     1
#define KEY_STATE_REPEAT    2

/* Standard Hardware-Agnostic Key Codes */
#define KEY_RESERVED        0
#define KEY_ESC             1
#define KEY_1               2
#define KEY_2               3
#define KEY_3               4
#define KEY_4               5
#define KEY_5               6
#define KEY_6               7
#define KEY_7               8
#define KEY_8               9
#define KEY_9               10
#define KEY_0               11
#define KEY_MINUS           12
#define KEY_EQUAL           13
#define KEY_BACKSPACE       14
#define KEY_TAB             15
#define KEY_Q               16
#define KEY_W               17
#define KEY_E               18
#define KEY_R               19
#define KEY_T               20
#define KEY_Y               21
#define KEY_U               22
#define KEY_I               23
#define KEY_O               24
#define KEY_P               25
#define KEY_LEFTBRACE       26
#define KEY_RIGHTBRACE      27
#define KEY_ENTER           28
#define KEY_LEFTCTRL        29
#define KEY_A               30
#define KEY_S               31
#define KEY_D               32
#define KEY_F               33
#define KEY_G               34
#define KEY_H               35
#define KEY_J               36
#define KEY_K               37
#define KEY_L               38
#define KEY_SEMICOLON       39
#define KEY_APOSTROPHE      40
#define KEY_GRAVE           41
#define KEY_LEFTSHIFT       42
#define KEY_BACKSLASH       43
#define KEY_Z               44
#define KEY_X               45
#define KEY_C               46
#define KEY_V               47
#define KEY_B               48
#define KEY_N               49
#define KEY_M               50
#define KEY_COMMA           51
#define KEY_DOT             52
#define KEY_SLASH           53
#define KEY_RIGHTSHIFT      54
#define KEY_KPASTERISK      55
#define KEY_LEFTALT         56
#define KEY_SPACE           57
#define KEY_CAPSLOCK        58
#define KEY_F1              59
#define KEY_F2              60
#define KEY_F3              61
#define KEY_F4              62
#define KEY_F5              63
#define KEY_F6              64
#define KEY_F7              65
#define KEY_F8              66
#define KEY_F9              67
#define KEY_F10             68
#define KEY_NUMLOCK         69
#define KEY_SCROLLLOCK      70
#define KEY_F11             87
#define KEY_F12             88
#define KEY_RIGHTCTRL       97
#define KEY_RIGHTALT        100
#define KEY_HOME            102
#define KEY_UP              103
#define KEY_PAGEUP          104
#define KEY_LEFT            105
#define KEY_RIGHT           106
#define KEY_END             107
#define KEY_DOWN            108
#define KEY_PAGEDOWN        109
#define KEY_INSERT          110
#define KEY_DELETE          111
#define KEY_LEFTMETA        125 /* Super / Windows / Command key */
#define KEY_RIGHTMETA       126

/* Relative Axes (INPUT_EV_REL) */
#define REL_X               0x0000 /* Relative horizontal movement */
#define REL_Y               0x0001 /* Relative vertical movement */
#define REL_WHEEL           0x0008 /* Vertical scroll wheel */
#define REL_HWHEEL          0x0006 /* Horizontal scroll wheel */

/* Absolute Axes (INPUT_EV_ABS) */
#define ABS_X               0x0000 /* Absolute X coordinate */
#define ABS_Y               0x0001 /* Absolute Y coordinate */
#define ABS_PRESSURE        0x0018 /* Touch / stylus pressure */

/* Mouse Buttons (INPUT_EV_KEY) */
#define BTN_MOUSE           0x0110
#define BTN_LEFT            0x0110
#define BTN_RIGHT           0x0111
#define BTN_MIDDLE          0x0112
#define BTN_SIDE            0x0113
#define BTN_EXTRA           0x0114

/* Status / Lifecycle Codes (INPUT_EV_STATUS) */
#define STATUS_DISCONNECT   0x0001
#define STATUS_RECONNECT    0x0002
#define STATUS_OVERFLOW     0x0003
#define STATUS_ERROR        0x0004

/* Canonical Input Event Record (24 bytes, 8-byte aligned) */
typedef struct input_event {
    uint64_t timestamp_ms;
    uint16_t type;       /* INPUT_EV_* */
    uint16_t code;       /* KEY_*, REL_*, ABS_*, or STATUS_* */
    int32_t value;       /* Press/release state, delta, or coordinate */
    uint32_t flags;      /* Modifier or status flags */
} input_event_t;

/* Modifier Flags */
#define MOD_FLAG_NONE       0x00000000
#define MOD_FLAG_SHIFT      0x00000001
#define MOD_FLAG_CTRL       0x00000002
#define MOD_FLAG_ALT        0x00000004
#define MOD_FLAG_META       0x00000008
#define MOD_FLAG_CAPS       0x00000010
#define MOD_FLAG_NUM        0x00000020

/* Bounded FIFO Ring Buffer Capacity */
#define INPUT_QUEUE_CAPACITY 64

/* Thread-safe and Interrupt-safe Input Ring Buffer */
typedef struct input_queue {
    input_event_t events[INPUT_QUEUE_CAPACITY];
    size_t head;
    size_t tail;
    size_t count;
    size_t dropped_count;
    spinlock_t lock;
    bool overflow_flag;
} input_queue_t;

/* Queue Lifecycle and Operations */
void input_queue_init(input_queue_t* q);
int input_queue_push(input_queue_t* q, const input_event_t* ev);
int input_queue_pop(input_queue_t* q, input_event_t* out_ev);
int input_queue_peek(input_queue_t* q, input_event_t* out_ev);
size_t input_queue_count(input_queue_t* q);
size_t input_queue_dropped(input_queue_t* q);
void input_queue_clear(input_queue_t* q);
bool input_queue_is_empty(input_queue_t* q);
bool input_queue_is_full(input_queue_t* q);

#endif /* ZEFITE_DRIVERS_INPUT_H */
