/*
 * Copyright (C) 2026 Vitaliy Lisinin <mutronix.cpp@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://gnu.org>.
 */

#define _POSIX_C_SOURCE 200809L

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <GL/gl.h>
#include <GL/glx.h>

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hypergraph.h"
#include "render.h"

#define DEFAULT_WIDTH 800
#define DEFAULT_HEIGHT 600
#define FRAME_INTERVAL (1.0 / 30.0)

typedef enum {
  MODE_WINDOW,
  MODE_ROOT,
  MODE_WINDOW_ID
} run_mode;

typedef struct {
  run_mode mode;
  unsigned long window_id;
  int setup;
  int help;
} options;

static volatile sig_atomic_t g_running = 1;
static int g_x_errors = 0;
static int g_quiet_x_errors = 0;

static void handle_signal(int signo)
{
  (void)signo;
  g_running = 0;
}

static int handle_x_error(Display *display, XErrorEvent *event)
{
  (void)display;

  g_x_errors++;
  if (g_x_errors <= 5 && !g_quiet_x_errors) {
    char text[128];
    XGetErrorText(event->display, event->error_code, text, sizeof(text));
    fprintf(stderr, "hypergraph: X error: %s (request %d)\n",
            text, (int)event->request_code);
  }

  return 0;
}

static void print_usage(FILE *stream, const char *program)
{
  fprintf(stream,
          "Usage: %s [-window | -root | -window-id <id>] [-setup]\n"
          "\n"
          "Wolfram branching hypergraph screensaver.\n"
          "  -window           create an %dx%d window (default)\n"
          "  -root             render onto the X11 root window\n"
          "  -window-id <id>   attach to an existing window (decimal or hex)\n"
          "  -setup            print a short notice and exit\n",
          program, DEFAULT_WIDTH, DEFAULT_HEIGHT);
}

static void print_setup(void)
{
  printf("Wolfram Branching Hypergraph\n");
  printf("A growing Wolfram-style branching hypergraph rendered in 3D.\n");
  printf("This screensaver has no configurable options.\n");
}

static int parse_options(int argc, char **argv, options *opts)
{
  int mode_set = 0;

  opts->mode = MODE_WINDOW;
  opts->window_id = 0;
  opts->setup = 0;
  opts->help = 0;

  for (int i = 1; i < argc; ++i) {
    const char *argument = argv[i];

    if (strcmp(argument, "-setup") == 0) {
      opts->setup = 1;
    } else if (strcmp(argument, "-window") == 0) {
      if (mode_set) {
        fprintf(stderr, "hypergraph: only one display mode may be given\n");
        return 0;
      }
      opts->mode = MODE_WINDOW;
      mode_set = 1;
    } else if (strcmp(argument, "-root") == 0) {
      if (mode_set) {
        fprintf(stderr, "hypergraph: only one display mode may be given\n");
        return 0;
      }
      opts->mode = MODE_ROOT;
      mode_set = 1;
    } else if (strcmp(argument, "-window-id") == 0) {
      if (mode_set) {
        fprintf(stderr, "hypergraph: only one display mode may be given\n");
        return 0;
      }
      if (i + 1 >= argc) {
        fprintf(stderr, "hypergraph: -window-id requires an argument\n");
        return 0;
      }

      const char *value = argv[++i];
      char *end = NULL;
      errno = 0;
      unsigned long id = strtoul(value, &end, 0);

      if (errno != 0 || end == value || *end != '\0' || id == 0) {
        fprintf(stderr, "hypergraph: invalid window id '%s'\n", value);
        return 0;
      }

      opts->mode = MODE_WINDOW_ID;
      opts->window_id = id;
      mode_set = 1;
    } else if (strcmp(argument, "-h") == 0 ||
               strcmp(argument, "--help") == 0) {
      opts->help = 1;
    } else {
      fprintf(stderr, "hypergraph: unknown option '%s'\n", argument);
      return 0;
    }
  }

  return 1;
}

static XVisualInfo *visual_for_window(Display *display, Window window)
{
  XWindowAttributes attributes;

  g_quiet_x_errors++;
  int queried = XGetWindowAttributes(display, window, &attributes);
  g_quiet_x_errors--;

  if (!queried)
    return NULL;

  XVisualInfo template;
  memset(&template, 0, sizeof(template));
  template.visualid = XVisualIDFromVisual(attributes.visual);

  int count = 0;
  XVisualInfo *list = XGetVisualInfo(display, VisualIDMask, &template, &count);

  if (!list || count == 0) {
    if (list)
      XFree(list);
    return NULL;
  }

  XVisualInfo *result = malloc(sizeof(*result));

  if (result)
    *result = list[0];

  XFree(list);
  return result;
}

static XVisualInfo *choose_visual(Display *display, int screen)
{
  int attributes[] = {
    GLX_RGBA,
    GLX_DOUBLEBUFFER,
    GLX_RED_SIZE, 8,
    GLX_GREEN_SIZE, 8,
    GLX_BLUE_SIZE, 8,
    None
  };

  XVisualInfo *visual = glXChooseVisual(display, screen, attributes);

  if (!visual) {
    int fallback[] = {
      GLX_RGBA,
      GLX_DOUBLEBUFFER,
      None
    };
    visual = glXChooseVisual(display, screen, fallback);
  }

  return visual;
}

