#ifndef ZEFITE_DRIVERS_PS2_H
#define ZEFITE_DRIVERS_PS2_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/vinput.h"

/* i8042 PS/2 Controller I/O Ports */
#define PS2_PORT_DATA         0x60
#define PS2_PORT_STATUS       0x64
#define PS2_PORT_CMD          0x64

/* i8042 Status Register Flags */
#define PS2_STATUS_OBF        0x01 /* Output buffer full (data ready to read) */
#define PS2_STATUS_IBF        0x02 /* Input buffer full (busy, do not write) */
#define PS2_STATUS_AUX_DATA   0x20 /* Output buffer holds mouse (port 2) data */

/* i8042 Controller Commands */
#define PS2_CMD_READ_CONFIG   0x20
#define PS2_CMD_WRITE_CONFIG  0x60
#define PS2_CMD_DISABLE_PORT2 0xA7
#define PS2_CMD_ENABLE_PORT2  0xA8
#define PS2_CMD_DISABLE_PORT1 0xAD
#define PS2_CMD_ENABLE_PORT1  0xAE
#define PS2_CMD_WRITE_PORT2   0xD4

/* i8042 Configuration Byte Bits */
#define PS2_CFG_IRQ1          (1U << 0)
#define PS2_CFG_IRQ12         (1U << 1)
#define PS2_CFG_PORT1_DISABLE (1U << 4)
#define PS2_CFG_PORT2_DISABLE (1U << 5)
#define PS2_CFG_TRANSLATE     (1U << 6)

/* PS/2 Mouse Device Commands & Responses */
#define PS2_MOUSE_SET_DEFAULTS 0xF6
#define PS2_MOUSE_ENABLE       0xF4
#define PS2_ACK                0xFA

/* Hardware IRQ Assignments */
#define PS2_IRQ_KEYBOARD      1
#define PS2_IRQ_MOUSE         12

/* Injectable Port I/O Operations (Hardware or Test Mock) */
typedef struct ps2_io_ops {
    uint8_t (*read_status)(void *ctx);
    uint8_t (*read_data)(void *ctx);
    void    (*write_cmd)(void *ctx, uint8_t cmd);
    void    (*write_data)(void *ctx, uint8_t data);
    void   *ctx;
} ps2_io_ops_t;

typedef struct ps2_stats {
    uint64_t kbd_bytes_rx;
    uint64_t mouse_bytes_rx;
    uint64_t mouse_packets_rx;
    bool     initialized;
    bool     mouse_enabled;
} ps2_stats_t;

/* Controller Initialization & Teardown */
int  ps2_init(vinput_device_t *kbd_dev, vinput_device_t *mouse_dev);
int  ps2_init_with_ops(vinput_device_t *kbd_dev, vinput_device_t *mouse_dev, const ps2_io_ops_t *ops);
void ps2_reset_state(void);

/* Byte Ingestion & Polling */
int  ps2_handle_kbd_byte(uint8_t scancode);
int  ps2_handle_mouse_byte(uint8_t byte);
int  ps2_poll(void);

/* Telemetry */
void ps2_get_stats(ps2_stats_t *out_stats);

#endif /* ZEFITE_DRIVERS_PS2_H */
