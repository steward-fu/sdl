// LGPL-2.1 License
// (C) 2026 Steward Fu <steward.fu@gmail.com>

#include "SDL_config.h"

#if SDL_VIDEO_DRIVER_PANDORA

#include "SDL.h"
#include "SDL_error.h"
#include "SDL_video.h"
#include "SDL_mouse.h"
#include "op_video.h"
#include "op_event.h"

#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <linux/fb.h>

#ifndef FBIO_WAITFORVSYNC
#define FBIO_WAITFORVSYNC _IOW('F', 0x20, __u32)
#endif

#define FB_PATH     "/dev/fb0"

#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../../events/SDL_events_c.h"

#if DEBUG
    #define debug(...) { printf("[SDL] %s, ", __func__); printf(__VA_ARGS__); }
#else
    #define debug(...) (void)0
#endif

#define GL_BGRA 0x80E1

extern uint8_t mykey[KEY_MAX][2];

static pandora_egl_t op = { 0 };

static EGLint surf_cfg[] = {
        EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,   5,  
        EGL_GREEN_SIZE, 6,
        EGL_BLUE_SIZE,  5,  
        EGL_ALPHA_SIZE, 0,
        EGL_NONE
};

static EGLint ctx_cfg[] = {
    EGL_CONTEXT_CLIENT_VERSION, 2,
    EGL_NONE
};

static EGLint win_att[] = { 
    EGL_RENDER_BUFFER, EGL_BACK_BUFFER,
    EGL_NONE
};

static GLfloat bg_vertices[] = {
    -1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 
    -1.0f, -1.0f, 0.0f, 0.0f, 1.0f,
     1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 
     1.0f,  1.0f, 0.0f, 1.0f, 0.0f
};

static GLfloat fb_vertices[] = {
    -0.5f,  0.5f, 0.0f, 0.0f, 0.0f, 
    -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,
     0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 
     0.5f,  0.5f, 0.0f, 1.0f, 0.0f
};

static GLushort indices[] = {
    0, 1, 2, 0, 2, 3
};

static const char *def_vert_src =
    "attribute vec4 vert_tex_pos;\n"
    "attribute vec2 vert_tex_coord;\n"
    "varying vec2 frag_tex_coord;\n"

    "void main()\n"
    "{\n"
    "   gl_Position = vert_tex_pos;\n"
    "   frag_tex_coord = vert_tex_coord;\n"
    "}\n";

static const char *def_frag_src =
    "precision highp float;\n"

    "varying vec2 frag_tex_coord;\n"
    "uniform vec4 frag_screen;\n"
    "uniform sampler2D frag_tex_sampler;\n"

    "void main()\n"
    "{\n"
    "   vec3 tex = texture2D(frag_tex_sampler, frag_tex_coord).rgb;\n"
    "   gl_FragColor = vec4(tex, 1.0);\n"
    "}\n";

static const char *def_frag_lcd1x_src =
    "precision highp float;\n"

    "uniform vec4 frag_screen;\n"
    "varying vec2 frag_tex_coord;\n"
    "uniform sampler2D frag_tex_sampler;\n"

    "#define BRIGHTEN_SCANLINES 16.0\n"
    "#define BRIGHTEN_LCD 4.0\n"
    "#define PI 3.141592654\n"

    "const float NDS_SCREEN_HEIGHT = 240.0;\n"
    "const float INV_BRIGHTEN_SCANLINES_INC = 1.0 / (BRIGHTEN_SCANLINES + 1.0);\n"
    "const float INV_BRIGHTEN_LCD_INC = 1.0 / (BRIGHTEN_LCD + 1.0);\n"

    "void main()\n"
    "{\n"
    "   vec2 angle = 2.0 * PI * (((frag_tex_coord.xy * frag_screen.zw) * NDS_SCREEN_HEIGHT * frag_screen.y) - 0.25);\n"

    "   float yfactor = (BRIGHTEN_SCANLINES + sin(angle.y)) * INV_BRIGHTEN_SCANLINES_INC;\n"
    "   float xfactor = (BRIGHTEN_LCD + sin(angle.x)) * INV_BRIGHTEN_LCD_INC;\n"

    "   vec3 colour = texture2D(frag_tex_sampler, frag_tex_coord.xy).rgb;\n"
    "   colour.rgb = yfactor * xfactor * colour.rgb;\n"

    "   gl_FragColor = vec4(colour.rgb, 1.0);\n"
    "}";

