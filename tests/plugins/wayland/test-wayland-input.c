// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <gio/gio.h>
#include <glib-unix.h>
#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>
#include <valent.h>
#include <libvalent-test.h>

#include "virtual-keyboard-unstable-v1-server-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-server-protocol.h"

typedef enum
{
  MOCK_INPUT_NONE = 0,
  MOCK_INPUT_FALLBACK,
  MOCK_INPUT_FULL,
} MockInputMode;

typedef enum
{
  MOCK_EVENT_KEYMAP = 1,
  MOCK_EVENT_KEY,
  MOCK_EVENT_MODIFIERS,
  MOCK_EVENT_MOTION,
  MOCK_EVENT_BUTTON,
  MOCK_EVENT_AXIS_SOURCE,
  MOCK_EVENT_AXIS,
  MOCK_EVENT_AXIS_STOP,
  MOCK_EVENT_FRAME,
} MockEventType;

typedef struct
{
  MockEventType type;
  uint32_t      u1;
  uint32_t      u2;
  uint32_t      u3;
  uint32_t      u4;
  double        d1;
  double        d2;
} MockEvent;

typedef struct
{
  MockInputMode        mode;
  struct wl_display   *display;
  struct wl_event_loop *wl_loop;
  char                *socket_name;

  GMainContext        *ctx;
  GMainLoop           *loop;
  GSource             *wl_source;
  GThread             *thread;

  char                *compositor_keymap;
  size_t               compositor_keymap_size;
  char                *uploaded_keymap;
  uint32_t             uploaded_keymap_format;
  uint32_t             uploaded_keymap_size;

  GArray              *events;

  GMutex               mutex;
  GCond                cond;
} MockWaylandServer;

typedef struct
{
  MockWaylandServer *server;
  ValentInput       *input;
} WaylandInputFixture;


/*
 * Helpers
 */
static gboolean
write_all_fd (int         fd,
              const char *buf,
              size_t      len)
{
  size_t offset = 0;

  while (offset < len)
    {
      ssize_t written = write (fd, buf + offset, len - offset);

      if (written < 0)
        {
          if (errno == EINTR)
            continue;
          return FALSE;
        }

      offset += (size_t)written;
    }

  return TRUE;
}

static char *
read_fd_exact (int    fd,
               size_t size)
{
  g_autofree char *buf = g_malloc0 (size + 1);
  size_t offset = 0;

  lseek (fd, 0, SEEK_SET);
  while (offset < size)
    {
      ssize_t n = read (fd, buf + offset, size - offset);

      if (n < 0)
        {
          if (errno == EINTR)
            continue;
          return NULL;
        }
      if (n == 0)
        break;

      offset += (size_t)n;
    }

  buf[offset] = '\0';
  return g_steal_pointer (&buf);
}

