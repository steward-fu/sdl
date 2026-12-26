// LGPL-2.1 License
// (C) 2026 Steward Fu <steward.fu@gmail.com>

#include "SDL_config.h"

#if SDL_VIDEO_DRIVER_PANDORA

#ifndef __PANDORA_VIDEO_H__
#define __PANDORA_VIDEO_H__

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

#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include "../SDL_sysvideo.h"

#define _THIS SDL_VideoDevice *this

#define DEBUG       0
#define MAX_PATH    255

#define LCD_W       800
#define LCD_H       480
#define DEV0_PATH   "/dev/input/event0"
#define DEV1_PATH   "/dev/input/event4"

typedef enum {
    FILTER_PIXEL = 0,
    FILTER_BLUR
} pandora_filter_t;

typedef struct {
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
    
    struct {
        int w;
        int h;
        int bpp;
        int size;
    } info;

    struct {
        volatile int running;
        pthread_t id[2];
    } thread;

    pthread_mutex_t lock;
    pthread_cond_t frame_cond;
    pthread_cond_t done_cond;

    int draw_ready;
    volatile int change_shader;
    char shader_name[32];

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

    pandora_filter_t filter;
} pandora_egl_t;

#endif

#endif

