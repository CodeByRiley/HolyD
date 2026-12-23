#include "window.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#include "../standalone/key_codes.h"

#define MAP(sdl, hd) [SDL_SCANCODE_##sdl] = KEY_##hd

static const int keymap[SDL_SCANCODE_COUNT] = {
    MAP(A, A),
    MAP(B, B),
    MAP(C, C),
    MAP(D, D),
    MAP(E, E),
    MAP(F, F),
    MAP(G, G),
    MAP(H, H),
    MAP(I, I),
    MAP(J, J),
    MAP(K, K),
    MAP(L, L),
    MAP(M, M),
    MAP(N, N),
    MAP(O, O),
    MAP(P, P),
    MAP(Q, Q),
    MAP(R, R),
    MAP(S, S),
    MAP(T, T),
    MAP(U, U),
    MAP(V, V),
    MAP(W, W),
    MAP(X, X),
    MAP(Y, Y),
    MAP(Z, Z),

    MAP(0, 0),
    MAP(1, 1),
    MAP(2, 2),
    MAP(3, 3),
    MAP(4, 4),
    MAP(5, 5),
    MAP(6, 6),
    MAP(7, 7),
    MAP(8, 8),
    MAP(9, 9),

    MAP(ESCAPE, ESC),
    MAP(RETURN, ENTER),
    MAP(SPACE, SPACE),
    MAP(BACKSPACE, BACKSPACE),
    MAP(TAB, TAB),

    MAP(LEFT, LEFT),
    MAP(RIGHT, RIGHT),
    MAP(UP, UP),
    MAP(DOWN, DOWN),

    MAP(LSHIFT, LEFTSHIFT),
    MAP(RSHIFT, RIGHTSHIFT),
    MAP(LCTRL, LEFTCTRL),
    MAP(RCTRL, RIGHTCTRL),
    MAP(LALT, LEFTALT),
    MAP(RALT, RIGHTALT),
};

#undef MAP

static int translate_key(SDL_Scancode code) {
  if ((unsigned)code >= SDL_SCANCODE_COUNT)
    return KEY_RESERVED;

  return keymap[code];
}

static int translate_button(uint8_t button) {
  switch (button) {
  case SDL_BUTTON_LEFT:
    return HD_MOUSE_LEFT;
  case SDL_BUTTON_RIGHT:
    return HD_MOUSE_RIGHT;
  case SDL_BUTTON_MIDDLE:
    return HD_MOUSE_MIDDLE;
  default:
    return 0;
  }
}

struct sdl_window {
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Texture *texture;

  uint32_t *pixels;

  int w;
  int h;
  unsigned flags;
};

static struct sdl_window windows[HD_MAX_WINDOWS];
static struct hdp_event events[HD_EVENT_CAP];
static int event_count;

static void remove_event(int index) {
  memmove(&events[index], &events[index + 1],
          (event_count - index - 1) * sizeof(*events));

  event_count--;
}

static void push_event(struct hdp_event ev) {
  if (event_count == HD_EVENT_CAP)
    remove_event(0);

  events[event_count++] = ev;
}

static int pop_event(int hndl, struct hdp_event *out) {
  if (!out)
    return 0;

  for (int i = 0; i < event_count; i++) {
    if (hndl != 0 && events[i].window != hndl)
      continue;

    *out = events[i];
    remove_event(i);
    return 1;
  }

  return 0;
}

static int handle_from_id(SDL_WindowID id) {
  if (!id)
    return 0;

  for (int i = 0; i < HD_MAX_WINDOWS; i++) {
    if (windows[i].window && SDL_GetWindowID(windows[i].window) == id)
      return i + 1;
  }

  return 0;
}

static void discard_window_events(int hndl) {
  for (int i = 0; i < event_count;) {
    if (events[i].window == hndl)
      remove_event(i);
    else
      i++;
  }
}

static struct sdl_window *get_window(int hndl) {
  if (hndl < 1 || hndl > HD_MAX_WINDOWS)
    return NULL;

  struct sdl_window *win = &windows[hndl - 1];

  return win->window ? win : NULL;
}

static void destroy_window(struct sdl_window *win) {
  if (win->texture)
    SDL_DestroyTexture(win->texture);
  if (win->renderer)
    SDL_DestroyRenderer(win->renderer);
  if (win->window)
    SDL_DestroyWindow(win->window);

  free(win->pixels);
  memset(win, 0, sizeof(*win));
}

int hdp_window_close(int hndl) {
  struct sdl_window *win = get_window(hndl);

  if (!win)
    return -1;

  discard_window_events(hndl);
  destroy_window(win);
  return 0;
}