static const char *def_frag_lcd3x_src =
    "precision highp float;\n"

    "uniform vec4 frag_screen;\n"
    "varying vec2 frag_tex_coord;\n"
    "uniform sampler2D frag_tex_sampler;\n"

    "#define PI 3.141592654\n"
    "#define brighten_scanlines 16.0\n"
    "#define brighten_lcd 4.0\n"

    "void main()\n"
    "{\n"
    "   vec3 res = texture2D(frag_tex_sampler, frag_tex_coord).xyz;\n"
    "   vec2 omega = PI * 2.0 * frag_screen.xy;\n"
    "   vec3 offsets = PI * vec3(0.5, 0.5 - (2.0 / 3.0), 0.5 - (4.0 / 3.0));\n"
    "   vec2 angle = frag_tex_coord * omega;\n"
    "   float yfactor = (brighten_scanlines + sin(angle.y)) / (brighten_scanlines + 1.0);\n"
    "   vec3 xfactors = (brighten_lcd + sin(angle.x + offsets)) / (brighten_lcd + 1.0);\n"
    "   vec3 color = yfactor * xfactors * res;\n"
    "   gl_FragColor = vec4(color.x, color.y, color.z, 1.0);\n"
    "}\n";

static void* input_handler(void* pParam)
{
    int i = 0;
    int opened = 0;
    struct pollfd pfd[2] = {{ 0 }};
    struct input_event ev = {{ 0 }};
    const char *path[] = { DEV0_PATH, DEV1_PATH };

    debug("%s++\n", __func__);

    for (i = 0; i < 2; i++) {
        pfd[i].fd = open(path[i], O_RDONLY | O_NONBLOCK);
        pfd[i].events = POLLIN;
        if (pfd[i].fd < 0) {
            debug("%s, failed to open %s\n", __func__, path[i]);
            continue;
        }
        opened++;
    }

    if (opened == 0) {
        return NULL;
    }

    while (op.thread.running) {
        if (poll(pfd, 2, 100) <= 0) {
            continue;
        }

        for (i = 0; i < 2; i++) {
            if (pfd[i].fd < 0) {
                continue;
            }

            if (pfd[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                debug("%s, %s disconnected\n", __func__, path[i]);
                close(pfd[i].fd);
                pfd[i].fd = -1;
                continue;
            }

            if (!(pfd[i].revents & POLLIN)) {
                continue;
            }

            while (read(pfd[i].fd, &ev, sizeof(ev)) == sizeof(ev)) {
                if ((ev.type == EV_KEY) && (ev.code < KEY_MAX) && (ev.value <= 1)) {
                    mykey[ev.code][ev.value] = 1;
                    debug("%s, dev:%d, code:%d, value:%d\n", __func__, i, ev.code, ev.value);
                }
            }
        }
    }

    for (i = 0; i < 2; i++) {
        if (pfd[i].fd >= 0) {
            close(pfd[i].fd);
        }
    }

    debug("%s--\n", __func__);
    return NULL;
}

static void egl_quit(void)
{
    glUseProgram(0);
    if (op.program) {
        glDeleteProgram(op.program);
        op.program = 0; 
    }    
    if (op.tex) {
        glDeleteTextures(1, &op.tex);
        op.tex = 0; 
    }

    eglMakeCurrent(op.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(op.display, op.surface);
    eglDestroyContext(op.display, op.context);
    eglTerminate(op.display);
}

static int change_shader_code(const char *name)
{
    int r = 0;
    GLint success = 0;
    GLint frag_shader = 0;
    GLint vert_shader = 0;
    const char *vert_src = def_vert_src;
    const char *frag_src = def_frag_src;

    debug("call %s(name=%p)\n", __func__, name);

    if (name && !strcmp(name, "LCD1X")) {
        frag_src = def_frag_lcd1x_src;
        debug("use LCD1X\n");
    }
    else if (name && !strcmp(name, "LCD3X")) {
        frag_src = def_frag_lcd3x_src;
        debug("use LCD3X\n");
    }
        frag_src = def_frag_lcd3x_src;

    do {
        vert_shader = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vert_shader, 1, (const char * const *)&vert_src, NULL);
        glCompileShader(vert_shader);
        debug("vert_shader id=%d\n", vert_shader);

        glGetShaderiv(vert_shader, GL_COMPILE_STATUS, &success);
        debug("vert_shader compile status (%s)\n", success ? "success" : "fail");
        if (!success) {
            r = -1;
            debug("failed to compile vertex shader\n");
            break;
        }

        frag_shader = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(frag_shader, 1, (const char * const *)&frag_src, NULL);
        glCompileShader(frag_shader);
        debug("frag_shader id=%d\n", frag_shader);

        glGetShaderiv(frag_shader, GL_COMPILE_STATUS, &success);
        debug("frag_shader compile status (%s)\n", success ? "success" : "fail");
        if (!success) {
            r = -1;
            debug("failed to compile fragment shader\n");
            break;
        }

        glUseProgram(0);
        if (op.program) {
            glDeleteProgram(op.program);
            if (glIsProgram(op.program)) {
                debug("opengl es program still exists\n");
            }
            else {
                debug("opengl es program deleted\n");
            }
        }

        op.program = glCreateProgram();
        glAttachShader(op.program, vert_shader);
        glAttachShader(op.program, frag_shader);
        glLinkProgram(op.program);
        glDeleteShader(vert_shader);
        glDeleteShader(frag_shader);

        glGetProgramiv(op.program, GL_LINK_STATUS, &success);
        debug("opengl es program link status (%s)\n", success ? "success" : "fail");
        if (!success) {
            r = -1;
            debug("failed to link program\n");
            break;
        }

        glUseProgram(op.program);

        op.pos = glGetAttribLocation(op.program, "vert_tex_pos");
        op.coord = glGetAttribLocation(op.program, "vert_tex_coord");
        op.screen = glGetUniformLocation(op.program, "frag_screen");
        op.sampler = glGetUniformLocation(op.program, "frag_tex_sampler");
    } while(0);

    return r;
}

static void egl_init(void)
{
    EGLint cnt = 0;
    EGLint major = 0;
    EGLint minor = 0;
    EGLConfig cfg = 0;

    op.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(op.display, &major, &minor);
    eglGetConfigs(op.display, NULL, 0, &cnt);
    eglChooseConfig(op.display, surf_cfg, &cfg, 1, &cnt);
    op.surface = eglCreateWindowSurface(op.display, cfg, 0, win_att);
    op.context = eglCreateContext(op.display, cfg, EGL_NO_CONTEXT, ctx_cfg);
    eglMakeCurrent(op.display, op.surface, op.surface, op.context);

    change_shader_code(op.shader_name);

    glGenTextures(1, &op.tex);
    glBindTexture(GL_TEXTURE_2D, op.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    if (op.filter == FILTER_PIXEL) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glViewport(0, 0, LCD_W, LCD_H);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glVertexAttribPointer(op.pos, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), bg_vertices);
    glVertexAttribPointer(op.coord, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), &bg_vertices[3]);
    glEnableVertexAttribArray(op.pos);
    glEnableVertexAttribArray(op.coord);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(op.sampler, 0);
}