static void
build_default_keymap_text (char   **keymap_out,
                           size_t  *size_out)
{
  struct xkb_context *ctx;
  struct xkb_keymap *keymap;
  struct xkb_rule_names names = {
    .rules = "evdev",
    .model = "pc105",
    .layout = "us",
  };

  ctx = xkb_context_new (XKB_CONTEXT_NO_FLAGS);
  g_assert_nonnull (ctx);

  keymap = xkb_keymap_new_from_names (ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
  g_assert_nonnull (keymap);

  *keymap_out = xkb_keymap_get_as_string (keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
  g_assert_nonnull (*keymap_out);
  *size_out = strlen (*keymap_out) + 1;

  xkb_keymap_unref (keymap);
  xkb_context_unref (ctx);
}

static void
record_event (MockWaylandServer *server,
              const MockEvent   *event)
{
  g_mutex_lock (&server->mutex);
  g_array_append_val (server->events, *event);
  g_cond_broadcast (&server->cond);
  g_mutex_unlock (&server->mutex);
}

static void
await_event_count (MockWaylandServer *server,
                   unsigned int       count)
{
  int64_t deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;

  g_mutex_lock (&server->mutex);
  while (server->events->len < count)
    {
      if (!g_cond_wait_until (&server->cond, &server->mutex, deadline))
        g_error ("Timed out waiting for %u Wayland events (got %u)",
                 count, server->events->len);
    }
  g_mutex_unlock (&server->mutex);
}

static void
clear_events (MockWaylandServer *server)
{
  g_mutex_lock (&server->mutex);
  g_array_set_size (server->events, 0);
  g_mutex_unlock (&server->mutex);
}

/*
 * Mock wl_seat / wl_keyboard
 */
static void
mock_keyboard_release (struct wl_client   *client,
                       struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct wl_keyboard_interface mock_keyboard_impl = {
  .release = mock_keyboard_release,
};

static void
mock_seat_get_pointer (struct wl_client   *client,
                       struct wl_resource *resource,
                       uint32_t            id)
{
  wl_resource_post_no_memory (resource);
}

static void
mock_seat_get_keyboard (struct wl_client   *client,
                        struct wl_resource *resource,
                        uint32_t            id)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *kbd;
  int fd = -1;

  kbd = wl_resource_create (client, &wl_keyboard_interface,
                            wl_resource_get_version (resource), id);
  wl_resource_set_implementation (kbd, &mock_keyboard_impl, server, NULL);

  if (server->compositor_keymap != NULL && server->compositor_keymap_size > 0)
    {
#ifdef MFD_CLOEXEC
      fd = memfd_create ("mock-keymap", MFD_CLOEXEC);
#endif
      if (fd < 0)
        {
          g_autofree char *tmpl = NULL;
          fd = g_file_open_tmp ("mock-keymap-XXXXXX", &tmpl, NULL);
          if (tmpl != NULL)
            unlink (tmpl);
        }

      g_assert_cmpint (fd, >=, 0);
      g_assert_true (write_all_fd (fd,
                                   server->compositor_keymap,
                                   server->compositor_keymap_size));

      wl_keyboard_send_keymap (kbd,
                               WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                               fd,
                               (uint32_t)server->compositor_keymap_size);
      close (fd);
    }
}

static void
mock_seat_get_touch (struct wl_client   *client,
                     struct wl_resource *resource,
                     uint32_t            id)
{
  wl_resource_post_no_memory (resource);
}

static void
mock_seat_release (struct wl_client   *client,
                   struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct wl_seat_interface mock_seat_impl = {
  .get_pointer = mock_seat_get_pointer,
  .get_keyboard = mock_seat_get_keyboard,
  .get_touch = mock_seat_get_touch,
  .release = mock_seat_release,
};

static void
bind_seat (struct wl_client *client,
           void             *data,
           uint32_t          version,
           uint32_t          id)
{
  MockWaylandServer *server = data;
  struct wl_resource *resource;
  uint32_t caps = 0;

  resource = wl_resource_create (client, &wl_seat_interface, MIN (version, 5U), id);
  wl_resource_set_implementation (resource, &mock_seat_impl, server, NULL);

  if (server->mode == MOCK_INPUT_FULL)
    caps |= WL_SEAT_CAPABILITY_KEYBOARD;

  wl_seat_send_capabilities (resource, caps);
}

/*
 * Mock zwp_virtual_keyboard_v1
 */
static void
mock_vk_keymap (struct wl_client   *client,
                struct wl_resource *resource,
                uint32_t            format,
                int32_t             fd,
                uint32_t            size)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  g_autofree char *keymap = read_fd_exact (fd, size);
  MockEvent ev = {
    .type = MOCK_EVENT_KEYMAP,
    .u1 = format,
    .u2 = size,
  };

  close (fd);

  g_mutex_lock (&server->mutex);
  g_clear_pointer (&server->uploaded_keymap, g_free);
  server->uploaded_keymap = g_steal_pointer (&keymap);
  server->uploaded_keymap_format = format;
  server->uploaded_keymap_size = size;
  g_array_append_val (server->events, ev);
  g_cond_broadcast (&server->cond);
  g_mutex_unlock (&server->mutex);
}

static void
mock_vk_key (struct wl_client   *client,
             struct wl_resource *resource,
             uint32_t            time,
             uint32_t            key,
             uint32_t            state)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_KEY,
    .u1 = key,
    .u2 = state,
  };

  record_event (server, &ev);
}

