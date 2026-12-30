// SPDX-License-Identifier: LGPL-2.0-or-later
/* GST123 - GStreamer based command line media player
 * Copyright (C) 2006-2010 Stefan Westerfeld
 * Copyright (C) 2010 أحمد المحمودي (Ahmed El-Mahmoudy)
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
#include <gst/gst.h>
#include <gst/gsttoc.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <time.h>
#include <string.h>
#include <assert.h>
#include <math.h>
#include <locale.h>
#include "glib-extra.h"
#include "config.h"
#include "gtkinterface.h"
#include "terminal.h"
#include "options.h"
#include "playlist.h"
#include "visualization.h"
#include "msg.h"
#include "typefinder.h"
#include "utils.h"
#include <algorithm>
#include <vector>
#include <string>
#include <list>
#include <iostream>

using std::string;
using std::vector;
using std::list;
using std::swap;

using namespace Gst123;

static Terminal     terminal;
static GtkInterface gtk_interface;

/* playbin flags */
enum GstPlayFlags {
  GST_PLAY_FLAG_VIDEO = (1 << 0),
  GST_PLAY_FLAG_AUDIO = (1 << 1),
  GST_PLAY_FLAG_TEXT  = (1 << 2)
};

struct Tags
{
  double timestamp;
  string title;
  string artist;
  string album;
  string date;
  string comment;
  string genre;
  string codec;
  string vcodec;
  guint bitrate;

  Tags() : timestamp (-1), bitrate (0)
  {
  }
};

static int
get_columns()
{
  int   result = 80; /* default */

  FILE *cols = popen ("tput cols", "r");
  char  col_buffer[50];
  char *line = fgets (col_buffer, 50, cols);
  if (line)
    {
      int c = atoi (col_buffer);
      if (c > 30)
        result = c;
    }
  pclose (cols);

  return result;
}

static string
get_basename (const string& path)
{
  char *basename_c = g_path_get_basename (path.c_str());
  string result = basename_c;
  g_free (basename_c);

  return result;
}

static bool
filename2uri (string& uri)
{
  GError *err = NULL;

  char *xuri = g_filename_to_uri (uri.c_str(), NULL, &err);
  uri = xuri;
  g_free (xuri);

  if (err != NULL)
    {
      g_critical ("Unable to convert to URI: %s", err->message);
      g_error_free (err);

      return false;
    }
  return true;
}

static string
uri2filename (const string& uri)
{
  GError *err = NULL;
  char *xfilename = g_filename_from_uri (uri.c_str(), NULL, &err);

  if (err != NULL)
    {
      g_critical ("Unable to convert from URI: %s", err->message);
      g_error_free (err);
    }

  if (xfilename)
    {
      string filename = xfilename;
      g_free (xfilename);

      return filename;
    }
  else
    {
      return ""; // fail
    }
}

static string
unescape_for_display (const string& text)
{
  g_autofree char *decoded = g_uri_unescape_string (text.c_str(), NULL);
  if (decoded && g_utf8_validate (decoded, -1, NULL))
    return decoded;

  // Keep the escaped text if decoding failed or produced invalid UTF-8.
  g_autofree char *fallback = g_utf8_make_valid (text.c_str(), -1);
  return fallback;
}

struct DisplayNames
{
  string display_name;
  string title;
};

static DisplayNames
uri_display_names (const string& uri)
{
  if (uri.substr (0, 5) == "file:")
    {
      string filename = uri2filename (uri);
      g_autofree char *name = filename.empty() ? g_utf8_make_valid (uri.c_str(), -1)
                                              : g_filename_display_name (filename.c_str());
      return { name, get_basename (name) };
    }

  // Split before unescaping so %2F, %3F and %23 remain part of the filename.
  string path = uri.substr (0, uri.find_first_of ("?#"));
  return { unescape_for_display (uri), unescape_for_display (get_basename (path)) };
}

Options options;

struct Chapter
{
  gint64 start_time;
  string title;
};

struct Player : public KeyHandler
{
  vector<string> uris;
  vector<guint>  history;         // indices of past, current and upcoming tracks
  size_t         history_pos = 0; // one past the current track

  GstElement   *playbin;
  GMainLoop    *loop;

  int           cols;
  Tags          tags;
  GstState      last_state = GST_STATE_NULL;
  bool          resume_after_drag = false;
  bool          skip_pending = false; // seek to skip position once the file is ready
  string        old_tag_chapter_str;

  double        playback_rate;
  double        playback_rate_step;

  enum
  {
    KEEP_CODEC_TAGS,
    RESET_ALL_TAGS
  };
  vector<Chapter> chapters;
  void
  reset_tags (int which_tags)
  {
    Tags old_tags = tags;
    tags = Tags();

    if (which_tags == KEEP_CODEC_TAGS)		/* otherwise: RESET_ALL_TAGS */
      {
	tags.codec    = old_tags.codec;
	tags.vcodec   = old_tags.vcodec;
	tags.bitrate  = old_tags.bitrate;
      }
    else
      {
        old_tag_chapter_str = "";
      }
  }

