// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: MOHAMMED SINPHIL P K <sinphilpk@gmail.com>

#define _GNU_SOURCE
#define G_LOG_DOMAIN "valent-wayland-input"

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <gio/gio.h>
#include <glib-unix.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <valent.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include "valent-wayland-input.h"
#include "valent-wayland-utils.h"

struct _ValentWaylandInput
{
  ValentInputAdapter                  parent_instance;

  struct wl_display                  *display;
  struct wl_registry                 *registry;
  struct wl_seat                     *seat;
  struct wl_keyboard                 *keyboard;
  uint32_t                            seat_name;

  struct zwp_virtual_keyboard_manager_v1 *keyboard_manager;
  uint32_t                                keyboard_manager_name;
  struct zwp_virtual_keyboard_v1         *virtual_keyboard;

  struct zwlr_virtual_pointer_manager_v1 *pointer_manager;
  uint32_t                                pointer_manager_name;
  uint32_t                                pointer_manager_version;
  struct zwlr_virtual_pointer_v1         *virtual_pointer;

  struct xkb_context                 *xkb_context;
  struct xkb_keymap                  *xkb_keymap;
  struct xkb_state                   *xkb_state;
  GHashTable                         *auto_levels;

  GSource                            *source;
};

G_DEFINE_FINAL_TYPE (ValentWaylandInput, valent_wayland_input, VALENT_TYPE_INPUT_ADAPTER)

static void valent_wayland_input_teardown (ValentWaylandInput *self);


static uint32_t
now_ms (void)
{
  return (uint32_t)(g_get_monotonic_time () / 1000);
}

/*
 * XKB Helpers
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

static int
create_keymap_fd (const char *keymap_str,
                  size_t      keymap_size)
{
  int fd = -1;

#ifdef MFD_CLOEXEC
  fd = memfd_create ("valent-wayland-keymap", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (fd < 0 && errno == EINVAL)
    fd = memfd_create ("valent-wayland-keymap", MFD_CLOEXEC);
#endif

  if (fd < 0)
    {
      g_autofree char *path = NULL;

      fd = g_file_open_tmp ("valent-wayland-keymap-XXXXXX", &path, NULL);
      if (fd >= 0 && path != NULL)
        unlink (path);
    }

  if (fd < 0)
    return -1;

  if (!write_all_fd (fd, keymap_str, keymap_size) || lseek (fd, 0, SEEK_SET) < 0)
    {
      close (fd);
      return -1;
    }

#ifdef F_ADD_SEALS
  fcntl (fd, F_ADD_SEALS, F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE);
#endif

  return fd;
}

static gboolean
upload_keymap (ValentWaylandInput *self)
{
  g_autofree char *keymap_str = NULL;
  size_t keymap_size = 0;
  int fd = -1;

  if (self->virtual_keyboard == NULL || self->xkb_keymap == NULL)
    return FALSE;

  keymap_str = xkb_keymap_get_as_string (self->xkb_keymap,
                                         XKB_KEYMAP_FORMAT_TEXT_V1);
  if (keymap_str == NULL)
    return FALSE;

  keymap_size = strlen (keymap_str) + 1;
  fd = create_keymap_fd (keymap_str, keymap_size);
  if (fd < 0)
    return FALSE;

  zwp_virtual_keyboard_v1_keymap (self->virtual_keyboard,
                                  WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,
                                  fd,
                                  (uint32_t)keymap_size);
  close (fd);
  wl_display_flush (self->display);

  return TRUE;
}

static gboolean
set_xkb_keymap (ValentWaylandInput *self,
                struct xkb_keymap  *keymap)
{
  struct xkb_state *state = NULL;

  g_assert (keymap != NULL);

  state = xkb_state_new (keymap);
  if (state == NULL)
    return FALSE;

  g_clear_pointer (&self->xkb_state, xkb_state_unref);
  g_clear_pointer (&self->xkb_keymap, xkb_keymap_unref);
  self->xkb_keymap = keymap;
  self->xkb_state = state;

  if (self->auto_levels != NULL)
    g_hash_table_remove_all (self->auto_levels);

  return TRUE;
}

static gboolean
load_default_keymap (ValentWaylandInput *self)
{
  struct xkb_keymap *keymap = NULL;

  if (self->xkb_context == NULL)
    self->xkb_context = xkb_context_new (XKB_CONTEXT_NO_FLAGS);
  if (self->xkb_context == NULL)
    return FALSE;

  keymap = xkb_keymap_new_from_names (self->xkb_context,
                                      NULL,
                                      XKB_KEYMAP_COMPILE_NO_FLAGS);
  if (keymap == NULL)
    return FALSE;

  if (!set_xkb_keymap (self, keymap))
    {
      xkb_keymap_unref (keymap);
      return FALSE;
    }

  return TRUE;
}

static gboolean
find_keycode_for_keysym (struct xkb_keymap *keymap,
                         struct xkb_state  *state,
                         uint32_t           keysym,
                         uint32_t          *keycode_out,
                         uint32_t          *level_out)
{
  xkb_layout_index_t layout;
  xkb_keycode_t min_keycode;
  xkb_keycode_t max_keycode;

  g_assert (keymap != NULL);
  g_assert (state != NULL);
  g_assert (keycode_out != NULL);

  layout = xkb_state_serialize_layout (state, XKB_STATE_LAYOUT_EFFECTIVE);
  min_keycode = xkb_keymap_min_keycode (keymap);
  max_keycode = xkb_keymap_max_keycode (keymap);

  /* First check if any key produces @keysym under the active modifier state */
  for (xkb_keycode_t keycode = min_keycode; keycode <= max_keycode; keycode++)
    {
      if (xkb_state_key_get_one_sym (state, keycode) == keysym)
        {
          *keycode_out = keycode;
          if (level_out != NULL)
            *level_out = 0;
          return TRUE;
        }
    }

  for (xkb_keycode_t keycode = min_keycode; keycode <= max_keycode; keycode++)
    {
      xkb_level_index_t num_levels;

      num_levels = xkb_keymap_num_levels_for_key (keymap, keycode, layout);
      for (xkb_level_index_t level = 0; level < num_levels; level++)
        {
          const xkb_keysym_t *syms = NULL;
          int num_syms = 0;

          num_syms = xkb_keymap_key_get_syms_by_level (keymap,
                                                       keycode,
                                                       layout,
                                                       level,
                                                       &syms);
          for (int i = 0; i < num_syms; i++)
            {
              if (syms[i] == keysym)
                {
                  *keycode_out = keycode;
                  if (level_out != NULL)
                    *level_out = level;
                  return TRUE;
                }
            }
        }
    }

  return FALSE;
}