static void
mock_vk_modifiers (struct wl_client   *client,
                   struct wl_resource *resource,
                   uint32_t            mods_depressed,
                   uint32_t            mods_latched,
                   uint32_t            mods_locked,
                   uint32_t            group)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_MODIFIERS,
    .u1 = mods_depressed,
    .u2 = mods_latched,
    .u3 = mods_locked,
    .u4 = group,
  };

  record_event (server, &ev);
}

static void
mock_vk_destroy (struct wl_client   *client,
                 struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct zwp_virtual_keyboard_v1_interface mock_vk_impl = {
  .keymap = mock_vk_keymap,
  .key = mock_vk_key,
  .modifiers = mock_vk_modifiers,
  .destroy = mock_vk_destroy,
};

static void
mock_vk_manager_create (struct wl_client   *client,
                        struct wl_resource *resource,
                        struct wl_resource *seat,
                        uint32_t            id)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *vk;

  vk = wl_resource_create (client, &zwp_virtual_keyboard_v1_interface, 1, id);
  wl_resource_set_implementation (vk, &mock_vk_impl, server, NULL);
}

static const struct zwp_virtual_keyboard_manager_v1_interface mock_vk_manager_impl = {
  .create_virtual_keyboard = mock_vk_manager_create,
};

static void
bind_vk_manager (struct wl_client *client,
                 void             *data,
                 uint32_t          version,
                 uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &zwp_virtual_keyboard_manager_v1_interface,
                                 MIN (version, 1U), id);
  wl_resource_set_implementation (resource, &mock_vk_manager_impl, data, NULL);
}

/*
 * Mock zwlr_virtual_pointer_v1
 */
static void
mock_vp_motion (struct wl_client   *client,
                struct wl_resource *resource,
                uint32_t            time,
                wl_fixed_t          dx,
                wl_fixed_t          dy)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_MOTION,
    .d1 = wl_fixed_to_double (dx),
    .d2 = wl_fixed_to_double (dy),
  };

  record_event (server, &ev);
}

static void
mock_vp_motion_absolute (struct wl_client   *client,
                         struct wl_resource *resource,
                         uint32_t            time,
                         uint32_t            x,
                         uint32_t            y,
                         uint32_t            x_extent,
                         uint32_t            y_extent)
{
}

static void
mock_vp_button (struct wl_client   *client,
                struct wl_resource *resource,
                uint32_t            time,
                uint32_t            button,
                uint32_t            state)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_BUTTON,
    .u1 = button,
    .u2 = state,
  };

  record_event (server, &ev);
}

static void
mock_vp_axis (struct wl_client   *client,
              struct wl_resource *resource,
              uint32_t            time,
              uint32_t            axis,
              wl_fixed_t          value)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_AXIS,
    .u1 = axis,
    .d1 = wl_fixed_to_double (value),
  };

  record_event (server, &ev);
}

static void
mock_vp_frame (struct wl_client   *client,
               struct wl_resource *resource)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_FRAME,
  };

  record_event (server, &ev);
}

static void
mock_vp_axis_source (struct wl_client   *client,
                     struct wl_resource *resource,
                     uint32_t            axis_source)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_AXIS_SOURCE,
    .u1 = axis_source,
  };

  record_event (server, &ev);
}

static void
mock_vp_axis_stop (struct wl_client   *client,
                   struct wl_resource *resource,
                   uint32_t            time,
                   uint32_t            axis)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  MockEvent ev = {
    .type = MOCK_EVENT_AXIS_STOP,
    .u1 = axis,
  };

  record_event (server, &ev);
}

static void
mock_vp_axis_discrete (struct wl_client   *client,
                       struct wl_resource *resource,
                       uint32_t            time,
                       uint32_t            axis,
                       wl_fixed_t          value,
                       int32_t             discrete)
{
}