  void
  add_uri (string uri)
  {
    if (!gst_uri_is_valid (uri.c_str()))
      {
	if (!g_path_is_absolute (uri.c_str()))
	  uri = g_get_current_dir() + string (G_DIR_SEPARATOR + uri);

        if (!filename2uri (uri))
          return;
      }
    uris.push_back (uri);
  }

  void
  set_subtitle (string uri)
  {
    if (!gst_uri_is_valid (uri.c_str()))
      {
        if (!g_path_is_absolute (uri.c_str()))
          uri = g_get_current_dir() + string (G_DIR_SEPARATOR + uri);

        if (!filename2uri (uri))
          return;
      }
    g_object_set (G_OBJECT (playbin), "suburi", uri.c_str(), NULL);
  }

  string
  make_n_char_string (string s, guint n)
  {
    s = strip_control_chars (s);
    if (s.size() > n)
      s.resize (n);
    else
      {
	while (s.size() < n)
	  s += " ";
      }
    return s;
  }
  string
  format_tags()
  {
    string tag_str;

    if (tags.title != "" || tags.artist != "")
      tag_str += make_n_char_string ("Title   : " + tags.title, cols / 2 - 1) + " " +
                 make_n_char_string ("Artist  : " + tags.artist, cols / 2 - 1) + "\n";

    if (tags.album != "" || tags.genre != "")
      tag_str += make_n_char_string ("Album   : " + tags.album, cols / 2 - 1) + " " +
	         make_n_char_string ("Genre   : " + tags.genre, cols / 2 - 1) + "\n";

    if (tags.comment != "" || tags.date != "")
      tag_str += make_n_char_string ("Comment : " + tags.comment, cols / 2 - 1) + " " +
	         make_n_char_string ("Date    : " + tags.date, cols / 2 - 1) + "\n";

    if (tags.codec != "" || tags.vcodec != "")
      tag_str += make_n_char_string ("Codec   : " + tags.codec + " (audio) " + ((tags.vcodec != "") ? tags.vcodec + " (video)":""), cols / 2 - 1) + "\n";

    return tag_str;
  }

  string
  format_chapters()
  {
    string chapter_str;
    if (chapters.size())
      chapter_str = "\n";
    for (vector<Chapter>::const_iterator chapter_it = chapters.begin(); chapter_it != chapters.end(); chapter_it++)
      {
        guint start_ms = (chapter_it->start_time % GST_SECOND) / 1000000;
        guint start_sec = chapter_it->start_time / GST_SECOND;
        guint start_min = start_sec / 60;
        chapter_str += string_printf ("%01u:%02u:%02u.%02u %s\n", start_min / 60, start_min % 60, start_sec % 60, start_ms / 10,
                                      strip_control_chars (chapter_it->title).c_str());
      }
    return chapter_str;
  }

  void
  display_tags_and_chapters()
  {
    if (tags.timestamp > 0)
      if (get_time() - tags.timestamp > 0.5) /* allows us to wait a bit for more tags */
	{
          /* we only display new tags/chapters if any of the tags or chapters changed */
          string tag_chapter_str = format_tags() + format_chapters();
          if (tag_chapter_str != old_tag_chapter_str)
            {
	      overwrite_time_display();
	      Msg::print ("\n%s\n", tag_chapter_str.c_str());
              old_tag_chapter_str = tag_chapter_str;
            }

          /* older gst123 versions use reset_tags (KEEP_CODEC_TAGS); here, but for some
           * streams this results in duplicated tags output
           */
	}
  }

  void
  overwrite_time_display()
  {
    for (int i = 0; i < cols; i++)
      Msg::print (" ");
    Msg::print ("\r");
  }

  void
  refill_history()
  {
    const size_t start = history.size();
    for (guint i = 0; i < uris.size(); i++)
      history.push_back (i);

    // Fisher–Yates shuffle of the new round only.
    if (options.shuffle)
      for (guint i = 0; i < uris.size(); i++)
        {
          guint j = g_random_int_range (i, uris.size());
          swap (history[start + i], history[start + j]);
        }
  }

  void
  remove_current_uri()
  {
    assert (history_pos > 0);
    const guint track = history[history_pos - 1];
    uris.erase (uris.begin() + track);

    // Remove this playlist entry from every round and adjust shifted indices.
    history_pos -= std::count (history.begin(), history.begin() + history_pos, track);
    history.erase (std::remove (history.begin(), history.end(), track), history.end());
    for (auto& index : history)
      if (index > track)
        index--;
  }

  bool
  is_image_file (const string& uri)
  {
    if (uri.substr (0, 5) == "file:")
      {
        /* convert uri "file:///foo/bar" to path "/foo/bar" */
        string filename = uri2filename (uri);
        if (filename != "")
          {
            TypeFinder tf (filename);
            if (tf.type() == "image")
              return true;
          }
      }
    return false;
  }

