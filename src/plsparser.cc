// SPDX-License-Identifier: LGPL-2.0-or-later
/* GST123 - GStreamer based command line media player
 * Copyright (C) 2010 Siddhesh Poyarekar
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

#include "plsparser.h"
#include <ctype.h>
#include <cstring>

using std::string;
using std::vector;

using namespace Gst123;

const string PLSParser::type = "audio/x-scpls";

bool
PLSParser::identify (IOStream *stream)
{
  // Trust the content type first
  if (stream->get_content_type() == PLSParser::type)
    return true;

  // Some servers send "[Playlist]"
  if (stream->content_begins_with ("[playlist]", /* ignore_case */ true))
    return true;
  else
    return false;
}

// Parse the playlist
// Currently we are only picking out the file to be played
// and we don't really care about the playlist entry information
// such as the title, artist, etc.
int
PLSParser::parse (vector<string>& list, IOStream *stream)
{
  int ret = 0;

  do
    {
      string curline = stream->get_current_line();

      if (curline == "")
	continue;

      while (!curline.empty() && isspace (curline[0]))
        curline.erase (0, 1);
      // Also strip trailing whitespace, e.g. '\r' from CRLF line endings
      while (!curline.empty() && isspace ((unsigned char) curline.back()))
        curline.pop_back();

      if (curline.substr (0, 4) == "File")
	{
	  size_t pos = curline.find ('=');
	  if (pos == string::npos)
	    continue;

	  pos++;
	  while (pos < curline.size() && isspace ((unsigned char) curline[pos]))
	    pos++;
	  if (pos < curline.size())
	    list.push_back (curline.substr (pos));
	}
    }
  while ((ret = stream->readline()) >= 0);

  return ret == IO_STREAM_EOF ? 0 : stream->get_status();
}

string
PLSParser::str_error (int error)
{
  return "";
}
