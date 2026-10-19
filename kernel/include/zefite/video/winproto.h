#ifndef ZEFITE_VIDEO_WINPROTO_H
#define ZEFITE_VIDEO_WINPROTO_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/ipc.h"

#ifndef EPROTO
#define EPROTO 71 /* Protocol error */
#endif

/* Protocol Version */
#define WINPROTO_VERSION 1

/* Request Opcodes (Client -> Server) */
#define WINPROTO_REQ_CREATE_WINDOW   0x0001
#define WINPROTO_REQ_DESTROY_WINDOW  0x0002
#define WINPROTO_REQ_SET_TITLE       0x0003
#define WINPROTO_REQ_MOVE_WINDOW     0x0004
#define WINPROTO_REQ_RESIZE_WINDOW   0x0005
#define WINPROTO_REQ_COMMIT_DAMAGE   0x0006
#define WINPROTO_REQ_SET_VISIBILITY  0x0007
#define WINPROTO_REQ_MINIMIZE        0x0008
#define WINPROTO_REQ_MAXIMIZE        0x0009
#define WINPROTO_REQ_RESTORE         0x000A

/* Response Opcodes (Server -> Client) */
#define WINPROTO_RESP_CREATE_WINDOW  0x8001
#define WINPROTO_RESP_STATUS         0x8002
#define WINPROTO_RESP_RESIZE         0x8003

/* Event Opcodes (Server -> Client) */
#define WINPROTO_EVENT_UI            0x9001
#define WINPROTO_EVENT_CONFIGURE     0x9002
#define WINPROTO_EVENT_CLOSE_REQ     0x9003

/* Standard Protocol Header */
typedef struct winproto_hdr {
    uint16_t opcode;
    uint16_t seq;
    uint32_t window_id;
    int32_t  status;
} winproto_hdr_t;

/* Request Payloads */
typedef struct winproto_req_create {
    winproto_hdr_t hdr;
    char     title[WINDOW_TITLE_MAX_LEN];
    int32_t  x;
    int32_t  y;
    int32_t  width;
    int32_t  height;
    uint32_t flags;
} winproto_req_create_t;

typedef struct winproto_req_destroy {
    winproto_hdr_t hdr;
} winproto_req_destroy_t;

typedef struct winproto_req_title {
    winproto_hdr_t hdr;
    char     title[WINDOW_TITLE_MAX_LEN];
} winproto_req_title_t;

typedef struct winproto_req_move {
    winproto_hdr_t hdr;
    int32_t  new_x;
    int32_t  new_y;
} winproto_req_move_t;

typedef struct winproto_req_resize {
    winproto_hdr_t hdr;
    int32_t  new_width;
    int32_t  new_height;
} winproto_req_resize_t;

typedef struct winproto_req_damage {
    winproto_hdr_t hdr;
    rect_t   damage;
} winproto_req_damage_t;

typedef struct winproto_req_visibility {
    winproto_hdr_t hdr;
    bool     visible;
} winproto_req_visibility_t;

/* Response Payloads */
typedef struct winproto_resp_create {
    winproto_hdr_t hdr;
    rect_t   bounds;
    rect_t   client_bounds;
    pixel_format_t format;
    uint32_t client_pitch;
} winproto_resp_create_t;

typedef struct winproto_resp_resize {
    winproto_hdr_t hdr;
    rect_t   bounds;
    rect_t   client_bounds;
} winproto_resp_resize_t;

typedef struct winproto_resp_status {
    winproto_hdr_t hdr;
} winproto_resp_status_t;

/* Event Payloads */
typedef struct winproto_event_ui {
    winproto_hdr_t hdr;
    ui_event_t event;
} winproto_event_ui_t;

typedef struct winproto_event_configure {
    winproto_hdr_t hdr;
    rect_t   bounds;
    rect_t   client_bounds;
    uint32_t flags;
} winproto_event_configure_t;

typedef struct winproto_event_close {
    winproto_hdr_t hdr;
} winproto_event_close_t;

#endif /* ZEFITE_VIDEO_WINPROTO_H */