static void* draw_handler(void* pParam)
{
    int tex_w = 0;
    int tex_h = 0;
    GLenum tex_fmt = 0;
    GLenum tex_type = 0;
    char shader[sizeof(op.shader_name)] = { 0 };
    GLfloat vert[20] = { 0 };
    int fb_fd = -1;
    __u32 vsync_arg = 0;

    debug("%s++\n", __func__);

    egl_init();

    if (op.wait_vsync) {
        fb_fd = open(FB_PATH, O_RDONLY);
        if (fb_fd < 0) {
            debug("failed to open %s (%s), vsync disabled\n", FB_PATH, strerror(errno));
        }
    }
    op.draw_ready = 1;

    while (1) {
        int idx = -1;
        int shader_changed = 0;
        int w = 0, h = 0, bpp = 0, swap = 0;
        unsigned int seq = 0;

        pthread_mutex_lock(&op.lock);
        while (op.thread.running && !op.change_shader && !op.new_frame) {
            pthread_cond_wait(&op.frame_cond, &op.lock);
        }
        if (!op.thread.running) {
            pthread_mutex_unlock(&op.lock);
            break;
        }

        if (op.change_shader) {
            op.change_shader = 0;
            shader_changed = 1;
            memcpy(shader, op.shader_name, sizeof(shader));
        }

        if (op.new_frame) {
            int t = op.front;

            op.front = op.ready;
            op.ready = t;
            op.new_frame = 0;

            idx = op.front;
            seq = op.submit_seq;
            w = op.info.w;
            h = op.info.h;
            bpp = op.info.bpp;
            swap = op.swap_color;
            memcpy(vert, op.vertices, sizeof(vert));
        }
        pthread_mutex_unlock(&op.lock);

        if (shader_changed) {
            change_shader_code(shader[0] ? shader : NULL);
            glEnableVertexAttribArray(op.pos);
            glEnableVertexAttribArray(op.coord);
            glUniform1i(op.sampler, 0);
        }

        if (idx < 0) {
            continue;
        }

        if ((w > 0) && (h > 0) && (bpp > 0)) {
            const GLenum fmt = (bpp == 16) ? GL_RGB : (swap ? GL_BGRA : GL_RGBA);
            const GLenum type = (bpp == 16) ? GL_UNSIGNED_SHORT_5_6_5 : GL_UNSIGNED_BYTE;

            glUniform4f(op.screen, w, h, 1.0 / w, 1.0 / h);
            glVertexAttribPointer(op.pos, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), vert);
            glVertexAttribPointer(op.coord, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), &vert[3]);

            if ((w != tex_w) || (h != tex_h) || (fmt != tex_fmt) || (type != tex_type)) {
                glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, type, NULL);
                tex_w = w;
                tex_h = h;
                tex_fmt = fmt;
                tex_type = type;
            }
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, fmt, type, op.pixels[idx]);
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, indices);
        }

        // finish rendering first, then wait for vblank, then flip,
        // so the flip lands inside the ~1.1 ms vblank (no tearing)
        glFinish();
        if (fb_fd >= 0) {
            if (ioctl(fb_fd, FBIO_WAITFORVSYNC, &vsync_arg) < 0) {
                debug("FBIO_WAITFORVSYNC failed (%s), vsync disabled\n", strerror(errno));
                close(fb_fd);
                fb_fd = -1;
            }
        }
        eglSwapBuffers(op.display, op.surface);

        // report the frame as done only after it has really been flipped
        pthread_mutex_lock(&op.lock);
        op.done_seq = seq;
        pthread_cond_broadcast(&op.done_cond);
        pthread_mutex_unlock(&op.lock);

        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    if (fb_fd >= 0) {
        close(fb_fd);
    }
    egl_quit();
    op.draw_ready = 0;
    debug("%s--\n", __func__);

    return NULL;
}