  void
  play_previous()
  {
    if (history_pos > 1)
      {
        history_pos--;
        play_current();
      }
  }

  void
  play_next()
  {
    for (;;)
      {
        if (history_pos == history.size() && options.repeat)
          refill_history();
        if (history_pos == history.size())
          {
            if (options.repeat)
              Msg::print ("No files remaining in playlist.\n");
            quit();
            return;
          }

        const string& uri = uris[history[history_pos++]];
        if (is_image_file (uri))
          {
            overwrite_time_display();
            Msg::print ("\nSkipping image %s\n", strip_control_chars (uri).c_str());
            remove_current_uri();
            continue;
          }

        // Retain up to 1000 previous tracks without dropping upcoming ones.
        if (history_pos > 1001)
          {
            history.erase (history.begin());
            history_pos--;
          }
        play_current();
        return;
      }
  }

  void
  play_current()
  {
    resume_after_drag = false;
    playback_rate = 1.0; // GStreamer starts each file at normal speed
    gtk_interface.reset_timeline();
    reset_tags (RESET_ALL_TAGS);
    chapters.clear();

    const string& uri = uris[history[history_pos - 1]];
    cols = get_columns();
    overwrite_time_display();

    const auto names = uri_display_names (uri);
    Msg::print ("\nPlaying %s\n", strip_control_chars (names.display_name).c_str());
    gtk_interface.set_title (names.title);
    // Update right away, so that a quick second click on "next" can't quit the player.
    gtk_interface.set_navigation (history_pos > 1, history_pos < history.size() || options.repeat);

    gst_element_set_state (playbin, GST_STATE_NULL);
    g_object_set (G_OBJECT (playbin), "uri", uri.c_str(), NULL);
    if (!options.subtitle)
      {
        string suburi = guess_subtitle (uri);
        if (!suburi.empty())
          g_object_set (G_OBJECT (playbin), "suburi", suburi.c_str(), NULL);
        else
          g_object_set (G_OBJECT (playbin), "suburi", NULL, NULL);
      }
    skip_pending = options.skip > 0;
    gst_element_set_state (playbin, GST_STATE_PLAYING);
  }

  string
  guess_subtitle (string uri)
  {
    string suburi = uri;
    unsigned extpos = suburi.rfind ('.'); // File extension position

    if (extpos < suburi.length() - 1)
      suburi.replace (extpos+1, suburi.npos, "srt");
    else
      suburi = "";

    return suburi;
  }

  void
  seek_from_timeline (gint64 position, bool at_end, bool dragging) override
  {
    // At the right edge, even a seek just short of EOS would soon advance
    // the playlist. Resume only if the same drag moves back into the file.
    if (at_end)
      {
        GstState state, pending;
        gst_element_get_state (playbin, &state, &pending, 0);
        if ((pending == GST_STATE_VOID_PENDING ? state : pending) == GST_STATE_PLAYING)
          {
            resume_after_drag = dragging;
            gst_element_set_state (playbin, GST_STATE_PAUSED);
          }
      }
    seek (position);
    if (!at_end && resume_after_drag)
      gst_element_set_state (playbin, GST_STATE_PLAYING);
    if (!at_end || !dragging)
      resume_after_drag = false;
  }

  bool
  seek (gint64 new_pos)
  {
//    overwrite_time_display();

    // * seekflag:
    //   GST_SEEK_FLAG_NONE     no flag
    //   GST_SEEK_FLAG_FLUSH    flush pipeline
    //   GST_SEEK_FLAG_ACCURATE accurate position is requested, this might be considerably slower for some formats.
    //   GST_SEEK_FLAG_KEY_UNIT seek to the nearest keyframe. This might be faster but less accurate.
    //   GST_SEEK_FLAG_SEGMENT  perform a segment seek.
    //   GST_SEEK_FLAG_SKIP     when doing fast foward or fast reverse
    //   playback, allow elements to skip frames instead of generating all
    //   frames. Since 0.10.22.
    // * seek position: multiply with GST_SECOND to convert seconds to nanoseconds or with
    //   GST_MSECOND to convert milliseconds to nanoseconds.

    if (new_pos < 0)
      new_pos = 0;

    // Use *_SET and a position for both start and stop, otherwise quick
    // changes (forward, backward, forward), can leave stop_pos as the reverse
    // start_pos and once playing forward reaches that point playback stops.
    gint64 start_pos;
    gint64 stop_pos;
    if (playback_rate >= 0)
      {
        start_pos = new_pos;
        stop_pos = GST_CLOCK_TIME_NONE;
      }
    else
      {
        // when playing in reverse it is from stop to start
        start_pos = 0;
        stop_pos = new_pos;
      }
    return gst_element_seek (playbin, playback_rate, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH,
                             GST_SEEK_TYPE_SET, start_pos, GST_SEEK_TYPE_SET, stop_pos);
  }