static void
mock_vp_destroy (struct wl_client   *client,
                 struct wl_resource *resource)
{
  wl_resource_destroy (resource);
}

static const struct zwlr_virtual_pointer_v1_interface mock_vp_impl = {
  .motion = mock_vp_motion,
  .motion_absolute = mock_vp_motion_absolute,
  .button = mock_vp_button,
  .axis = mock_vp_axis,
  .frame = mock_vp_frame,
  .axis_source = mock_vp_axis_source,
  .axis_stop = mock_vp_axis_stop,
  .axis_discrete = mock_vp_axis_discrete,
  .destroy = mock_vp_destroy,
};

static void
mock_vp_manager_create (struct wl_client   *client,
                        struct wl_resource *resource,
                        struct wl_resource *seat,
                        uint32_t            id)
{
  MockWaylandServer *server = wl_resource_get_user_data (resource);
  struct wl_resource *vp;

  vp = wl_resource_create (client, &zwlr_virtual_pointer_v1_interface,
                           wl_resource_get_version (resource), id);
  wl_resource_set_implementation (vp, &mock_vp_impl, server, NULL);
}

static void
mock_vp_manager_create_with_output (struct wl_client   *client,
                                    struct wl_resource *resource,
                                    struct wl_resource *seat,
                                    struct wl_resource *output,
                                    uint32_t            id)
{
  mock_vp_manager_create (client, resource, seat, id);
}

static const struct zwlr_virtual_pointer_manager_v1_interface mock_vp_manager_impl = {
  .create_virtual_pointer = mock_vp_manager_create,
  .create_virtual_pointer_with_output = mock_vp_manager_create_with_output,
};

static void
bind_vp_manager (struct wl_client *client,
                 void             *data,
                 uint32_t          version,
                 uint32_t          id)
{
  struct wl_resource *resource;

  resource = wl_resource_create (client, &zwlr_virtual_pointer_manager_v1_interface,
                                 MIN (version, 2U), id);
  wl_resource_set_implementation (resource, &mock_vp_manager_impl, data, NULL);
}

/*
 * Mock Compositor Lifecycle
 */
static gboolean
on_wl_event_loop_fd (int          fd,
                     GIOCondition condition,
                     gpointer     user_data)
{
  MockWaylandServer *server = user_data;

  wl_event_loop_dispatch (server->wl_loop, 0);
  wl_display_flush_clients (server->display);

  return G_SOURCE_CONTINUE;
}

static gpointer
mock_server_thread (gpointer data)
{
  MockWaylandServer *server = data;

  g_main_context_push_thread_default (server->ctx);
  g_main_loop_run (server->loop);
  g_main_context_pop_thread_default (server->ctx);

  return NULL;
}

static MockWaylandServer *
mock_wayland_server_new (MockInputMode mode)
{
  MockWaylandServer *server = g_new0 (MockWaylandServer, 1);

  server->mode = mode;
  server->events = g_array_new (FALSE, TRUE, sizeof (MockEvent));
  g_mutex_init (&server->mutex);
  g_cond_init (&server->cond);

  if (mode == MOCK_INPUT_FULL)
    build_default_keymap_text (&server->compositor_keymap,
                               &server->compositor_keymap_size);

  g_mkdir_with_parents (g_get_user_runtime_dir (), 0700);
  g_setenv ("XDG_RUNTIME_DIR", g_get_user_runtime_dir (), TRUE);

  server->display = wl_display_create ();
  g_assert_nonnull (server->display);

  wl_global_create (server->display, &wl_seat_interface, 5, server, bind_seat);

  if (mode == MOCK_INPUT_FALLBACK || mode == MOCK_INPUT_FULL)
    wl_global_create (server->display,
                      &zwp_virtual_keyboard_manager_v1_interface, 1,
                      server, bind_vk_manager);

  if (mode == MOCK_INPUT_FULL)
    wl_global_create (server->display,
                      &zwlr_virtual_pointer_manager_v1_interface, 2,
                      server, bind_vp_manager);

  server->socket_name = g_strdup (wl_display_add_socket_auto (server->display));
  g_assert_nonnull (server->socket_name);
  g_setenv ("WAYLAND_DISPLAY", server->socket_name, TRUE);

  server->wl_loop = wl_display_get_event_loop (server->display);
  server->ctx = g_main_context_new ();
  server->loop = g_main_loop_new (server->ctx, FALSE);

  server->wl_source = g_unix_fd_source_new (wl_event_loop_get_fd (server->wl_loop),
                                            G_IO_IN);
  g_source_set_callback (server->wl_source, G_SOURCE_FUNC (on_wl_event_loop_fd), server, NULL);
  g_source_attach (server->wl_source, server->ctx);

  server->thread = g_thread_new ("mock-wayland-input-server", mock_server_thread, server);

  return server;
}