int hdp_window_open(int w, int h, const char *title, unsigned flags,
                    int *out_handle, struct hdp_surface *out) {
  if (w <= 0 || h <= 0 || !out_handle || !out)
    return -1;

  if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)) {
    if (!SDL_Init(SDL_INIT_VIDEO))
      return -1;
  }

  for (int i = 0; i < HD_MAX_WINDOWS; i++) {
    struct sdl_window *win = &windows[i];

    if (win->window)
      continue;

    if (!SDL_CreateWindowAndRenderer(title ? title : "HolyD", w, h, 0,
                                     &win->window, &win->renderer))
      goto fail;

    win->texture = SDL_CreateTexture(win->renderer, SDL_PIXELFORMAT_XRGB8888,
                                     SDL_TEXTUREACCESS_STREAMING, w, h);

    if (!win->texture)
      goto fail;

    win->pixels = calloc((size_t)w * (size_t)h, sizeof(uint32_t));

    if (!win->pixels)
      goto fail;

    win->w = w;
    win->h = h;
    win->flags = flags;

    *out_handle = i + 1;

    *out = (struct hdp_surface){
        .pixels = win->pixels, .w = w, .h = h, .stride = w};

    return 0;

  fail:
    destroy_window(win);
    return -1;
  }

  return -1;
}

int hdp_window_set_title(int hndl, const char *title) {
  struct sdl_window *win = get_window(hndl);

  if (!win || !title)
    return -1;

  return SDL_SetWindowTitle(win->window, title) ? 0 : -1;
}

int hdp_window_set_status(int hndl, const char *text) {
  struct sdl_window *win = get_window(hndl);

  if (!win)
    return -1;

  (void)text;

  if (!(win->flags & HD_CREATE_STATUSBAR))
    return 0;

  return -1; // SDL status bar not implemented yet
}

int hdp_window_present(int hndl) {
  struct sdl_window *win = get_window(hndl);

  if (!win)
    return -1;

  int pitch = win->w * sizeof(uint32_t);

  if (!SDL_UpdateTexture(win->texture, NULL, win->pixels, pitch))
    return -1;

  if (!SDL_RenderClear(win->renderer))
    return -1;

  if (!SDL_RenderTexture(win->renderer, win->texture, NULL, NULL))
    return -1;

  return SDL_RenderPresent(win->renderer) ? 0 : -1;
}

void hdp_sdl_pump(void) {
  if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
    return;

  SDL_Event event;

  while (SDL_PollEvent(&event)) {
    struct hdp_event ev = {0};

    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      ev.window = handle_from_id(event.key.windowID);
      ev.type =
          event.type == SDL_EVENT_KEY_DOWN ? HD_EV_KEY_DOWN : HD_EV_KEY_UP;

      ev.param = translate_key(event.key.scancode);

      if (ev.param == KEY_RESERVED)
        continue;

      break;

    case SDL_EVENT_MOUSE_MOTION:
      ev.window = handle_from_id(event.motion.windowID);
      ev.type = HD_EV_MOUSE_MOVE;
      ev.x = (int)event.motion.x;
      ev.y = (int)event.motion.y;
      break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
      ev.window = handle_from_id(event.button.windowID);
      ev.type = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? HD_EV_MOUSE_DOWN
                                                          : HD_EV_MOUSE_UP;

      ev.param = translate_button(event.button.button);
      ev.x = (int)event.button.x;
      ev.y = (int)event.button.y;

      if (!ev.param)
        continue;

      break;

    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      ev.window = handle_from_id(event.window.windowID);
      ev.type = HD_EV_QUIT;
      break;

    case SDL_EVENT_WINDOW_EXPOSED:
      hdp_window_present(handle_from_id(event.window.windowID));
      continue;

    default:
      continue;
    }

    if (ev.window != 0)
      push_event(ev);
  }
}

int hdp_poll_event(int hndl, struct hdp_event *out) {
  hdp_sdl_pump();
  return pop_event(hndl, out);
}

int hdp_prompt(int hndl, int kind, const char *message, char *out, size_t cap) {
  struct sdl_window *win = get_window(hndl);
  SDL_Window *owner = win ? win->window : NULL;

  if (!message)
    message = "";

  if (out && cap)
    out[0] = '\0';

  switch (kind) {
  case HD_PROMPT_MESSAGE:
    return SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "HolyD",
                                    message, owner)
               ? HD_PROMPT_OK
               : HD_PROMPT_CANCEL;

  case HD_PROMPT_CONFIRM: {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, HD_PROMPT_OK, "Yes"},
        {0, HD_PROMPT_NO, "No"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, HD_PROMPT_CANCEL, "Cancel"}};

    const SDL_MessageBoxData data = {.flags = SDL_MESSAGEBOX_INFORMATION,
                                     .window = owner,
                                     .title = "HolyD",
                                     .message = message,
                                     .numbuttons = 3,
                                     .buttons = buttons};

    int answer = HD_PROMPT_CANCEL;

    if (!SDL_ShowMessageBox(&data, &answer))
      return HD_PROMPT_CANCEL;

    return answer == -1 ? HD_PROMPT_CANCEL : answer;
  }

  case HD_PROMPT_TEXT:
    // Requires a custom input dialog.
    return HD_PROMPT_CANCEL;

  default:
    return HD_PROMPT_CANCEL;
  }
}