  bool
  relative_seek (double displacement)
  {
    gint64 cur_pos;
    if (!gst_element_query_position (playbin, GST_FORMAT_TIME, &cur_pos))
      return false; // position not known, i.e. playback has not started yet

    double new_pos_sec = cur_pos * (1.0 / GST_SECOND) + displacement;
    return seek (new_pos_sec * GST_SECOND);
  }

  void
  set_playback_rate (double rate)
  {
    const double old_rate = playback_rate;

    playback_rate = rate;
    if (!relative_seek (0))
      playback_rate = old_rate; // not supported, e.g. reverse playback for some formats

    Msg::update_status ("Playback Rate: %.2fx", playback_rate);
  }

  void
  toggle_pause()
  {
    if (last_state == GST_STATE_PAUSED) {
      gst_element_set_state (playbin, GST_STATE_PLAYING);
    }
    else if (last_state == GST_STATE_PLAYING) {
      gst_element_set_state (playbin, GST_STATE_PAUSED);
    }
  }

  void
  set_volume (gdouble volume_change)
  {
    gdouble cur_volume;
    g_object_get (G_OBJECT (playbin), "volume", &cur_volume, NULL);
    cur_volume += volume_change;

    Msg::update_status ("Volume: %4.1f%%", cur_volume * 100);

    if ((cur_volume >= 0) && (cur_volume <= 10))
      g_object_set (G_OBJECT (playbin), "volume", cur_volume, NULL);
  }

  void
  set_alpha (double alpha_change)
  {
    gtk_interface.set_opacity (alpha_change);
  }

  void
  mute_unmute()
  {
    gboolean mute;
    g_object_get (G_OBJECT (playbin), "mute", &mute, NULL);
    g_object_set (G_OBJECT (playbin), "mute", !mute, NULL);
  }

  void
  toggle_fullscreen()
  {
    gtk_interface.toggle_fullscreen();
  }

  void
  toggle_subtitle()
  {
    int flags;
    g_object_get (G_OBJECT (playbin), "flags", &flags, NULL);
    g_object_set (G_OBJECT (playbin), "flags", flags ^ GST_PLAY_FLAG_TEXT, NULL);

    Msg::update_status ("Subtitles: %s", (flags & GST_PLAY_FLAG_TEXT) ? "off" : "on");
  }

  void
  normal_size()
  {
    gtk_interface.normal_size();
  }

  void
  quit()
  {
    // End with a newline to preserve the time so the user knows where they
    // left off.
    Msg::print ("\n\n");

    gst_element_set_state (playbin, GST_STATE_NULL);
    if (loop)
      g_main_loop_quit (loop);
  }

  void update_chapters (GstToc *toc);

  guint
  query_chapter()
  {
    guint i;
    vector<Chapter>::const_iterator chapter_it;
    gint64 cur_pos = 0;
    gst_element_query_position (playbin, GST_FORMAT_TIME, &cur_pos);

    for (i = 0, chapter_it = chapters.begin(); chapter_it != chapters.end(); chapter_it++, i++)
      {
        if (cur_pos < chapter_it->start_time)
          break;
      }
    if (i > 0)
      return (i-1);
    else
      return (0);
  }

  void
  seek_chapter (guint n)
  {
    Chapter chapter;

    if (n >= chapters.size())
      return;
    chapter = chapters[n];
    seek (chapter.start_time);
  }

  void process_input (int key);
  void print_keyboard_help();
  void add_uri_or_directory (const string& name);

  Player() : playbin (0), loop(0)
  {
    playback_rate = 1.0;
    playback_rate_step = pow (2, 1.0 / 7); // approximately 10%, but 7 steps will make playback rate double
    cols = get_columns();
  }
};

static void
collect_tags (const GstTagList *tag_list,
              const gchar *tag,
	      gpointer user_data)
{
  Tags& tags = *(Tags *) user_data;
  g_autofree char *value = nullptr;
  if (strcmp (tag, GST_TAG_TITLE) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_TITLE, &value))
    tags.title = value;
  if (strcmp (tag, GST_TAG_ARTIST) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_ARTIST, &value))
    tags.artist = value;
  if (strcmp (tag, GST_TAG_ALBUM) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_ALBUM, &value))
    tags.album = value;
  if (strcmp (tag, GST_TAG_GENRE) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_GENRE, &value))
    tags.genre = value;
  if (strcmp (tag, GST_TAG_COMMENT) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_COMMENT, &value))
    tags.comment = value;
  if (strcmp (tag, GST_TAG_AUDIO_CODEC) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_AUDIO_CODEC, &value))
    tags.codec = value;
  if (strcmp (tag, GST_TAG_BITRATE) == 0)
    gst_tag_list_get_uint (tag_list, GST_TAG_BITRATE, &tags.bitrate);
  if (strcmp (tag, GST_TAG_VIDEO_CODEC) == 0 && gst_tag_list_get_string (tag_list, GST_TAG_VIDEO_CODEC, &value))
    tags.vcodec = value;

  if (strcmp (tag, GST_TAG_DATE) == 0)
    {
      GDate *date = NULL;
      gst_tag_list_get_date (tag_list, GST_TAG_DATE, &date);

      char outstr[200];
      if (g_date_strftime (outstr, sizeof (outstr), "%Y", date))
	tags.date = outstr;
      g_date_free (date);
    }
}

