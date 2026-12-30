// SPDX-License-Identifier: LGPL-2.0-or-later
/* GST123 - GStreamer based command line media player
 * Copyright (C) 2010 Stefan Westerfeld
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General
 * Public License along with this library; if not, write to the
 * Free Software Foundation, Inc., 59 Temple Place, Suite 330,
 * Boston, MA 02111-1307, USA.
 */

#include "gtkinterface.h"
#include "options.h"
#include "msg.h"

using std::string;
using namespace Gst123;

bool
GtkInterface::init (GstElement *playbin, KeyHandler *handler)
{
  if (!gtk_init_check())
    return false;

  GstElement *sink = gst_element_factory_make ("gtk4paintablesink", NULL);
  GdkPaintable *paintable = nullptr;
  if (sink)
    g_object_get (sink, "paintable", &paintable, NULL);
  if (!paintable)
    {
      if (sink)
        gst_object_unref (sink);
      g_printerr ("gst123: Cannot use gtk4paintablesink. Install the GStreamer GTK4 plugin "
                  "for video playback. Continuing with audio only.\n");
      return false;
    }

  key_handler = handler;
  window = GTK_WINDOW (gtk_window_new());
  // Register each player independently and keep using the player's GLib main loop.
  application = gtk_application_new ("io.github.swesterfeld.gst123", G_APPLICATION_NON_UNIQUE);
  if (g_application_register (G_APPLICATION (application), nullptr, nullptr))
    gtk_window_set_application (window, application);
  else
    g_clear_object (&application); // Video still works without idle inhibition.

  gtk_window_set_icon_name (window, "multimedia-player");
  if (Options::the().fullscreen)
    gtk_window_fullscreen (window);

  GtkWidget *picture = gtk_picture_new_for_paintable (paintable);
  GtkWidget *overlay = gtk_overlay_new();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), picture);
  create_controls (GTK_OVERLAY (overlay));
  gtk_window_set_child (window, overlay);
  g_object_set (playbin, "video-sink", sink, NULL);

  // The paintable reports display dimensions on the GTK main thread.
  g_signal_connect (paintable, "invalidate-size", G_CALLBACK (+[] (GdkPaintable *, GtkInterface *self) {
    self->need_resize_window = true;
    self->resize_window_if_needed();
  }), this);
  g_object_unref (paintable);

  auto state_changed = +[] (GtkWindow *, GParamSpec *, GtkInterface *self) {
    self->resize_window_if_needed();
  };
  g_signal_connect (window, "notify::fullscreened", G_CALLBACK (state_changed), this);
  g_signal_connect (window, "notify::maximized", G_CALLBACK (state_changed), this);
  g_signal_connect (window, "close-request", G_CALLBACK (+[] (GtkWindow *, GtkInterface *self) -> gboolean {
    self->key_handler->process_input ('q');
    return TRUE;
  }), this);

  GtkEventController *keys = gtk_event_controller_key_new();
  g_signal_connect (keys, "key-pressed", G_CALLBACK (+[] (GtkEventControllerKey *, guint keyval, guint,
                                                         GdkModifierType, GtkInterface *self) -> gboolean {
    return self->handle_keypress (keyval);
  }), this);
  gtk_widget_add_controller (GTK_WIDGET (window), keys);

  GtkGesture *click = gtk_gesture_click_new();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click), GDK_BUTTON_PRIMARY);
  g_signal_connect (click, "pressed", G_CALLBACK (+[] (GtkGestureClick *gesture, int, double, double, GtkInterface *self) {
    auto state = gtk_event_controller_get_current_event_state (GTK_EVENT_CONTROLLER (gesture));
    if (!(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_META_MASK)))
      self->key_handler->process_input (' ');
  }), this);
  gtk_widget_add_controller (picture, GTK_EVENT_CONTROLLER (click));

  GtkEventController *motion = gtk_event_controller_motion_new();
  gtk_event_controller_set_propagation_phase (motion, GTK_PHASE_CAPTURE);
  g_signal_connect (motion, "motion", G_CALLBACK (+[] (GtkEventControllerMotion *, double x, double y, GtkInterface *self) {
    // Repeated motion events at a stationary pointer must not restart the idle timer.
    if (ABS (x - self->pointer_x) < 2 && ABS (y - self->pointer_y) < 2)
      return;
    self->pointer_x = x;
    self->pointer_y = y;
    if (!gtk_revealer_get_reveal_child (self->controls))
      self->refresh_controls();
    gtk_widget_set_can_target (GTK_WIDGET (self->controls), TRUE);
    gtk_revealer_set_reveal_child (self->controls, TRUE);
    self->reset_cursor();
  }), this);
  g_signal_connect (motion, "leave", G_CALLBACK (+[] (GtkEventControllerMotion *, GtkInterface *self) {
    self->pointer_x = self->pointer_y = -2;
    if (self->video_active && gtk_revealer_get_reveal_child (self->controls))
      self->reset_cursor();
  }), this);
  gtk_widget_add_controller (overlay, motion);

  GtkCssProvider *provider = gtk_css_provider_new();
  const char *css = R"CSS(
    picture.gst123-video { background-color: black; }
    .gst123-controls, .gst123-status {
      margin: 12px; padding: 6px 8px; border-radius: 24px;
      background: rgba(15, 18, 24, 0.82); color: white;
      border: 1px solid rgba(255, 255, 255, 0.16);
      box-shadow: 0 2px 8px rgba(0, 0, 0, 0.25);
    }
    .gst123-status {
      padding: 6px 14px; font-size: 15px; font-weight: bold; font-feature-settings: "tnum";
    }
    .gst123-controls button {
      min-width: 34px; min-height: 34px; padding: 0; border-radius: 50%;
      background: transparent; color: white; border: none; box-shadow: none;
    }
    .gst123-controls button:disabled { opacity: 0.35; }
    .gst123-controls button.play { background: white; color: #141820; }
    .gst123-controls button:hover { background: rgba(255, 255, 255, 0.2); }
    .gst123-controls button.play:hover { background: #99eee1; }
    .gst123-controls button:active { background: #60d9c6; color: #141820; }
    .gst123-controls label { font-size: 13px; font-feature-settings: "tnum"; margin-right: 6px; }
    .gst123-controls scale trough, .gst123-controls scale highlight {
      min-height: 4px; background: rgba(255, 255, 255, 0.32); border: none; box-shadow: none;
    }
    .gst123-controls scale highlight { margin: 0; background: #ff4040; }
    .gst123-controls scale slider {
      min-width: 12px; min-height: 12px; margin: -4px; border-radius: 50%;
      background: white; border: none; box-shadow: none;
    }
  )CSS";
#if GTK_CHECK_VERSION(4, 12, 0)
  gtk_css_provider_load_from_string (provider, css);
#else
  gtk_css_provider_load_from_data (provider, css, -1);
#endif
  gtk_widget_add_css_class (picture, "gst123-video");
  gtk_style_context_add_provider_for_display (gtk_widget_get_display (picture),
                                             GTK_STYLE_PROVIDER (provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (provider);

  /* initialize map from Gdk keysyms to KeyHandler codes */
  key_map[GDK_KEY_Page_Up]     = KEY_HANDLER_PAGE_UP;
  key_map[GDK_KEY_Page_Down]   = KEY_HANDLER_PAGE_DOWN;
  key_map[GDK_KEY_Left]        = KEY_HANDLER_LEFT;
  key_map[GDK_KEY_Right]       = KEY_HANDLER_RIGHT;
  key_map[GDK_KEY_Up]          = KEY_HANDLER_UP;
  key_map[GDK_KEY_Down]        = KEY_HANDLER_DOWN;
  key_map[GDK_KEY_BackSpace]   = KEY_HANDLER_BACKSPACE;
  key_map[GDK_KEY_KP_Add]      = '+';
  key_map[GDK_KEY_KP_Subtract] = '-';
  return true;
}

static void
set_button_icon (GtkWidget *button, const char *icon, const char *label)
{
  if (g_strcmp0 (gtk_button_get_icon_name (GTK_BUTTON (button)), icon) != 0)
    {
      gtk_button_set_icon_name (GTK_BUTTON (button), icon);
      gtk_widget_set_tooltip_text (button, label);
      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    }
}

void
GtkInterface::create_controls (GtkOverlay *overlay)
{
  // Keep status feedback visible even when the mouse controls are hidden.
  status_label = gtk_label_new ("");
  gtk_widget_add_css_class (status_label, "gst123-status");
  gtk_widget_set_halign (status_label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (status_label, GTK_ALIGN_START);
  gtk_label_set_ellipsize (GTK_LABEL (status_label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_can_target (status_label, FALSE);
  gtk_widget_set_visible (status_label, FALSE);
  gtk_overlay_add_overlay (overlay, status_label);

  controls = GTK_REVEALER (gtk_revealer_new());
  gtk_revealer_set_transition_type (controls, GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
  gtk_revealer_set_transition_duration (controls, 600);
  gtk_widget_set_valign (GTK_WIDGET (controls), GTK_ALIGN_END);
  gtk_widget_set_can_target (GTK_WIDGET (controls), FALSE);
  gtk_overlay_add_overlay (overlay, GTK_WIDGET (controls));

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (bar, "gst123-controls");
  gtk_revealer_set_child (controls, bar);

  auto button = [this, bar] (int key, const char *icon, const char *label) {
    GtkWidget *widget = gtk_button_new();
    set_button_icon (widget, icon, label);
    gtk_widget_set_focusable (widget, FALSE);
    gtk_widget_set_cursor_from_name (widget, "pointer");
    g_object_set_data (G_OBJECT (widget), "key", GINT_TO_POINTER (key));
    g_signal_connect (widget, "clicked", G_CALLBACK (+[] (GtkButton *button, GtkInterface *self) {
      self->reset_cursor();
      self->key_handler->process_input (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "key")));
    }), this);
    gtk_box_append (GTK_BOX (bar), widget);
    return widget;
  };

  previous_button = button ('p', "media-skip-backward-symbolic", "Previous file");
  back_button = button (KEY_HANDLER_LEFT, "media-seek-backward-symbolic", "Back 10 seconds");
  play_button = button (' ', "media-playback-pause-symbolic", "Pause");
  gtk_widget_add_css_class (play_button, "play");
  forward_button = button (KEY_HANDLER_RIGHT, "media-seek-forward-symbolic", "Forward 10 seconds");
  next_button = button ('n', "media-skip-forward-symbolic", "Next file");

  timeline = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.01);
  gtk_widget_set_hexpand (timeline, TRUE);
  gtk_widget_set_focusable (timeline, FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (timeline), GTK_ACCESSIBLE_PROPERTY_LABEL, "Seek", -1);
  // Only user input emits change-value. Playback updates must never seek.
  g_signal_connect (timeline, "change-value", G_CALLBACK (+[] (GtkRange *range, GtkScrollType, double value,
                                                              GtkInterface *self) -> gboolean {
    double end = gtk_adjustment_get_upper (gtk_range_get_adjustment (range));
    self->pending_seek = CLAMP (value, 0.0, end) * GST_SECOND;
    return FALSE;
  }), this);
  gtk_box_append (GTK_BOX (bar), timeline);
  time_label = gtk_label_new ("");
  gtk_box_append (GTK_BOX (bar), time_label);
  mute_button = button ('m', "audio-volume-high-symbolic", "Mute");
  fullscreen_button = button ('f', "view-fullscreen-symbolic", "Fullscreen");
}

static string
format_time (gint64 time)
{
  unsigned seconds = MAX (time, 0) / GST_SECOND;
  char buf[32];
  if (seconds >= 3600)
    g_snprintf (buf, sizeof buf, "%u:%02u:%02u", seconds / 3600, seconds / 60 % 60, seconds % 60);
  else
    g_snprintf (buf, sizeof buf, "%u:%02u", seconds / 60, seconds % 60);
  return buf;
}

void
GtkInterface::update_controls (gint64 pos, gint64 length, bool paused, bool muted)
{
  if (!video_active)
    return;

  const string message = Msg::status();
  if (message != gtk_label_get_text (GTK_LABEL (status_label)))
    {
      gtk_label_set_text (GTK_LABEL (status_label), message.c_str());
      gtk_widget_set_visible (status_label, !message.empty());
    }

  // Position and duration queries can fail while a seek flushes the pipeline.
  // Hiding the scale even for one frame cancels GTK's active drag.
  if (length > 0)
    duration = length;
  if (pos >= 0)
    position = pos;

  // Coalesce drag events into one seek per playback tick. If playback
  // advanced while the thumb was held still, return to it on release.
  bool active = gtk_widget_get_state_flags (timeline) & GTK_STATE_FLAG_ACTIVE;
  if (dragging && !active && pending_seek < 0)
    pending_seek = gtk_range_get_value (GTK_RANGE (timeline)) * GST_SECOND;
  dragging = active;
  if (pending_seek >= 0 && duration > 0)
    {
      gint64 limit = timeline_limit();
      position = MIN (pending_seek, limit);
      pending_seek = -1;
      key_handler->seek_from_timeline (position, position == limit, dragging);
    }
  is_paused = paused;
  is_muted = muted;
  if (gtk_revealer_get_reveal_child (controls))
    refresh_controls();
}

// Leave half a second at the end, or 10% for very short clips.
gint64
GtkInterface::timeline_limit() const
{
  return duration - MIN (500 * GST_MSECOND, duration / 10);
}

void
GtkInterface::refresh_controls()
{
  int width = gtk_widget_get_width (gtk_window_get_child (window));
  gtk_widget_set_visible (previous_button, width >= 600);
  gtk_widget_set_visible (next_button, width >= 600);
  gtk_widget_set_visible (back_button, width >= 360);
  gtk_widget_set_visible (forward_button, width >= 360);
  gtk_widget_set_visible (time_label, width >= 480);
  gtk_widget_set_visible (mute_button, width >= 260);
  gtk_widget_set_visible (fullscreen_button, width >= 180);
  gtk_widget_set_visible (timeline, width >= 140 && duration > 0);
  if (duration > 0 && !dragging)
    {
      gtk_range_set_range (GTK_RANGE (timeline), 0, double (duration) / GST_SECOND);
      gtk_range_set_value (GTK_RANGE (timeline), double (position) / GST_SECOND);
    }
  gint64 displayed = position;
  if (dragging)
    displayed = MIN (gint64 (gtk_range_get_value (GTK_RANGE (timeline)) * GST_SECOND), timeline_limit());
  string time = format_time (displayed);
  if (duration > 0)
    time += " / " + format_time (duration);
  gtk_label_set_text (GTK_LABEL (time_label), time.c_str());

  if (is_paused)
    set_button_icon (play_button, "media-playback-start-symbolic", "Play");
  else
    set_button_icon (play_button, "media-playback-pause-symbolic", "Pause");
  if (is_muted)
    set_button_icon (mute_button, "audio-volume-muted-symbolic", "Unmute");
  else
    set_button_icon (mute_button, "audio-volume-high-symbolic", "Mute");
  if (gtk_window_is_fullscreen (window))
    set_button_icon (fullscreen_button, "view-restore-symbolic", "Leave fullscreen");
  else
    set_button_icon (fullscreen_button, "view-fullscreen-symbolic", "Fullscreen");
}

void
GtkInterface::toggle_fullscreen()
{
  if (window && gtk_widget_get_visible (GTK_WIDGET (window)))
    {
      if (gtk_window_is_fullscreen (window))
        gtk_window_unfullscreen (window);
      else
        gtk_window_fullscreen (window);
    }
}

void
GtkInterface::reset_timeline()
{
  position = duration = 0;
  pending_seek = -1;
  dragging = false;
}

void
GtkInterface::show()
{
  reset_timeline();
  // Wait for the first frame so we can present at the video size.
  video_active = true;
  need_resize_window = true;
  resize_window_if_needed();
}

void
GtkInterface::hide()
{
  video_active = false;
  if (gtk_widget_get_visible (GTK_WIDGET (window)))
    {
      g_clear_handle_id (&cursor_timer, g_source_remove);
      pointer_x = pointer_y = -2;
      gtk_revealer_set_reveal_child (controls, FALSE);
      gtk_widget_set_can_target (GTK_WIDGET (controls), FALSE);
      cancel_window_size();
      if (inhibit_cookie)
        {
          gtk_application_uninhibit (application, inhibit_cookie);
          inhibit_cookie = 0;
        }
      gtk_widget_set_visible (GTK_WIDGET (window), FALSE);
    }
}

void
GtkInterface::end()
{
  if (window)
    {
      hide();
      gtk_window_destroy (window);
      window = nullptr;
      g_clear_object (&application);
    }
}

void
GtkInterface::resize_window_if_needed()
{
  if (!video_active || !need_resize_window)
    return;

  GtkOverlay *overlay = GTK_OVERLAY (gtk_window_get_child (window));
  GtkPicture *picture = GTK_PICTURE (gtk_overlay_get_child (overlay));
  GdkPaintable *paintable = gtk_picture_get_paintable (picture);
  int width = gdk_paintable_get_intrinsic_width (paintable);
  int height = gdk_paintable_get_intrinsic_height (paintable);
  if (width > 0 && height > 0)
    {
      if (!gtk_window_is_fullscreen (window) && !gtk_window_is_maximized (window))
        {
          request_window_size (width, height);
          need_resize_window = false;
        }
      if (!gtk_widget_get_visible (GTK_WIDGET (window)))
        {
          gtk_window_present (window);
          reset_cursor();
          if (application)
            inhibit_cookie = gtk_application_inhibit (application, window, GTK_APPLICATION_INHIBIT_IDLE,
                                                      "Playing a video");
        }
    }
}

// GTK's default window size includes the client-side title bar. Keep
// resize targets in picture coordinates and use the current allocation
// to account for decorations, which can change when leaving fullscreen.
static void
set_picture_size (GtkWindow *window, int width, int height)
{
  GtkWidget *picture = gtk_window_get_child (window);
  int title_height = gtk_widget_get_height (GTK_WIDGET (window)) - gtk_widget_get_height (picture);
  gtk_window_set_default_size (window, width, height + title_height);
}

void
GtkInterface::request_window_size (int width, int height)
{
  GtkWidget *picture = gtk_window_get_child (window);
  if (!gtk_widget_get_mapped (GTK_WIDGET (window)))
    {
      // Before allocation, let GTK add its decorations to the natural
      // size of the picture.
      gtk_window_set_default_size (window, -1, -1);
      return;
    }
  if (!resize_tick && gtk_widget_get_width (picture) == width && gtk_widget_get_height (picture) == height)
    return;

  // A mapped window can ignore the size request: GDK's X11 backend drops a
  // repeat of the size it last requested, and each configure event from the
  // window manager replaces the default size with the current size. Request
  // a slightly different size first, then the video size after the window
  // has taken the first one.
  resize_width = width;
  resize_height = height;
  resize_frames = 0;
  resize_primed = false;
  // Make a distinct request even when the window is one pixel too tall.
  intermediate_height = gtk_widget_get_height (picture) == height + 1 ? height + 2 : height + 1;
  set_picture_size (window, width, intermediate_height);
  if (!resize_tick)
    resize_tick = gtk_widget_add_tick_callback (GTK_WIDGET (window), [] (GtkWidget *, GdkFrameClock *, gpointer data) -> gboolean {
      return static_cast<GtkInterface *> (data)->finish_window_size();
    }, this, nullptr);
}

gboolean
GtkInterface::finish_window_size()
{
  GtkWidget *picture = gtk_window_get_child (window);
  if (gtk_window_is_fullscreen (window) || gtk_window_is_maximized (window))
    {
      resize_tick = 0;
      need_resize_window = true;
      return G_SOURCE_REMOVE;
    }
  bool primed = gtk_widget_get_width (picture) == resize_width &&
                gtk_widget_get_height (picture) == intermediate_height;

  // Wait one frame after the window took the first size, so the window
  // manager's configure event has been processed. Limit the wait to 60 frames.
  if (!resize_primed && primed)
    resize_primed = true;
  else if (resize_primed || ++resize_frames >= 60)
    {
      resize_tick = 0;
      set_picture_size (window, resize_width, resize_height);
      return G_SOURCE_REMOVE;
    }
  else if (resize_frames % 10 == 0)
    {
      // A late configure event (e.g. restoring the size after fullscreen)
      // can replace the first size before the window takes it. Ask again.
      set_picture_size (window, resize_width, intermediate_height);
    }
  return G_SOURCE_CONTINUE;
}

void
GtkInterface::cancel_window_size()
{
  if (resize_tick)
    {
      gtk_widget_remove_tick_callback (GTK_WIDGET (window), resize_tick);
      resize_tick = 0;
    }
}

void
GtkInterface::normal_size()
{
  if (window && gtk_widget_get_visible (GTK_WIDGET (window)))
    {
      // Only leave fullscreen/maximized if needed: on Wayland, these requests
      // make the compositor resend the current size, which overrides ours.
      // The state change notifications call resize_window_if_needed().
      if (gtk_window_is_fullscreen (window))
        gtk_window_unfullscreen (window);
      if (gtk_window_is_maximized (window))
        gtk_window_unmaximize (window);
      need_resize_window = true;
      resize_window_if_needed();
    }
}

void
GtkInterface::set_opacity (double alpha_change)
{
  if (window && gtk_widget_get_visible (GTK_WIDGET (window)))
    {
      double alpha = gtk_widget_get_opacity (GTK_WIDGET (window));
      alpha = CLAMP (alpha + alpha_change, 0.0, 1.0);
      Msg::update_status ("Opacity: %3.1f%%", alpha * 100);
      gtk_widget_set_opacity (GTK_WIDGET (window), alpha);
    }
}

bool
GtkInterface::handle_keypress (guint keyval)
{
  int ch = 0;
  if (keyval > 0 && keyval <= 127)
    ch = keyval;
  else if (key_map.count (keyval))
    ch = key_map.at (keyval);

  if (ch)
    key_handler->process_input (ch);
  return ch != 0;
}

void
GtkInterface::set_title (const string& title)
{
  if (window)
    gtk_window_set_title (window, title.c_str());
}

void
GtkInterface::set_navigation (bool has_previous, bool has_next)
{
  if (window)
    {
      gtk_widget_set_sensitive (previous_button, has_previous);
      gtk_widget_set_sensitive (next_button, has_next);
    }
}

void
GtkInterface::reset_cursor()
{
  gtk_widget_set_cursor (gtk_window_get_child (window), nullptr);
  g_clear_handle_id (&cursor_timer, g_source_remove);
  cursor_timer = g_timeout_add (2000, [] (gpointer data) -> gboolean {
    auto self = static_cast<GtkInterface *> (data);
    if (gtk_widget_get_state_flags (self->timeline) & GTK_STATE_FLAG_ACTIVE)
      return G_SOURCE_CONTINUE;
    // The bar may have appeared under a stationary pointer during the fade.
    GtkWidget *bar = gtk_revealer_get_child (self->controls);
    graphene_rect_t bounds;
    graphene_point_t pointer = { float (self->pointer_x), float (self->pointer_y) };
    if (gtk_revealer_get_reveal_child (self->controls) &&
        gtk_widget_compute_bounds (bar, gtk_window_get_child (self->window), &bounds) &&
        graphene_rect_contains_point (&bounds, &pointer))
      {
        self->cursor_timer = 0;
        return G_SOURCE_REMOVE;
      }
    gtk_revealer_set_reveal_child (self->controls, FALSE);
    gtk_widget_set_can_target (GTK_WIDGET (self->controls), FALSE);
    gtk_widget_set_cursor_from_name (gtk_window_get_child (self->window), "none");
    self->cursor_timer = 0;
    return G_SOURCE_REMOVE;
  }, this);
}