static void
send_keycode (ValentWaylandInput *self,
              uint32_t            time_ms,
              uint32_t            keycode,
              gboolean            pressed)
{
  enum xkb_state_component changed;
  uint32_t evcode;

  if (keycode < 8)
    return;

  evcode = keycode - 8;
  zwp_virtual_keyboard_v1_key (self->virtual_keyboard,
                               time_ms,
                               evcode,
                               pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                       : WL_KEYBOARD_KEY_STATE_RELEASED);

  changed = xkb_state_update_key (self->xkb_state,
                                  keycode,
                                  pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
  if ((changed & (XKB_STATE_MODS_DEPRESSED |
                  XKB_STATE_MODS_LATCHED |
                  XKB_STATE_MODS_LOCKED |
                  XKB_STATE_LAYOUT_EFFECTIVE)) != 0)
    {
      xkb_mod_mask_t depressed = xkb_state_serialize_mods (self->xkb_state,
                                                           XKB_STATE_MODS_DEPRESSED);
      xkb_mod_mask_t latched = xkb_state_serialize_mods (self->xkb_state,
                                                         XKB_STATE_MODS_LATCHED);
      xkb_mod_mask_t locked = xkb_state_serialize_mods (self->xkb_state,
                                                        XKB_STATE_MODS_LOCKED);
      xkb_layout_index_t group = xkb_state_serialize_layout (self->xkb_state,
                                                             XKB_STATE_LAYOUT_EFFECTIVE);

      zwp_virtual_keyboard_v1_modifiers (self->virtual_keyboard,
                                         depressed,
                                         latched,
                                         locked,
                                         group);
    }
}

static void
send_level_modifier (ValentWaylandInput *self,
                     uint32_t            time_ms,
                     uint32_t            level,
                     gboolean            pressed)
{
  uint32_t mod_keysym = 0;
  uint32_t mod_keycode = 0;

  switch (level)
    {
    case 0:
      return;

    case 1:
      mod_keysym = XKB_KEY_Shift_L;
      break;

    case 2:
      mod_keysym = XKB_KEY_ISO_Level3_Shift;
      break;

    default:
      g_warning ("%s(): Unknown modifier level `%u`", G_STRFUNC, level);
      return;
    }

  if (find_keycode_for_keysym (self->xkb_keymap,
                               self->xkb_state,
                               mod_keysym,
                               &mod_keycode,
                               NULL))
    send_keycode (self, time_ms, mod_keycode, pressed);
}

/*
 * Wayland Seat / Keyboard Listeners
 */
static void
on_keyboard_keymap (void               *data,
                    struct wl_keyboard *keyboard,
                    uint32_t            format,
                    int32_t             fd,
                    uint32_t            size)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (data);
  struct xkb_keymap *keymap = NULL;
  char *map_shm = NULL;

  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0)
    {
      close (fd);
      return;
    }

  map_shm = mmap (NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (map_shm == MAP_FAILED)
    {
      close (fd);
      return;
    }

  if (self->xkb_context == NULL)
    self->xkb_context = xkb_context_new (XKB_CONTEXT_NO_FLAGS);

  if (self->xkb_context != NULL)
    {
      keymap = xkb_keymap_new_from_buffer (self->xkb_context,
                                           map_shm,
                                           strnlen (map_shm, size),
                                           XKB_KEYMAP_FORMAT_TEXT_V1,
                                           XKB_KEYMAP_COMPILE_NO_FLAGS);
    }

  munmap (map_shm, size);
  close (fd);

  if (keymap != NULL)
    {
      if (set_xkb_keymap (self, keymap))
        upload_keymap (self);
      else
        xkb_keymap_unref (keymap);
    }
}