static void
collect_element (const GValue *evalue, gpointer list_ptr)
{
  /* seems that if we use push_front, the pipeline gets displayed in the
   * right order; but I don't know if thats a guarantee of an accident
   */
  GstElement *element = GST_ELEMENT (g_value_get_object (evalue));
  list<GstElement *>& elements = *(list<GstElement*> *)list_ptr;
  gst_object_ref (element);
  elements.push_front (element);
}

static string
collect_print_elements (GstElement *parent, const list<GstElement*>& elements)
{
  string child_elements;
  for (list<GstElement *>::const_iterator i = elements.begin(); i != elements.end(); i++)
    {
      GstElement *child = *i;
      if (GST_ELEMENT_PARENT (child) == parent)
	{
	  child_elements += " ";
	  child_elements += collect_print_elements (child, elements);
	}
    }

  string element_name = G_OBJECT_TYPE_NAME (parent);
  if (child_elements != "")
    return element_name + " (" + child_elements + " )";
  else
    return element_name;
}

void
Player::update_chapters (GstToc *toc)
{
  chapters.clear();

  GList *entries = gst_toc_get_entries (toc);
  while (entries)
    {
      const auto *entry = static_cast<const GstTocEntry *> (entries->data);
      auto type = gst_toc_entry_get_entry_type (entry);
      // Follow the first edition rather than combining alternate timelines.
      if (type == GST_TOC_ENTRY_TYPE_CHAPTER || (entries->next && type != GST_TOC_ENTRY_TYPE_EDITION))
        break;
      entries = gst_toc_entry_get_sub_entries (entry);
    }
  if (entries)
    {
      for (GList *l = entries; l != NULL; l = l->next)
        {
          GstTocEntry *entry = (GstTocEntry *)(l->data);

          if (gst_toc_entry_get_entry_type (entry) == GST_TOC_ENTRY_TYPE_CHAPTER)
            {
              gint64 start, stop;
              if (gst_toc_entry_get_start_stop_times (entry, &start, &stop))
                {
                  Chapter chapter;
                  chapter.start_time = start;

                  GstTagList *tag_list = gst_toc_entry_get_tags (entry);
                  const gchar *title;
                  if (tag_list && gst_tag_list_peek_string_index (tag_list, GST_TAG_TITLE, 0, &title))
                    chapter.title = title;
                  chapters.push_back (chapter);
                }
            }
        }
    }
}

static gboolean
my_bus_callback (GstBus * bus, GstMessage * message, gpointer data)
{
  Player& player = *(Player *) data;
  switch (GST_MESSAGE_TYPE (message)) {
    case GST_MESSAGE_ERROR: {
      GError *err = NULL;
      gchar *debug = NULL;

      gst_message_parse_error (message, &err, &debug);
      player.overwrite_time_display();
      g_print ("Error: %s\n", err ? strip_control_chars (err->message).c_str() : "<NULL Error>");
      g_error_free (err);
      g_free (debug);

      g_print ("=> file cannot be played and will be removed from playlist\n\n");
      player.remove_current_uri();
      player.play_next();
      break;
    }
    case GST_MESSAGE_EOS:
      /* end-of-stream */
      player.play_next();
      break;
    case GST_MESSAGE_ASYNC_DONE:
      /* file is ready: seeking is possible now */
      if (player.skip_pending)
        {
          player.skip_pending = false;
          player.seek (options.skip * GST_SECOND);
        }
      break;
    case GST_MESSAGE_TAG:
      {
	GstTagList *tag_list = NULL;
	gst_message_parse_tag (message, &tag_list);
	gst_tag_list_foreach (tag_list, collect_tags, &player.tags);
	gst_tag_list_free (tag_list);
	player.tags.timestamp = get_time();
      }
      break;
    case GST_MESSAGE_STATE_CHANGED:
      {
	GstState state = GST_STATE (player.playbin);
	if (options.verbose && player.last_state != GST_STATE_PLAYING && state == GST_STATE_PLAYING)
	  {
	    list<GstElement *> elements;

	    GstIterator *iterator = gst_bin_iterate_recurse (GST_BIN (player.playbin));
	    gst_iterator_foreach (iterator, collect_element, &elements);

	    string print_elements = collect_print_elements (GST_ELEMENT (player.playbin), elements);
	    player.overwrite_time_display();
	    Msg::print ("\ngstreamer pipeline contains: %s\n", print_elements.c_str());

            list<GstElement *>::iterator it;
            for (it = elements.begin(); it != elements.end(); it++)
              gst_object_unref (*it);
	  }
	player.last_state = state;
      }
      break;
    case GST_MESSAGE_TOC:
      {
        GstToc *toc;
        gst_message_parse_toc (message, &toc, NULL);
        if (toc)
          {
            if (gst_toc_get_scope (toc) == GST_TOC_SCOPE_GLOBAL)
              player.update_chapters (toc);

            gst_toc_unref (toc);
          }
      }
      break;
    default:
      /* unhandled message */
      break;
  }

  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_STREAM_START)
    {
      /* show window if necessary (number of video streams > 0 || visualization) */
      int n_video = 0;
      int flags;
      GstElement *vis_plugin = NULL;
      g_object_get (player.playbin, "n-video", &n_video, NULL);
      g_object_get (player.playbin, "flags", &flags, NULL);
      g_object_get (player.playbin, "vis-plugin", &vis_plugin, NULL);

      if (gtk_interface.init_ok())
        {
          if ((flags & GST_PLAY_FLAG_VIDEO) && (n_video || vis_plugin))
            gtk_interface.show();
          else
            gtk_interface.hide();
        }
      if (vis_plugin)
        gst_object_unref (vis_plugin);
    }

  /* remove message from the queue */
  return TRUE;
}

