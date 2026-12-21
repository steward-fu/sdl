// LGPL-2.1 License
// (C) 2026 Steward Fu <steward.fu@gmail.com>

#include "SDL_config.h"

#if SDL_VIDEO_DRIVER_SFOS

#ifndef __XT897_VIDEO_H__
#define __XT897_VIDEO_H__

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <errno.h>
#include <syscall.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <linux/input.h>

#include <wayland-client.h>
#include <wayland-egl.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include "../SDL_sysvideo.h"

#define _THIS SDL_VideoDevice *this

#define DEBUG       0
#define MAX_PATH    255

#define LCD_W       540
#define LCD_H       960
#define DEV_PATH    "/dev/input/event1"

typedef enum {
    FILTER_PIXEL = 0,
    FILTER_BLUR
} xt897_filter_t;

typedef struct {
    struct wl_shell *shell;
    struct wl_region *region;
    struct wl_display *display;
    struct wl_surface *surface;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shell_surface *shell_surface;

    struct {
        struct wl_egl_window *window;

        EGLConfig config;
        EGLContext context;
        EGLDisplay display;
        EGLSurface surface;

        GLuint tex;
        GLuint program;

        GLint pos;
        GLint coord;
        GLint screen;
        GLint sampler;
    } egl;
    
    struct {
        int w;
        int h;
        int bpp;
        int size;
    } info;

    struct {
        volatile int running;
        pthread_t id[3];
    } thread;

    pthread_mutex_t lock;
    pthread_cond_t frame_cond;
    pthread_cond_t done_cond;

    volatile int change_shader;
    char shader_name[32];
    volatile int disp_ready;
    volatile int draw_ready;

    int back;
    int ready;
    int front;
    int new_frame;
    unsigned int submit_seq;
    unsigned int done_seq;

    int aspect;
    int swap_color;
    int wait_vsync;

    void* pixels[3];
    GLfloat vertices[20];

    xt897_filter_t filter;
} xt897_wayland_t;

#endif

#endif