static void
on_keyboard_enter (void               *data,
                   struct wl_keyboard *keyboard,
                   uint32_t            serial,
                   struct wl_surface  *surface,
                   struct wl_array    *keys)
{
}

static void
on_keyboard_leave (void               *data,
                   struct wl_keyboard *keyboard,
                   uint32_t            serial,
                   struct wl_surface  *surface)
{
}

static void
on_keyboard_key (void               *data,
                 struct wl_keyboard *keyboard,
                 uint32_t            serial,
                 uint32_t            time,
                 uint32_t            key,
                 uint32_t            state)
{
}

static void
on_keyboard_modifiers (void               *data,
                       struct wl_keyboard *keyboard,
                       uint32_t            serial,
                       uint32_t            mods_depressed,
                       uint32_t            mods_latched,
                       uint32_t            mods_locked,
                       uint32_t            group)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (data);

  if (self->xkb_state != NULL)
    {
      xkb_mod_mask_t depressed = xkb_state_serialize_mods (self->xkb_state,
                                                           XKB_STATE_MODS_DEPRESSED);
      xkb_mod_mask_t latched = xkb_state_serialize_mods (self->xkb_state,
                                                         XKB_STATE_MODS_LATCHED);
      xkb_mod_mask_t locked = xkb_state_serialize_mods (self->xkb_state,
                                                        XKB_STATE_MODS_LOCKED);

      xkb_state_update_mask (self->xkb_state,
                             depressed,
                             latched,
                             locked,
                             0,
                             0,
                             group);
    }
}

static void
on_keyboard_repeat_info (void               *data,
                         struct wl_keyboard *keyboard,
                         int32_t             rate,
                         int32_t             delay)
{
}

static const struct wl_keyboard_listener keyboard_listener = {
  .keymap = on_keyboard_keymap,
  .enter = on_keyboard_enter,
  .leave = on_keyboard_leave,
  .key = on_keyboard_key,
  .modifiers = on_keyboard_modifiers,
  .repeat_info = on_keyboard_repeat_info,
};

static void
on_seat_capabilities (void           *data,
                      struct wl_seat *seat,
                      uint32_t        capabilities)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (data);
  gboolean has_keyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0;

  if (has_keyboard && self->keyboard == NULL)
    {
      self->keyboard = wl_seat_get_keyboard (seat);
      wl_keyboard_add_listener (self->keyboard, &keyboard_listener, self);
    }
  else if (!has_keyboard && self->keyboard != NULL)
    {
      g_clear_pointer (&self->keyboard, wl_keyboard_destroy);
    }
}

static void
on_seat_name (void           *data,
              struct wl_seat *seat,
              const char     *name)
{
}