static void
sigint_handler (int signum)
{
  g_usignal_notify (signum);
}

static gboolean
sigint_usr_code (gint8    usignal,
                 gpointer data)
{
  static double last_int = 0;

  Player& player = *(Player *)data;
  double now = get_time();
  double elapsed_ms = (now - last_int) * 1000;
  if (elapsed_ms > 0 && elapsed_ms < 500)
    player.quit();
  else
    player.play_next();
  last_int = now;

  return TRUE;
}

static gboolean
cb_print_position (gpointer *data)
{
  Player& player = *(Player *)data;
  gint64 pos = -1, len = -1;

  player.display_tags_and_chapters();
  gboolean mute;
  g_object_get (player.playbin, "mute", &mute, NULL);
  bool pause = player.last_state == GST_STATE_PAUSED;

  if (gst_element_query_position (player.playbin, GST_FORMAT_TIME, &pos) &&
      gst_element_query_duration (player.playbin, GST_FORMAT_TIME, &len))
    {
      guint pos_ms = (pos % GST_SECOND) / 1000000;
      guint len_ms = (len % GST_SECOND) / 1000000;
      guint pos_sec = pos / GST_SECOND;
      guint len_sec = len / GST_SECOND;
      guint pos_min = pos_sec / 60;
      guint len_min = len_sec / 60;

      player.overwrite_time_display();
      Msg::print ("\rTime: %01u:%02u:%02u.%02u", pos_min / 60, pos_min % 60, pos_sec % 60, pos_ms / 10);
      if (len > 0)   /* streams (i.e. http) have len == -1 */
        Msg::print (" of %01u:%02u:%02u.%02u", len_min / 60, len_min % 60, len_sec % 60, len_ms / 10);

      string message = Msg::status();
      if (message != "")
        {
          Msg::print (" | %s", message.c_str());
        }
      else
        {
          /* only print bitrate if no status message needs to be shown, in
           * order to avoid too long output lines
           */
          if (player.tags.bitrate > 0)
            Msg::print (" | Bitrate: %.1f kbit/sec", player.tags.bitrate / 1000.);
        }

      string status, blanks;
      // Print [MUTED] if sound is muted:
      if (mute)
        status += " [MUTED]";
      else
        blanks += "        ";

      // Print [PAUSED] if paused:
      if (pause)
        status += " [PAUSED]";
      else
        blanks += "         ";
      Msg::print ("%s%s\r", status.c_str(), blanks.c_str());
      Msg::flush();
    }
  gtk_interface.update_controls (pos, len, pause, mute);

  /* call me again */
  return TRUE;
}

static gboolean
idle_start_player (gpointer *data)
{
  Player& player = *(Player *)data;

  player.play_next();

  /* do not call me again */
  return FALSE;
}


enum FileInfo { FI_DIR, FI_REG, FI_OTHER, FI_ERROR };

static inline FileInfo
file_info (const string& path)
{
  struct stat st;

  if (lstat (path.c_str(), &st) == 0)
    {
      if (S_ISDIR (st.st_mode))
        return FI_DIR;
      else if (S_ISREG (st.st_mode))
        return FI_REG;
      else
        {
          if (stat (path.c_str(), &st) == 0 && S_ISREG (st.st_mode))
            return FI_REG;
          else
            return FI_OTHER;
        }
    }
  return FI_ERROR;
}

