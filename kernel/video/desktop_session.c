#include "zefite/video/desktop_session.h"
#include "zefite/video/font.h"
#include "zefite/kstring.h"

#define DESKTOP_WELCOME_MAX_W 540
#define DESKTOP_WELCOME_MAX_H 240
#define DESKTOP_WELCOME_MARGIN 24

static void desktop_populate_welcome_window(compositor_t *comp, uint32_t win_id, const char *status_line) {
    window_t *win = NULL;
    if (compositor_get_window(comp, win_id, &win) != 0 || !win) {
        return;
    }

    surface_t *client = &win->client_surface;
    if (!client->pixels || client->width < 32 || client->height < 32) {
        return;
    }

    color_t bg = COLOR_ARGB(0xFF, 0x0F, 0x17, 0x2A);
    color_t accent = COLOR_ARGB(0xFF, 0x38, 0xBD, 0xF8);
    color_t fg = COLOR_ARGB(0xFF, 0xF1, 0xF5, 0xF9);
    color_t muted = COLOR_ARGB(0xFF, 0x94, 0xA3, 0xB8);

    surface_clear(client, bg);

    rect_t banner = rect_make(0, 0, (int32_t)client->width, 4);
    surface_fill_rect(client, &banner, accent);

    const font_t *font = font_get_default();
    if (font) {
        rect_t header_box = rect_make(16, 16, (int32_t)client->width - 32, 24);
        surface_draw_text_box(client, &header_box, "Zefite OS x86-64 Desktop",
                              font, accent, bg, true, TEXT_ALIGN_LEFT, TEXT_WRAP_NONE, NULL);

        char body[256];
        const char *detail = (status_line && status_line[0] != '\0')
                                 ? status_line
                                 : "Kernel, VFS, Network, and Compositor online.";
        ksnprintf(body, sizeof(body),
                  "Session: Live Desktop (fb0)\nDisplay: %ux%u\nStatus: %s",
                  (unsigned int)comp->target_surface->width,
                  (unsigned int)comp->target_surface->height,
                  detail);

        rect_t body_box = rect_make(16, 48, (int32_t)client->width - 32, (int32_t)client->height - 64);
        surface_draw_text_box(client, &body_box, body,
                              font, fg, bg, true, TEXT_ALIGN_LEFT, TEXT_WRAP_WORD, NULL);

        if (client->height > 150) {
            rect_t footer_box = rect_make(16, (int32_t)client->height - 28, (int32_t)client->width - 32, 20);
            surface_draw_text_box(client, &footer_box, "Weft OS Desktop Shell Active",
                                  font, muted, bg, true, TEXT_ALIGN_LEFT, TEXT_WRAP_NONE, NULL);
        }
    }

    rect_t full_client = rect_make(0, 0, (int32_t)client->width, (int32_t)client->height);
    compositor_damage_window(comp, win_id, &full_client);
}