static const struct wl_seat_listener seat_listener = {
  .capabilities = on_seat_capabilities,
  .name = on_seat_name,
};

/*
 * Wayland Registry
 */
static void
on_registry_global (void               *data,
                    struct wl_registry *registry,
                    uint32_t            name,
                    const char         *interface,
                    uint32_t            version)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (data);

  if (g_str_equal (interface, wl_seat_interface.name) && self->seat == NULL)
    {
      self->seat = wl_registry_bind (registry, name, &wl_seat_interface, 1);
      self->seat_name = name;
      wl_seat_add_listener (self->seat, &seat_listener, self);
    }
  else if (g_str_equal (interface, zwp_virtual_keyboard_manager_v1_interface.name) &&
           self->keyboard_manager == NULL)
    {
      self->keyboard_manager_name = name;
      self->keyboard_manager = wl_registry_bind (registry,
                                                 name,
                                                 &zwp_virtual_keyboard_manager_v1_interface,
                                                 MIN (version, 1U));
    }
  else if (g_str_equal (interface, zwlr_virtual_pointer_manager_v1_interface.name) &&
           self->pointer_manager == NULL)
    {
      self->pointer_manager_name = name;
      self->pointer_manager_version = MIN (version, 2U);
      self->pointer_manager = wl_registry_bind (registry,
                                                name,
                                                &zwlr_virtual_pointer_manager_v1_interface,
                                                self->pointer_manager_version);
    }
}

static void
on_registry_global_remove (void               *data,
                           struct wl_registry *registry,
                           uint32_t            name)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (data);

  if (self->seat != NULL && name == self->seat_name)
    {
      valent_wayland_input_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  if (self->keyboard_manager != NULL && name == self->keyboard_manager_name)
    {
      g_clear_pointer (&self->virtual_keyboard, zwp_virtual_keyboard_v1_destroy);
      g_clear_pointer (&self->keyboard_manager, zwp_virtual_keyboard_manager_v1_destroy);
      self->keyboard_manager_name = 0;
    }

  if (self->pointer_manager != NULL && name == self->pointer_manager_name)
    {
      g_clear_pointer (&self->virtual_pointer, zwlr_virtual_pointer_v1_destroy);
      g_clear_pointer (&self->pointer_manager, zwlr_virtual_pointer_manager_v1_destroy);
      self->pointer_manager_name = 0;
    }

  if (self->virtual_keyboard == NULL && self->virtual_pointer == NULL)
    {
      valent_wayland_input_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
    }
}

static const struct wl_registry_listener registry_listener = {
  .global = on_registry_global,
  .global_remove = on_registry_global_remove,
};

static void
on_wayland_disconnect (gpointer user_data)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (user_data);

  valent_wayland_input_teardown (self);
  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_INACTIVE,
                                         NULL);
}

/*
 * ValentInputAdapter
 */
static void
valent_wayland_input_keyboard_keysym (ValentInputAdapter *adapter,
                                    uint32_t            keysym,
                                    gboolean            state)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (adapter);
  uint32_t time_ms;
  uint32_t keycode = 0;
  uint32_t level = 0;

  g_assert (VALENT_IS_WAYLAND_INPUT (self));

  if (self->display == NULL ||
      self->virtual_keyboard == NULL ||
      self->xkb_keymap == NULL ||
      self->xkb_state == NULL)
    return;

  if (!find_keycode_for_keysym (self->xkb_keymap,
                                self->xkb_state,
                                keysym,
                                &keycode,
                                &level))
    {
      g_debug ("%s(): No keycode for keysym 0x%x in current group",
               G_STRFUNC, keysym);
      return;
    }

  time_ms = now_ms ();

  if (state)
    {
      if (level != 0)
        {
          send_level_modifier (self, time_ms, level, TRUE);
          g_hash_table_replace (self->auto_levels,
                                GUINT_TO_POINTER (keysym),
                                GUINT_TO_POINTER (level));
        }

      send_keycode (self, time_ms, keycode, TRUE);
    }
  else
    {
      gpointer level_ptr = NULL;

      send_keycode (self, time_ms, keycode, FALSE);

      if (g_hash_table_steal_extended (self->auto_levels,
                                       GUINT_TO_POINTER (keysym),
                                       NULL,
                                       &level_ptr))
        send_level_modifier (self, time_ms, GPOINTER_TO_UINT (level_ptr), FALSE);
    }

  wl_display_flush (self->display);
}