static vector<string>
crawl (const string& path)
{
  vector<string> results;

  GDir *dir = g_dir_open (path.c_str(), 0, NULL);
  if (dir)
    {
      const char *name;

      while ((name = g_dir_read_name (dir)))
        {
          char *full_name = g_build_filename (path.c_str(), name, NULL);
          FileInfo finfo = file_info (full_name);

          if (finfo == FI_DIR)
            {
              vector<string> subdir_files = crawl (full_name);
              results.insert (results.end(), subdir_files.begin(), subdir_files.end());
            }
          else if (finfo == FI_REG)
            {
              results.push_back (full_name);
            }
          g_free (full_name);
        }
      g_dir_close (dir);
    }
  return results;
}

/*
 * handle user input
 */
void
Player::process_input (int key)
{
  switch (key)
    {
      case KEY_HANDLER_RIGHT:
        relative_seek (10);
        break;
      case KEY_HANDLER_LEFT:
        relative_seek (-10);
        break;
      case KEY_HANDLER_UP:
        relative_seek (60);
        break;
      case KEY_HANDLER_DOWN:
        relative_seek (-60);
        break;
      case KEY_HANDLER_PAGE_UP:
        relative_seek (600);
        break;
      case KEY_HANDLER_PAGE_DOWN:
        relative_seek (-600);
        break;
      case 'Q':
      case 'q':
        quit();
        break;
      case ' ':
        toggle_pause();
        break;
      case '+':
        set_volume (0.1);
        break;
      case '-':
        set_volume (-0.1);
        break;
      case 'A':
        set_alpha (0.1);
        break;
      case 'a':
        set_alpha (-0.1);
        break;
      case 'M':
      case 'm':
        mute_unmute();
        break;
      case 'F':
      case 'f':
        toggle_fullscreen();
        break;
      case 'S':
      case 's':
        toggle_subtitle();
        break;
      case 'P':
      case 'p':
        play_previous();
        break;
      case 'N':
      case 'n':
        play_next();
        break;
      case '1':
        normal_size();
        break;
      case 'r':
        set_playback_rate (playback_rate * -1);
        break;
      case KEY_HANDLER_BACKSPACE:
        set_playback_rate (1);
        break;
      case '[':
        set_playback_rate (playback_rate / playback_rate_step);
        break;
      case ']':
        set_playback_rate (playback_rate * playback_rate_step);
        break;
      case '{':
        set_playback_rate (playback_rate / 2);
        break;
      case '}':
        set_playback_rate (playback_rate * 2);
        break;
      case '>':
        {
          guint cur_chapter = query_chapter();
          seek_chapter (cur_chapter + 1);
        }
        break;
      case '<':
        {
          guint cur_chapter = query_chapter();
          if (cur_chapter > 0)
            seek_chapter (cur_chapter - 1);
        }
        break;
      case '?':
        print_keyboard_help();
        break;
    }
}

void
Player::print_keyboard_help()
{
  overwrite_time_display();

  printf ("\n\n");
  printf ("==================== gst123 keyboard commands =======================\n");
  printf ("   cursor left/right    -     seek 10 seconds backwards/forwards\n");
  printf ("   cursor down/up       -     seek 1  minute  backwards/forwards\n");
  printf ("   page down/up         -     seek 10 minute  backwards/forwards\n");
  printf ("   space                -     toggle pause\n");
  printf ("   +/-                  -     increase/decrease volume by 10%%\n");
  printf ("   m                    -     toggle mute/unmute\n");
  printf ("   f                    -     toggle fullscreen (only for videos)\n");
  printf ("   1                    -     normal video size (only for videos)\n");
  printf ("   A/a                  -     increase/decrease opacity by 10%% (only for videos)\n");
  printf ("   s                    -     toggle subtitles  (only for videos)\n");
  printf ("   r                    -     reverse playback\n");
  printf ("   [ ]                  -     playback rate 10%% slower/faster\n");
  printf ("   { }                  -     playback rate 2x slower/faster\n");
  printf ("   < >                  -     jump to previous/next chapter\n");
  printf ("   Backspace            -     playback rate 1x\n");
  printf ("   p                    -     play previous file\n");
  printf ("   n                    -     play next file\n");
  printf ("   q                    -     quit gst123\n");
  printf ("   ?                    -     this help\n");
  printf ("=====================================================================\n");
  printf ("\n\n");
}

void
Player::add_uri_or_directory (const string& name)
{
  if (file_info (name) == FI_DIR)          // => play all files in this dir
    {
      vector<string> uris = crawl (name);
      for (vector<string>::const_iterator ui = uris.begin(); ui != uris.end(); ui++)
        add_uri (*ui);
    }
  else
    {
      add_uri (name);
    }
}

/* everything that is not a valid URI is treated as a local path by Player::add_uri */
static bool
is_local (const string& uri)
{
  return !gst_uri_is_valid (uri.c_str()) || gst_uri_has_protocol (uri.c_str(), "file");
}