static void stop_threads(void)
{
    if (!op.thread.running) {
        return;
    }

    pthread_mutex_lock(&op.lock);
    op.thread.running = 0;
    pthread_cond_broadcast(&op.frame_cond);
    pthread_cond_broadcast(&op.done_cond);
    pthread_mutex_unlock(&op.lock);

    pthread_join(op.thread.id[0], NULL);
    pthread_join(op.thread.id[1], NULL);
}

static int available(void)
{
    debug("%s\n", __func__);

    return 1;
}

static void delete_device(SDL_VideoDevice* device)
{
    debug("%s\n", __func__);

    stop_threads();

    if (device) {
        SDL_free(device);
    }
}

static int hw_accel_blit(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect)
{
    debug("%s\n", __func__);

    return 0;
}

static int check_hw_blit(_THIS, SDL_Surface* src, SDL_Surface* dst)
{
    debug("%s\n", __func__);

    src->map->hw_blit = hw_accel_blit;
    return 1;
}

static SDL_Rect** list_modes(_THIS, SDL_PixelFormat* format, Uint32 flags)
{
    debug("%s\n", __func__);

    return (SDL_Rect**)-1;
}

static void raise_priority(void)
{
    const char *var = getenv("PANDORA_PRIORITY");
    pid_t tid = (pid_t)syscall(SYS_gettid);
    int want = -10;
    struct rlimit rl;

    if (var && (!strcmp(var, "0") || !strcmp(var, "off"))) {
        return;
    }

    if (var && !strcmp(var, "fifo")) {
        if ((getrlimit(RLIMIT_RTPRIO, &rl) == 0) && (rl.rlim_cur > 0)) {
            struct sched_param sp = { 0 };

            sp.sched_priority = (rl.rlim_cur < 5) ? (int)rl.rlim_cur : 5;
            if (sched_setscheduler(0, SCHED_FIFO, &sp) == 0) {
                debug("priority: SCHED_FIFO %d\n", sp.sched_priority);
                return;
            }
        }
        debug("priority: SCHED_FIFO not allowed (%s), using nice\n", strerror(errno));
    }
    else if (var && var[0]) {
        want = atoi(var);
        if ((want < -20) || (want > 0)) {
            want = -10;
        }
    }

    if (getrlimit(RLIMIT_NICE, &rl) == 0) {
        long lim = ((rl.rlim_cur == RLIM_INFINITY) || (rl.rlim_cur > 40)) ? 40 : (long)rl.rlim_cur;

        if (want < (20 - (int)lim)) {
            want = 20 - (int)lim;
        }
    }

    if (setpriority(PRIO_PROCESS, tid, want) == 0) {
        debug("priority: nice %d\n", want);
    }
    else {
        debug("priority: setpriority(%d) failed (%s)\n", want, strerror(errno));
    }
}