int desktop_session_init(desktop_session_t *session, fb_device_t *fb, const char *status_line) {
    if (!session || !fb) {
        return -EINVAL;
    }

    surface_t *draw = fb_get_draw_surface(fb);
    if (!draw || !draw->pixels || draw->width == 0 || draw->height == 0) {
        return -EINVAL;
    }

    kmemset(session, 0, sizeof(*session));
    session->fb = fb;

    int rc = input_pipeline_init(&session->input_pipe, draw->width, draw->height);
    if (rc != 0) {
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    rc = compositor_init(&session->comp, draw, &fb->damage, &session->input_pipe);
    if (rc != 0) {
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    rc = compositor_service_init(&session->comp_svc, &session->comp);
    if (rc != 0) {
        compositor_destroy(&session->comp);
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    rc = app_launcher_init(&session->launcher, &session->comp_svc);
    if (rc != 0) {
        compositor_service_destroy(&session->comp_svc);
        compositor_destroy(&session->comp);
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    rc = shell_init(&session->shell, &session->comp, &session->launcher, SHELL_PANEL_BOTTOM);
    if (rc != 0) {
        app_launcher_destroy(&session->launcher);
        compositor_service_destroy(&session->comp_svc);
        compositor_destroy(&session->comp);
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    rc = lockscreen_init(&session->lockscreen, &session->comp);
    if (rc != 0) {
        shell_destroy(&session->shell);
        app_launcher_destroy(&session->launcher);
        compositor_service_destroy(&session->comp_svc);
        compositor_destroy(&session->comp);
        kmemset(session, 0, sizeof(*session));
        return rc;
    }

    int32_t avail_w = (int32_t)draw->width - (2 * DESKTOP_WELCOME_MARGIN);
    int32_t avail_h = (int32_t)draw->height - SHELL_PANEL_HEIGHT - (2 * DESKTOP_WELCOME_MARGIN);
    if (avail_w >= 160 && avail_h >= 120) {
        int32_t win_w = (avail_w < DESKTOP_WELCOME_MAX_W) ? avail_w : DESKTOP_WELCOME_MAX_W;
        int32_t win_h = (avail_h < DESKTOP_WELCOME_MAX_H) ? avail_h : DESKTOP_WELCOME_MAX_H;
        int32_t win_x = ((int32_t)draw->width - win_w) / 2;
        int32_t win_y = (((int32_t)draw->height - SHELL_PANEL_HEIGHT) - win_h) / 2;

        if (compositor_create_window(&session->comp, "Zefite OS", win_x, win_y, win_w, win_h,
                                     WINDOW_FLAG_DECORATED, &session->welcome_win_id) == 0) {
            desktop_populate_welcome_window(&session->comp, session->welcome_win_id, status_line);
        }
    }

    rect_t full_screen = rect_make(0, 0, (int32_t)draw->width, (int32_t)draw->height);
    compositor_damage_screen(&session->comp, &full_screen);

    session->initialized = true;
    return desktop_session_render_frame(session);
}

int desktop_session_render_frame(desktop_session_t *session) {
    if (!session || !session->initialized || !session->fb) {
        return -EINVAL;
    }

    surface_t *draw = fb_get_draw_surface(session->fb);
    if (!draw || !draw->pixels) {
        return -EIO;
    }

    int rc = 0;
    if (session->lockscreen.state != LOCKSCREEN_STATE_UNLOCKED) {
        rc = lockscreen_render(&session->lockscreen, draw);
        if (rc != 0) {
            return rc;
        }
    } else {
        rc = compositor_compose(&session->comp);
        if (rc != 0) {
            return rc;
        }
        rc = shell_render(&session->shell, draw);
        if (rc != 0) {
            return rc;
        }
    }

    rc = fb_present(session->fb);
    if (rc != EOK) {
        return rc;
    }

    session->frames_rendered++;
    return EOK;
}

static void desktop_drain_vinput(input_pipeline_t *pipe, vinput_device_t *dev) {
    if (!pipe || !dev) {
        return;
    }
    input_event_t raw;
    for (int i = 0; i < 64; i++) {
        if (vinput_poll_event(dev, &raw) != EOK) {
            break;
        }
        (void)input_pipeline_process_raw_event(pipe, &raw);
    }
}

int desktop_session_poll_input(desktop_session_t *session, vinput_device_t *kbd, vinput_device_t *mouse) {
    if (!session || !session->initialized) {
        return -EINVAL;
    }

    desktop_drain_vinput(&session->input_pipe, kbd);
    desktop_drain_vinput(&session->input_pipe, mouse);

    int processed = 0;
    ui_event_t ev;
    while (processed < 64 && input_pipeline_poll_event(&session->input_pipe, &ev) == 0) {
        if (session->lockscreen.state != LOCKSCREEN_STATE_UNLOCKED) {
            if (ev.type == UI_EV_KEY_DOWN) {
                (void)lockscreen_handle_key(&session->lockscreen,
                                            (uint8_t)ev.key.keycode,
                                            (char)ev.key.codepoint);
            } else if (ev.type == UI_EV_MOUSE_MOVE ||
                       ev.type == UI_EV_MOUSE_DOWN ||
                       ev.type == UI_EV_MOUSE_UP) {
                (void)lockscreen_handle_pointer(&session->lockscreen,
                                                ev.mouse.x,
                                                ev.mouse.y,
                                                ev.mouse.buttons,
                                                ev.type == UI_EV_MOUSE_DOWN);
            }
        } else {
            (void)compositor_handle_ui_event(&session->comp, &ev);
            if (ev.type == UI_EV_MOUSE_MOVE || ev.type == UI_EV_MOUSE_DOWN) {
                (void)shell_handle_pointer_event(&session->shell,
                                                 ev.mouse.x,
                                                 ev.mouse.y,
                                                 ev.mouse.buttons,
                                                 ev.type == UI_EV_MOUSE_DOWN);
            }
        }
        processed++;
    }

    if (processed > 0) {
        int rc = desktop_session_render_frame(session);
        if (rc != EOK) {
            return rc;
        }
    }

    return processed;
}

int desktop_session_lock(desktop_session_t *session) {
    if (!session || !session->initialized) {
        return -EINVAL;
    }
    int rc = lockscreen_lock(&session->lockscreen);
    if (rc != 0) {
        return rc;
    }
    return desktop_session_render_frame(session);
}

int desktop_session_unlock(desktop_session_t *session) {
    if (!session || !session->initialized) {
        return -EINVAL;
    }
    int rc = lockscreen_unlock_manual(&session->lockscreen);
    if (rc != 0) {
        return rc;
    }
    if (session->comp.target_surface) {
        rect_t full_screen = rect_make(0, 0,
                                       (int32_t)session->comp.target_surface->width,
                                       (int32_t)session->comp.target_surface->height);
        compositor_damage_screen(&session->comp, &full_screen);
    }
    return desktop_session_render_frame(session);
}

void desktop_session_destroy(desktop_session_t *session) {
    if (!session || !session->initialized) {
        return;
    }

    lockscreen_destroy(&session->lockscreen);
    shell_destroy(&session->shell);
    app_launcher_destroy(&session->launcher);
    compositor_service_destroy(&session->comp_svc);
    compositor_destroy(&session->comp);
    kmemset(session, 0, sizeof(*session));
}