gint
main (gint   argc,
      gchar *argv[])
{
  // Avoid repeated Vulkan warnings in the terminal unless the user chose a renderer.
  g_setenv ("GSK_RENDERER", "gl", FALSE);

  setlocale (LC_CTYPE, "");

  Player player;

  /* Setup options */
  options.parse (argc, argv);

  /* init GStreamer */
  gst_init (&argc, &argv);

  if (options.print_visualization_list)
    {
      Visualization::print_visualization_list();
      return 0;
    }

  player.loop = g_main_loop_new (NULL, FALSE);

  /* set up */
  if (options.uris)
    {
      for (int i = 0; options.uris[i]; i++)
        player.add_uri_or_directory (options.uris[i]);
    }

  for (list<string>::iterator pi = options.playlists.begin(); pi != options.playlists.end(); pi++)
    {
      Playlist pls (*pi);

      if (!pls.is_valid())
        {
          std::cerr << "Could not load playlist " << strip_control_chars (*pi) << std::endl;
          return -1;
        }

      int n_ignored = 0;

      char *playlist_dirname = g_path_get_dirname (pi->c_str());
      for (unsigned int i = 0; i < pls.size(); i++)
        {
          if ((pls[i].find (":") == string::npos) && !g_path_is_absolute (pls[i].c_str()))
            {
              char *filename = g_build_filename (playlist_dirname, pls[i].c_str(), NULL);
              player.add_uri_or_directory (filename);
              g_free (filename);
            }
          else if (pls.is_remote() && is_local (pls[i]))
            {
              // a remote playlist must not access local files
              n_ignored++;
            }
          else
            player.add_uri_or_directory (pls[i].c_str());
        }
      g_free (playlist_dirname);

      if (n_ignored)
        std::cerr << "Ignored " << n_ignored << " local path(s) in playlist " << strip_control_chars (*pi) << std::endl;
    }
  /* make sure we have a URI */
  if (player.uris.empty())
    {
      /* Don't print usage if a playlist was provided */
      if (!options.playlists.size())
        printf ("%s", options.usage.c_str());
      return -1;
    }
  player.refill_history();
  player.playbin = gst_element_factory_make ("playbin", "play");
  if (options.novideo || !gtk_interface.init (player.playbin, &player))
    {
      GstElement *fakesink = gst_element_factory_make ("fakesink", "novid");
      g_object_set (G_OBJECT (player.playbin), "video-sink", fakesink, NULL);

      /* this is more efficient because it avoids decoding the video stream */
      int flags;
      g_object_get (player.playbin, "flags", &flags, NULL);
      g_object_set (player.playbin, "flags", flags & ~GST_PLAY_FLAG_VIDEO, NULL);
    }
  if (options.visualization)
    {
      if (!Visualization::setup (player.playbin))
        {
          printf ("visualization plugin %s not found\n", options.visualization);
          return -1;
        }
    }
  if (options.audio_output)
    {
      char *audio_driver = strtok (options.audio_output, "=");
      char *audio_device = strtok (NULL, "");
      GstElement *audio_sink = NULL;
      if (audio_driver)
        {
          if (strcmp (audio_driver, "alsa") == 0)
            audio_sink = gst_element_factory_make ("alsasink", "alsaaudioout");
          else if (strcmp (audio_driver, "oss") == 0)
            audio_sink = gst_element_factory_make ("osssink", "ossaudioout");
          else if (strcmp (audio_driver, "jack") == 0)
            audio_sink = gst_element_factory_make ("jackaudiosink", "jackaudioout");
          else if (strcmp (audio_driver, "pulse") == 0)
            audio_sink = gst_element_factory_make ("pulsesink", "pulseaudioout");
          else if (strcmp (audio_driver, "none") == 0)
            audio_sink = gst_element_factory_make ("fakesink", "fakeaudioout");
          else
            {
              printf ("%s: unknown audio driver %s\n", argv[0], audio_driver);
              return -1;
            }
        }
      if (audio_sink)
        {
          if (audio_device)
            g_object_set (G_OBJECT (audio_sink), "device", audio_device, NULL);
          g_object_set (G_OBJECT (player.playbin), "audio-sink", audio_sink, NULL);
        }
    }
  if (options.initial_volume >= 0)
    {
      g_object_set (G_OBJECT (player.playbin), "volume", options.initial_volume / 100, NULL);
    }
  if (options.subtitle)
    {
      player.set_subtitle (options.subtitle);
    }

  /* Setup callbacks */
  GstBus *bus = gst_pipeline_get_bus (GST_PIPELINE (player.playbin));
  gst_bus_add_watch (bus, my_bus_callback, &player);
  gst_object_unref (bus);

  g_timeout_add (130, (GSourceFunc) cb_print_position, &player);
  g_idle_add ((GSourceFunc) idle_start_player, &player);
  signal (SIGINT, sigint_handler);
  g_usignal_add (SIGINT, sigint_usr_code, &player);

  /* now run */
  terminal.init (player.loop, &player);
  g_main_loop_run (player.loop);
  terminal.end();

  /* also clean up */
  gst_element_set_state (player.playbin, GST_STATE_NULL);
  gst_object_unref (GST_OBJECT (player.playbin));
  gtk_interface.end();

  return 0;
}
