#ifndef ZEFITE_VIDEO_DESKTOP_SESSION_H
#define ZEFITE_VIDEO_DESKTOP_SESSION_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/framebuffer.h"
#include "zefite/drivers/vinput.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/video/compositor_service.h"
#include "zefite/video/app_launch.h"
#include "zefite/video/shell.h"
#include "zefite/video/lockscreen.h"

/*
 * Integrated Live Desktop Session Coordinator
 *
 * Binds the hardware/backbuffer framebuffer device (fb0) to the compositor,
 * input pipeline, desktop shell, application launcher, and lockscreen state.
 */
typedef struct desktop_session {
    fb_device_t          *fb;
    input_pipeline_t     input_pipe;
    compositor_t         comp;
    compositor_service_t comp_svc;
    app_launcher_t       launcher;
    desktop_shell_t      shell;
    lockscreen_t         lockscreen;
    uint32_t             welcome_win_id;
    uint64_t             frames_rendered;
    bool                 initialized;
} desktop_session_t;

/* Lifecycle & Presentation */
int  desktop_session_init(desktop_session_t *session, fb_device_t *fb, const char *status_line);
int  desktop_session_render_frame(desktop_session_t *session);
int  desktop_session_poll_input(desktop_session_t *session, vinput_device_t *kbd, vinput_device_t *mouse);
int  desktop_session_lock(desktop_session_t *session);
int  desktop_session_unlock(desktop_session_t *session);
void desktop_session_destroy(desktop_session_t *session);

#endif /* ZEFITE_VIDEO_DESKTOP_SESSION_H */
