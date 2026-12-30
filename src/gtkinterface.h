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
#ifndef GST123_GTK_INTERFACE_H
#define GST123_GTK_INTERFACE_H

#include <gtk/gtk.h>
#include <gst/gst.h>
#include "keyhandler.h"
#include <map>
#include <string>

namespace Gst123
{

class GtkInterface
{
  GtkWindow   *window = nullptr;
  KeyHandler  *key_handler = nullptr;
  GtkRevealer *controls = nullptr;
  GtkWidget   *status_label = nullptr;
  GtkWidget   *play_button, *back_button, *forward_button, *mute_button, *fullscreen_button;
  GtkWidget   *previous_button, *next_button;
  GtkWidget   *timeline, *time_label;
  gint64       position = 0, duration = 0;
  gint64       pending_seek = -1;
  bool         dragging = false;
  bool         is_paused = false, is_muted = false;
  guint        cursor_timer = 0;
  double       pointer_x = -2, pointer_y = -2;
  bool         video_active = false;
  bool         need_resize_window = false;
  guint        resize_tick = 0;
  int          resize_width = 0;
  int          resize_height = 0;
  int          intermediate_height = 0;
  int          resize_frames = 0;
  bool         resize_primed = false;

  std::map<int,int> key_map;
  GtkApplication *application = nullptr;
  guint           inhibit_cookie = 0;

  void resize_window_if_needed();
  void request_window_size (int width, int height);
  gboolean finish_window_size();
  void cancel_window_size();
  void create_controls (GtkOverlay *overlay);
  gint64 timeline_limit() const;
  void refresh_controls();
  void reset_cursor();
  bool handle_keypress (guint keyval);

public:
  bool init (GstElement *playbin, KeyHandler *handler);
  bool init_ok() const { return window != nullptr; }
  void end();
  void show();
  void hide();
  void toggle_fullscreen();
  void normal_size();
  void set_opacity (double alpha_change);
  void reset_timeline();
  void update_controls (gint64 pos, gint64 length, bool paused, bool muted);
  void set_title (const std::string& title);
  void set_navigation (bool has_previous, bool has_next);
};

}

#endif
