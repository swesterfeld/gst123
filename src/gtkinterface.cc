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
  gtk_window_set_child (window, picture);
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
  g_signal_connect (motion, "motion", G_CALLBACK (+[] (GtkEventControllerMotion *, double, double, GtkInterface *self) {
    self->reset_cursor();
  }), this);
  gtk_widget_add_controller (picture, motion);

  GtkCssProvider *provider = gtk_css_provider_new();
  const char *css = "picture.gst123-video { background-color: black; }";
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
GtkInterface::show()
{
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

  GtkPicture *picture = GTK_PICTURE (gtk_window_get_child (window));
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
GtkInterface::reset_cursor()
{
  GtkWidget *picture = gtk_window_get_child (window);
  gtk_widget_set_cursor (picture, nullptr);
  g_clear_handle_id (&cursor_timer, g_source_remove);
  cursor_timer = g_timeout_add (2000, [] (gpointer data) -> gboolean {
    auto self = static_cast<GtkInterface *> (data);
    gtk_widget_set_cursor_from_name (gtk_window_get_child (self->window), "none");
    self->cursor_timer = 0;
    return G_SOURCE_REMOVE;
  }, this);
}