static gboolean
server_quit_cb (gpointer data)
{
  MockWaylandServer *server = data;

  g_main_loop_quit (server->loop);
  return G_SOURCE_REMOVE;
}

static void
mock_wayland_server_free (MockWaylandServer *server)
{
  g_main_context_invoke (server->ctx, server_quit_cb, server);
  g_thread_join (server->thread);

  g_source_destroy (server->wl_source);
  g_clear_pointer (&server->wl_source, g_source_unref);
  g_clear_pointer (&server->loop, g_main_loop_unref);
  g_clear_pointer (&server->ctx, g_main_context_unref);
  g_clear_pointer (&server->display, wl_display_destroy);
  g_clear_pointer (&server->socket_name, g_free);
  g_clear_pointer (&server->compositor_keymap, g_free);
  g_clear_pointer (&server->uploaded_keymap, g_free);
  g_clear_pointer (&server->events, g_array_unref);
  g_mutex_clear (&server->mutex);
  g_cond_clear (&server->cond);
  g_free (server);
}

/*
 * Fixtures & Tests
 */
static void
wayland_input_fixture_set_up (WaylandInputFixture *fixture,
                              gconstpointer        user_data)
{
  MockInputMode mode = GPOINTER_TO_INT (user_data);
  g_autoptr (GSettings) settings = NULL;

  settings = valent_test_mock_settings ("input");
  g_settings_set_boolean (settings, "enabled", FALSE);

  fixture->server = mock_wayland_server_new (mode);
  fixture->input = valent_input_get_default ();
}

static void
wayland_input_fixture_tear_down (WaylandInputFixture *fixture,
                                 gconstpointer        user_data)
{
  v_await_finalize_object (fixture->input);
  g_clear_pointer (&fixture->server, mock_wayland_server_free);
  g_unsetenv ("WAYLAND_DISPLAY");
}