static int video_init(_THIS, SDL_PixelFormat* vformat)
{
    const char *var = NULL;

    debug("%s\n", __func__);

    memset(&op, 0, sizeof(op));
    raise_priority();

    var = getenv("PANDORA_BLUR");
    if (var && !strcmp(var, "1")) {
        op.filter = FILTER_BLUR;
    }
    else {
        op.filter = FILTER_PIXEL;
    }

    var = getenv("PANDORA_STRETCH");
    if (var && !strcmp(var, "1")) {
        op.aspect = 1;
    }
    else {
        op.aspect = 0;
    }

    var = getenv("PANDORA_VSYNC");
    if (var && !strcmp(var, "0")) {
        op.wait_vsync = 0;
    }
    else {
        op.wait_vsync = 1;
    }

    pthread_mutex_init(&op.lock, NULL);
    pthread_cond_init(&op.frame_cond, NULL);
    pthread_cond_init(&op.done_cond, NULL);

    for (int i = 0; i < 3; i++) {
        op.pixels[i] = calloc(1, LCD_W * LCD_H * 4);
    }
    op.back = 0;
    op.ready = 1;
    op.front = 2;
    memcpy(op.vertices, fb_vertices, sizeof(op.vertices));

    op.thread.running = 1;
    pthread_create(&op.thread.id[0], NULL, input_handler, NULL);
    pthread_create(&op.thread.id[1], NULL, draw_handler, NULL);
    while (op.draw_ready == 0) {
        usleep(15000);
    }

    this->info.current_w = LCD_W;
    this->info.current_h = LCD_H;
    debug("set window size as %dx%d\n", this->info.current_w, this->info.current_h);

    return 0;
}