int main(int argc, char **argv)
{
  options opts;

  if (!parse_options(argc, argv, &opts)) {
    print_usage(stderr, argv[0]);
    return 2;
  }

  if (opts.help) {
    print_usage(stdout, argv[0]);
    return 0;
  }

  if (opts.setup) {
    print_setup();
    return 0;
  }

  struct sigaction action;
  memset(&action, 0, sizeof(action));
  action.sa_handler = handle_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  sigaction(SIGTERM, &action, NULL);
  sigaction(SIGINT, &action, NULL);

  Display *display = XOpenDisplay(NULL);

  if (!display) {
    fprintf(stderr, "hypergraph: cannot open X display\n");
    return 1;
  }

  XSetErrorHandler(handle_x_error);

  int screen = DefaultScreen(display);
  Window root = RootWindow(display, screen);
  Window window = None;
  Colormap colormap = None;
  XVisualInfo *visual = NULL;
  GLXContext context = NULL;
  Atom wm_delete = None;
  int created = 0;
  int double_buffer = 0;
  int status = 1;

  if (opts.mode == MODE_WINDOW) {
    visual = choose_visual(display, screen);

    if (!visual) {
      fprintf(stderr, "hypergraph: no GLX visual available\n");
      goto cleanup;
    }

    colormap = XCreateColormap(display, root, visual->visual, AllocNone);

    XSetWindowAttributes attributes;
    memset(&attributes, 0, sizeof(attributes));
    attributes.colormap = colormap;
    attributes.background_pixel = BlackPixel(display, screen);
    attributes.border_pixel = 0;
    attributes.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask;

    window = XCreateWindow(display, root, 0, 0,
                           DEFAULT_WIDTH, DEFAULT_HEIGHT, 0,
                           visual->depth, InputOutput, visual->visual,
                           CWColormap | CWBackPixel | CWBorderPixel |
                           CWEventMask, &attributes);

    if (!window) {
      fprintf(stderr, "hypergraph: cannot create window\n");
      goto cleanup;
    }

    XStoreName(display, window, "Wolfram Hypergraph");

    wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, window, &wm_delete, 1);
    XMapWindow(display, window);
    XFlush(display);
    created = 1;
  } else if (opts.mode == MODE_ROOT) {
    window = root;
    visual = visual_for_window(display, window);

    if (!visual) {
      fprintf(stderr, "hypergraph: cannot query the root window visual\n");
      goto cleanup;
    }
  } else {
    window = (Window)opts.window_id;
    visual = visual_for_window(display, window);

    if (!visual) {
      fprintf(stderr, "hypergraph: window 0x%lx does not exist\n",
              opts.window_id);
      goto cleanup;
    }

    XSelectInput(display, window, ExposureMask | StructureNotifyMask);
  }

  context = glXCreateContext(display, visual, NULL, True);

  if (!context) {
    fprintf(stderr, "hypergraph: cannot create a GLX context for the window\n");
    goto cleanup;
  }

  if (!glXMakeCurrent(display, window, context)) {
    fprintf(stderr, "hypergraph: cannot attach the GLX context to the window\n");
    goto cleanup;
  }

  int value = 0;
  if (glXGetConfig(display, visual, GLX_DOUBLEBUFFER, &value) == 0)
    double_buffer = value;

  hg_graph graph;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);

  uint32_t seed = (uint32_t)now.tv_sec ^
                  ((uint32_t)now.tv_nsec << 1) ^
                  (uint32_t)getpid();
  hg_init(&graph, seed ? seed : 1u);
  render_init();

  struct timespec last = now;

  while (g_running) {
    while (XPending(display) > 0) {
      XEvent event;
      XNextEvent(display, &event);

      if (event.type == ClientMessage) {
        if (wm_delete != None &&
            (Atom)event.xclient.data.l[0] == wm_delete)
          g_running = 0;
      } else if (event.type == DestroyNotify) {
        g_running = 0;
      } else if (event.type == KeyPress && created) {
        g_running = 0;
      }
    }

    if (!g_running)
      break;

    Window child = None;
    int window_x = 0;
    int window_y = 0;
    unsigned int width = DEFAULT_WIDTH;
    unsigned int height = DEFAULT_HEIGHT;
    unsigned int border = 0;
    unsigned int depth = 0;

    if (!XGetGeometry(display, window, &child, &window_x, &window_y,
                      &width, &height, &border, &depth)) {
      g_running = 0;
      break;
    }

    if (width < 1)
      width = 1;
    if (height < 1)
      height = 1;

    clock_gettime(CLOCK_MONOTONIC, &now);

    double elapsed = (double)(now.tv_sec - last.tv_sec) +
                     (double)(now.tv_nsec - last.tv_nsec) / 1e9;
    last = now;

    if (elapsed < 0.0)
      elapsed = 0.0;
    if (elapsed > 0.05)
      elapsed = 0.05;

    hg_update(&graph, (float)elapsed);

    double seconds = (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    render_frame(&graph, (int)width, (int)height, seconds);

    if (double_buffer)
      glXSwapBuffers(display, window);
    else
      glFlush();

    struct timespec finished;
    clock_gettime(CLOCK_MONOTONIC, &finished);

    double work = (double)(finished.tv_sec - now.tv_sec) +
                  (double)(finished.tv_nsec - now.tv_nsec) / 1e9;
    double remaining = FRAME_INTERVAL - work;

    if (remaining > 0.0) {
      struct timespec delay;
      delay.tv_sec = (time_t)remaining;
      delay.tv_nsec = (long)((remaining - (double)delay.tv_sec) * 1e9);

      if (delay.tv_nsec < 0)
        delay.tv_nsec = 0;

      nanosleep(&delay, NULL);
    }
  }

  status = 0;

cleanup:
  glXMakeCurrent(display, None, NULL);

  if (context)
    glXDestroyContext(display, context);
  if (created)
    XDestroyWindow(display, window);
  if (colormap != None)
    XFreeColormap(display, colormap);
  if (visual)
    XFree(visual);

  XCloseDisplay(display);
  return status;
}