static void
test_input_keyboard_and_pointer (WaylandInputFixture *fixture,
                                 gconstpointer        user_data)
{
  g_autoptr (ValentInputAdapter) adapter = NULL;
  MockEvent ev;

  VALENT_TEST_CHECK ("Wayland input adapter is selected as primary adapter");
  g_object_get (fixture->input, "primary-adapter", &adapter, NULL);
  g_assert_true (VALENT_IS_INPUT_ADAPTER (adapter));

  VALENT_TEST_CHECK ("Compositor keymap is mirrored to virtual keyboard");
  await_event_count (fixture->server, 1);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEYMAP);
  g_assert_cmpuint (ev.u1, ==, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1);
  g_assert_cmpuint (ev.u2, ==, fixture->server->compositor_keymap_size);
  g_assert_cmpstr (fixture->server->uploaded_keymap, ==, fixture->server->compositor_keymap);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Lowercase keysym presses and releases expected evdev key");
  valent_input_adapter_keyboard_keysym (adapter, 'a', TRUE);
  valent_input_adapter_keyboard_keysym (adapter, 'a', FALSE);
  await_event_count (fixture->server, 2);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Standalone shifted keysym automatically wraps with Shift");
  valent_input_adapter_keyboard_keysym (adapter, 'A', TRUE);
  valent_input_adapter_keyboard_keysym (adapter, 'A', FALSE);
  await_event_count (fixture->server, 6);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_LEFTSHIFT);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_MODIFIERS);
  g_assert_cmpuint (ev.u1, ==, 1);

  ev = g_array_index (fixture->server->events, MockEvent, 2);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 3);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);

  ev = g_array_index (fixture->server->events, MockEvent, 4);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_LEFTSHIFT);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);

  ev = g_array_index (fixture->server->events, MockEvent, 5);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_MODIFIERS);
  g_assert_cmpuint (ev.u1, ==, 0);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Explicit Shift does not trigger duplicate Shift press");
  valent_input_adapter_keyboard_keysym (adapter, XKB_KEY_Shift_L, TRUE);
  valent_input_adapter_keyboard_keysym (adapter, 'A', TRUE);
  valent_input_adapter_keyboard_keysym (adapter, 'A', FALSE);
  valent_input_adapter_keyboard_keysym (adapter, XKB_KEY_Shift_L, FALSE);
  await_event_count (fixture->server, 6);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_LEFTSHIFT);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_MODIFIERS);
  g_assert_cmpuint (ev.u1, ==, 1);

  ev = g_array_index (fixture->server->events, MockEvent, 2);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 3);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_A);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);

  ev = g_array_index (fixture->server->events, MockEvent, 4);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_LEFTSHIFT);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);

  ev = g_array_index (fixture->server->events, MockEvent, 5);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_MODIFIERS);
  g_assert_cmpuint (ev.u1, ==, 0);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Pointer motion forwards relative delta and frame");
  valent_input_adapter_pointer_motion (adapter, 12.5, -4.25);
  await_event_count (fixture->server, 2);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_MOTION);
  g_assert_cmpfloat_with_epsilon (ev.d1, 12.5, 0.05);
  g_assert_cmpfloat_with_epsilon (ev.d2, -4.25, 0.05);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Pointer buttons map to evdev codes");
  valent_input_adapter_pointer_button (adapter, VALENT_POINTER_PRIMARY, TRUE);
  valent_input_adapter_pointer_button (adapter, VALENT_POINTER_MIDDLE, TRUE);
  valent_input_adapter_pointer_button (adapter, VALENT_POINTER_SECONDARY, FALSE);
  await_event_count (fixture->server, 6);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_BUTTON);
  g_assert_cmpuint (ev.u1, ==, BTN_LEFT);
  g_assert_cmpuint (ev.u2, ==, WL_POINTER_BUTTON_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);

  ev = g_array_index (fixture->server->events, MockEvent, 2);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_BUTTON);
  g_assert_cmpuint (ev.u1, ==, BTN_MIDDLE);
  g_assert_cmpuint (ev.u2, ==, WL_POINTER_BUTTON_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 3);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);

  ev = g_array_index (fixture->server->events, MockEvent, 4);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_BUTTON);
  g_assert_cmpuint (ev.u1, ==, BTN_RIGHT);
  g_assert_cmpuint (ev.u2, ==, WL_POINTER_BUTTON_STATE_RELEASED);

  ev = g_array_index (fixture->server->events, MockEvent, 5);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Pointer axis forwards scroll source, delta, and stop");
  valent_input_adapter_pointer_axis (adapter, 1.5, -3.0);
  await_event_count (fixture->server, 7);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_AXIS_SOURCE);
  g_assert_cmpuint (ev.u1, ==, WL_POINTER_AXIS_SOURCE_FINGER);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_AXIS);
  g_assert_cmpuint (ev.u1, ==, WL_POINTER_AXIS_HORIZONTAL_SCROLL);
  g_assert_cmpfloat_with_epsilon (ev.d1, 1.5, 0.05);

  ev = g_array_index (fixture->server->events, MockEvent, 2);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_AXIS);
  g_assert_cmpuint (ev.u1, ==, WL_POINTER_AXIS_VERTICAL_SCROLL);
  g_assert_cmpfloat_with_epsilon (ev.d1, -3.0, 0.05);

  ev = g_array_index (fixture->server->events, MockEvent, 3);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);

  ev = g_array_index (fixture->server->events, MockEvent, 4);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_AXIS_STOP);
  g_assert_cmpuint (ev.u1, ==, WL_POINTER_AXIS_HORIZONTAL_SCROLL);

  ev = g_array_index (fixture->server->events, MockEvent, 5);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_AXIS_STOP);
  g_assert_cmpuint (ev.u1, ==, WL_POINTER_AXIS_VERTICAL_SCROLL);

  ev = g_array_index (fixture->server->events, MockEvent, 6);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_FRAME);
  g_mutex_unlock (&fixture->server->mutex);
}