static unsigned int
translate_to_evdev_button (unsigned int button)
{
  switch (button)
    {
    case VALENT_POINTER_PRIMARY:
      return BTN_LEFT;

    case VALENT_POINTER_MIDDLE:
      return BTN_MIDDLE;

    case VALENT_POINTER_SECONDARY:
      return BTN_RIGHT;

    default:
      /* Any other buttons go after the legacy scroll buttons (4-7). */
      return button + (BTN_LEFT - 1) - 4;
    }
}

static void
valent_wayland_input_pointer_axis (ValentInputAdapter *adapter,
                                   double              dx,
                                   double              dy)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (adapter);
  uint32_t time_ms;
  gboolean has_x = !G_APPROX_VALUE (dx, 0.0, 0.01);
  gboolean has_y = !G_APPROX_VALUE (dy, 0.0, 0.01);

  g_assert (VALENT_IS_WAYLAND_INPUT (self));

  if (self->display == NULL || self->virtual_pointer == NULL)
    return;

  if (!has_x && !has_y)
    return;

  time_ms = now_ms ();
  zwlr_virtual_pointer_v1_axis_source (self->virtual_pointer,
                                       WL_POINTER_AXIS_SOURCE_FINGER);

  if (has_x)
    zwlr_virtual_pointer_v1_axis (self->virtual_pointer,
                                  time_ms,
                                  WL_POINTER_AXIS_HORIZONTAL_SCROLL,
                                  wl_fixed_from_double (dx));

  if (has_y)
    zwlr_virtual_pointer_v1_axis (self->virtual_pointer,
                                  time_ms,
                                  WL_POINTER_AXIS_VERTICAL_SCROLL,
                                  wl_fixed_from_double (dy));

  zwlr_virtual_pointer_v1_frame (self->virtual_pointer);

  if (has_x)
    zwlr_virtual_pointer_v1_axis_stop (self->virtual_pointer,
                                       time_ms,
                                       WL_POINTER_AXIS_HORIZONTAL_SCROLL);

  if (has_y)
    zwlr_virtual_pointer_v1_axis_stop (self->virtual_pointer,
                                       time_ms,
                                       WL_POINTER_AXIS_VERTICAL_SCROLL);

  zwlr_virtual_pointer_v1_frame (self->virtual_pointer);
  wl_display_flush (self->display);
}

static void
valent_wayland_input_pointer_button (ValentInputAdapter *adapter,
                                     unsigned int        button,
                                     gboolean            state)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (adapter);

  g_assert (VALENT_IS_WAYLAND_INPUT (self));

  if (self->display == NULL || self->virtual_pointer == NULL)
    return;

  zwlr_virtual_pointer_v1_button (self->virtual_pointer,
                                  now_ms (),
                                  translate_to_evdev_button (button),
                                  state ? WL_POINTER_BUTTON_STATE_PRESSED
                                        : WL_POINTER_BUTTON_STATE_RELEASED);
  zwlr_virtual_pointer_v1_frame (self->virtual_pointer);
  wl_display_flush (self->display);
}

static void
valent_wayland_input_pointer_motion (ValentInputAdapter *adapter,
                                     double              dx,
                                     double              dy)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (adapter);

  g_assert (VALENT_IS_WAYLAND_INPUT (self));

  if (self->display == NULL || self->virtual_pointer == NULL)
    return;

  zwlr_virtual_pointer_v1_motion (self->virtual_pointer,
                                  now_ms (),
                                  wl_fixed_from_double (dx),
                                  wl_fixed_from_double (dy));
  zwlr_virtual_pointer_v1_frame (self->virtual_pointer);
  wl_display_flush (self->display);
}

/*
 * Setup & Teardown
 */