static int change_geometry(int w, int h, int bpp)
{
    debug("call %s(w=%d, h=%d, bpp=%d)\n", __func__, w, h, bpp);

    if ((w == 0) || (h == 0) || (bpp == 0)) {
        w = 640;
        h = 480;
        bpp = 16;
    }

    op.info.w = w;
    op.info.h = h;
    op.info.bpp = bpp;
    op.info.size = op.info.w * (op.info.bpp / 8) * op.info.h;
    debug("%s, w=%d, h=%d, bpp=%d\n", __func__, op.info.w, op.info.h, op.info.bpp);

    float c0 = (float)LCD_W / op.info.w;
    float c1 = (float)LCD_H / op.info.h;
    float scale = c0 > c1 ? c1 : c0;

    if (op.aspect == 0) {
        scale = (int)scale;
    }
    if (scale <= 0) {
        scale = 1;
    }
    debug("%s, scale=%lf\n", __func__, scale);

    float y0 = ((float)(op.info.h * scale) / LCD_H);
    float x0 = ((float)(op.info.w * scale) / LCD_W);

    memcpy(op.vertices, fb_vertices, sizeof(op.vertices));
    op.vertices[0] = -x0;
    op.vertices[1] = y0;
    op.vertices[5] = -x0;
    op.vertices[6] = -y0;
    op.vertices[10] =  x0;
    op.vertices[11] = -y0;
    op.vertices[15] =  x0;
    op.vertices[16] =  y0;

    return 0;
}

static SDL_Surface* set_video_mode(_THIS, SDL_Surface* current, int w, int h, int bpp, Uint32 flags)
{
    debug(
        "call %s(w=%d, h=%d, bpp=%d, flags=0x%x, surface=%p)\n",
        __func__,
        w,
        h,
        bpp,
        flags,
        current
    );

    pthread_mutex_lock(&op.lock);
    change_geometry(w, h, bpp);
    op.new_frame = 0;
    pthread_mutex_unlock(&op.lock);

    if (!SDL_ReallocFormat(current, bpp, 0, 0, 0, 0)) {
        SDL_SetError("failed to allocate new pixel format for requested mode");
        return NULL;
    }

    current->flags = flags | SDL_PREALLOC;
    current->w = w;
    current->h = h;
    current->pitch = w * (bpp / 8);
    current->pixels = op.pixels[op.back];

    return current;
}

static int alloc_hw_surface(_THIS, SDL_Surface* surface)
{
    debug("%s\n", __func__);

    return 0;
}

static void free_hw_surface(_THIS, SDL_Surface* surface)
{
    debug("%s\n", __func__);
}

static int lock_hw_surface(_THIS, SDL_Surface* surface)
{
    return 0;
}

static void unlock_hw_surface(_THIS, SDL_Surface* surface)
{
}

static int flip_frame(SDL_Surface* surface)
{
    int submitted = -1;

    pthread_mutex_lock(&op.lock);
    if (op.thread.running && op.draw_ready && op.info.w && op.info.h && op.info.bpp) {
        unsigned int seq = 0;

        submitted = op.back;
        op.back = op.ready;
        op.ready = submitted;
        op.new_frame = 1;
        seq = ++op.submit_seq;
        surface->pixels = op.pixels[op.back];
        pthread_cond_signal(&op.frame_cond);

        if (op.wait_vsync) {
            while (op.thread.running && ((int)(op.done_seq - seq) < 0)) {
                pthread_cond_wait(&op.done_cond, &op.lock);
            }
        }
        debug("flip complete\n");
    }
    else {
        debug("invalid parameters, not flip screen\n");
    }
    pthread_mutex_unlock(&op.lock);

    return submitted;
}