static void
test_input_default_keymap_fallback (WaylandInputFixture *fixture,
                                    gconstpointer        user_data)
{
  g_autoptr (ValentInputAdapter) adapter = NULL;
  MockEvent ev;

  VALENT_TEST_CHECK ("Wayland input adapter activates with keyboard manager only");
  g_object_get (fixture->input, "primary-adapter", &adapter, NULL);
  g_assert_true (VALENT_IS_INPUT_ADAPTER (adapter));

  VALENT_TEST_CHECK ("Default US XKB keymap is uploaded when seat provides none");
  await_event_count (fixture->server, 1);

  g_mutex_lock (&fixture->server->mutex);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEYMAP);
  g_assert_cmpuint (ev.u1, ==, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1);
  g_assert_nonnull (fixture->server->uploaded_keymap);
  g_assert_true (strstr (fixture->server->uploaded_keymap, "xkb_keymap") != NULL);
  g_mutex_unlock (&fixture->server->mutex);

  clear_events (fixture->server);

  VALENT_TEST_CHECK ("Keysym works with fallback keymap and pointer calls safely no-op");
  valent_input_adapter_keyboard_keysym (adapter, 'b', TRUE);
  valent_input_adapter_keyboard_keysym (adapter, 'b', FALSE);
  valent_input_adapter_pointer_motion (adapter, 5.0, 5.0);
  valent_input_adapter_pointer_button (adapter, VALENT_POINTER_PRIMARY, TRUE);
  valent_input_adapter_pointer_axis (adapter, 0.0, 1.0);
  await_event_count (fixture->server, 2);

  g_mutex_lock (&fixture->server->mutex);
  g_assert_cmpuint (fixture->server->events->len, ==, 2);
  ev = g_array_index (fixture->server->events, MockEvent, 0);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_B);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_PRESSED);

  ev = g_array_index (fixture->server->events, MockEvent, 1);
  g_assert_cmpuint (ev.type, ==, MOCK_EVENT_KEY);
  g_assert_cmpuint (ev.u1, ==, KEY_B);
  g_assert_cmpuint (ev.u2, ==, WL_KEYBOARD_KEY_STATE_RELEASED);
  g_mutex_unlock (&fixture->server->mutex);
}

static void
test_input_unavailable (WaylandInputFixture *fixture,
                        gconstpointer        user_data)
{
  g_autoptr (ValentInputAdapter) adapter = NULL;

  g_object_get (fixture->input, "primary-adapter", &adapter, NULL);
  g_assert_null (adapter);
}

int
main (int   argc,
      char *argv[])
{
  valent_test_init (&argc, &argv, NULL);

  g_test_add ("/plugins/wayland/input-keyboard-and-pointer",
              WaylandInputFixture, GINT_TO_POINTER (MOCK_INPUT_FULL),
              wayland_input_fixture_set_up,
              test_input_keyboard_and_pointer,
              wayland_input_fixture_tear_down);

  g_test_add ("/plugins/wayland/input-default-keymap-fallback",
              WaylandInputFixture, GINT_TO_POINTER (MOCK_INPUT_FALLBACK),
              wayland_input_fixture_set_up,
              test_input_default_keymap_fallback,
              wayland_input_fixture_tear_down);

  g_test_add ("/plugins/wayland/input-unavailable",
              WaylandInputFixture, GINT_TO_POINTER (MOCK_INPUT_NONE),
              wayland_input_fixture_set_up,
              test_input_unavailable,
              wayland_input_fixture_tear_down);

  return g_test_run ();
}