static void
valent_wayland_input_teardown (ValentWaylandInput *self)
{
  if (self->source != NULL)
    {
      valent_wayland_source_clear_owner (self->source);
      g_source_destroy (self->source);
      g_clear_pointer (&self->source, g_source_unref);
    }

  g_clear_pointer (&self->virtual_pointer, zwlr_virtual_pointer_v1_destroy);
  g_clear_pointer (&self->pointer_manager, zwlr_virtual_pointer_manager_v1_destroy);
  g_clear_pointer (&self->virtual_keyboard, zwp_virtual_keyboard_v1_destroy);
  g_clear_pointer (&self->keyboard_manager, zwp_virtual_keyboard_manager_v1_destroy);
  g_clear_pointer (&self->keyboard, wl_keyboard_destroy);
  g_clear_pointer (&self->seat, wl_seat_destroy);
  g_clear_pointer (&self->registry, wl_registry_destroy);
  g_clear_pointer (&self->display, wl_display_disconnect);

  g_clear_pointer (&self->xkb_state, xkb_state_unref);
  g_clear_pointer (&self->xkb_keymap, xkb_keymap_unref);
  g_clear_pointer (&self->xkb_context, xkb_context_unref);

  if (self->auto_levels != NULL)
    g_hash_table_remove_all (self->auto_levels);
}

/*
 * ValentObject
 */
static void
valent_wayland_input_destroy (ValentObject *object)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (object);

  valent_wayland_input_teardown (self);
  g_clear_pointer (&self->auto_levels, g_hash_table_unref);

  VALENT_OBJECT_CLASS (valent_wayland_input_parent_class)->destroy (object);
}

/*
 * GObject
 */
static void
valent_wayland_input_constructed (GObject *object)
{
  ValentWaylandInput *self = VALENT_WAYLAND_INPUT (object);

  G_OBJECT_CLASS (valent_wayland_input_parent_class)->constructed (object);

  self->display = wl_display_connect (NULL);
  if (self->display == NULL)
    {
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  self->registry = wl_display_get_registry (self->display);
  wl_registry_add_listener (self->registry, &registry_listener, self);

  if (wl_display_roundtrip (self->display) < 0 ||
      self->seat == NULL ||
      (self->keyboard_manager == NULL && self->pointer_manager == NULL))
    {
      valent_wayland_input_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  /* Roundtrip to receive wl_seat capabilities and initial wl_keyboard.keymap */
  if (wl_display_roundtrip (self->display) < 0 ||
      (self->keyboard != NULL && wl_display_roundtrip (self->display) < 0))
    {
      valent_wayland_input_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  if (self->keyboard_manager != NULL)
    {
      self->virtual_keyboard =
        zwp_virtual_keyboard_manager_v1_create_virtual_keyboard (self->keyboard_manager,
                                                                 self->seat);

      if (self->xkb_keymap == NULL && !load_default_keymap (self))
        g_clear_pointer (&self->virtual_keyboard, zwp_virtual_keyboard_v1_destroy);
      else if (!upload_keymap (self))
        g_clear_pointer (&self->virtual_keyboard, zwp_virtual_keyboard_v1_destroy);
    }

  if (self->pointer_manager != NULL)
    {
      self->virtual_pointer =
        zwlr_virtual_pointer_manager_v1_create_virtual_pointer (self->pointer_manager,
                                                                self->seat);
    }

  if (self->virtual_keyboard == NULL && self->virtual_pointer == NULL)
    {
      valent_wayland_input_teardown (self);
      valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                             VALENT_PLUGIN_STATE_INACTIVE,
                                             NULL);
      return;
    }

  wl_display_flush (self->display);

  self->source = valent_wayland_source_new (self->display,
                                            on_wayland_disconnect,
                                            self);
  g_source_attach (self->source, g_main_context_get_thread_default ());

  valent_extension_plugin_state_changed (VALENT_EXTENSION (self),
                                         VALENT_PLUGIN_STATE_ACTIVE,
                                         NULL);
}

static void
valent_wayland_input_class_init (ValentWaylandInputClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  ValentObjectClass *vobject_class = VALENT_OBJECT_CLASS (klass);
  ValentInputAdapterClass *adapter_class = VALENT_INPUT_ADAPTER_CLASS (klass);

  object_class->constructed = valent_wayland_input_constructed;

  vobject_class->destroy = valent_wayland_input_destroy;

  adapter_class->keyboard_keysym = valent_wayland_input_keyboard_keysym;
  adapter_class->pointer_axis = valent_wayland_input_pointer_axis;
  adapter_class->pointer_button = valent_wayland_input_pointer_button;
  adapter_class->pointer_motion = valent_wayland_input_pointer_motion;
}

static void
valent_wayland_input_init (ValentWaylandInput *self)
{
  self->auto_levels = g_hash_table_new (NULL, NULL);
}