static int flip_hw_surface(_THIS, SDL_Surface* surface)
{
    flip_frame(surface);
    return 0;
}

static void update_rects(_THIS, int numrects, SDL_Rect* rects)
{
    int prev = -1;
    SDL_Surface *s = this->screen;

    if (!s || (numrects <= 0)) {
        return;
    }

    prev = flip_frame(s);
    if (prev >= 0) {
        memcpy(s->pixels, op.pixels[prev], s->pitch * s->h);
    }
}

static int set_colors(_THIS, int firstcolor, int ncolors, SDL_Color* colors)
{
    debug("%s\n", __func__);

    return 0;
}

static void video_quit(_THIS)
{
    stop_threads();

    for (int i = 0; i < 3; i++) {
        free(op.pixels[i]);
        op.pixels[i] = NULL;
    }
    debug("%s\n", __func__);
}

static SDL_VideoDevice* create_device(int devindex)
{
    SDL_VideoDevice* device = NULL;

    debug("%s\n", __func__);

    device = (SDL_VideoDevice*)SDL_malloc(sizeof(SDL_VideoDevice));
    if (device == NULL) {
        SDL_OutOfMemory();
        return 0;
    }

    SDL_memset(device, 0, sizeof(*device));
    device->VideoInit = video_init;
    device->ListModes = list_modes;
    device->SetVideoMode = set_video_mode;
    device->CreateYUVOverlay = NULL;
    device->SetColors = set_colors;
    device->UpdateRects = update_rects;
    device->VideoQuit = video_quit;
    device->AllocHWSurface = alloc_hw_surface;
    device->CheckHWBlit = check_hw_blit;
    device->FillHWRect = NULL;
    device->SetHWColorKey = NULL;
    device->SetHWAlpha = NULL;
    device->LockHWSurface = lock_hw_surface;
    device->UnlockHWSurface = unlock_hw_surface;
    device->FlipHWSurface = flip_hw_surface;
    device->FreeHWSurface = free_hw_surface;
    device->SetCaption = NULL;
    device->SetIcon = NULL;
    device->IconifyWindow = NULL;
    device->GrabInput = NULL;
    device->GetWMInfo = NULL;
    device->InitOSKeymap = pandora_init_os_keymap;
    device->PumpEvents = pandora_pump_events;
    device->free = delete_device;
    device->CreateWMCursor = NULL;
    device->ShowWMCursor = NULL;
    device->CheckMouseMode = NULL;
    device->UpdateMouse = NULL;

    return device;
}

VideoBootStrap pandora_bootstrap = {
    "pandora",
    "SDL Video Driver for Pandora",
    available,
    create_device
};

int SDL_SwapColor(int val)
{
    int pre = 0;

    pthread_mutex_lock(&op.lock);
    pre = op.swap_color;
    op.swap_color = !!val;
    pthread_mutex_unlock(&op.lock);
    return pre;
}

int SDL_ChangeShaderCode(const char *name)
{
    int r = -1;

    pthread_mutex_lock(&op.lock);
    if (name == NULL) {
        if (op.shader_name[0]) {
            r = 0;
            op.shader_name[0] = 0;
            op.change_shader = 1;
        }
    }
    else if (strcmp(name, op.shader_name)){
        r = 0;
        snprintf(op.shader_name, sizeof(op.shader_name), "%s", name);
        op.change_shader = 1;
    }
    if (r == 0) {
        pthread_cond_signal(&op.frame_cond);
    }
    pthread_mutex_unlock(&op.lock);

    return r;
}

#endif

