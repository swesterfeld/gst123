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

#include "iostream.h"
#include "utils.h"
#include <glib.h>
#include <cstring>
#include <errno.h>
#include <unistd.h>

#include <iostream>

using std::cerr;
using std::endl;
using std::string;

using namespace Gst123;

// HTTP header names are case-insensitive, so we store them in lower case
static string
lower_case (const string& str)
{
  g_autofree char *lower = g_ascii_strdown (str.c_str(), -1);
  return lower;
}

HTTPStream::HTTPStream (const string& host, int port, const string& path)
          : NetworkStream (host, port)
{
  this->path = path;
  this->http_error = false;

  // The network barfed. Get out of here
  if (status)
    return;

  setup_http();
  http_read_headers();

  if (status)
    http_error = true;
}

string
HTTPStream::get_content_type()
{
  // Ignore upper/lower case and parameters, e.g. "audio/x-mpegurl; charset=UTF-8"
  string type = get_header_value ("Content-Type");
  return lower_case (type.substr (0, type.find (';')));
}

string
HTTPStream::get_header_value (const string& name)
{
  return headers[lower_case (name)];
}

// Send the HTTP request
void
HTTPStream::setup_http()
{
  string host_header = (port == 80) ? host : string_printf ("%s:%d", host.c_str(), port);
  char *buf = g_strdup_printf ("GET %s HTTP/1.0\r\n"
                               "Host: %s\r\n"
                               "User-Agent: gst123\r\n\r\n",
                               path.c_str(), host_header.c_str());

  int ret = write (fd, buf, strlen (buf));
  g_free (buf);

  if (ret == -1)
    {
      // cerr << "HTTP Request failed: " << strerror (errno) << endl;
      status = -errno;
      return;
    }

}

// Read and parse HTTP headers
void
HTTPStream::http_read_headers()
{
  string line;

  if (readline ("\r\n") < 0)
    return;

  line = get_current_line();

  // Our first line: HTTP <responsecode> <description>
  if (sscanf (line.c_str(), "%*s %3d", &status) != 1)
    status = -1;

  if (status == 200)
    status = 0;

  // HTTP Headers
  while ((readline ("\r\n") > 0))
    {
      string name, value;

      line = get_current_line();
      int sep = line.find (": ");

      name = line.substr (0, sep);
      value = line.substr (sep + 2);

      headers[lower_case (name)] = value;
    }

  // The content starts after the headers
  bof = true;
}

/*
 * Response strings for some basic HTTP response codes
 * The list is not complete, but sufficient for a majority
 * of cases
 */
string
HTTPStream::str_error (int error)
{
  if (!error)
    error = status;

  if (!http_error)
    {
      return net_error (error);
    }
  if (error == IO_STREAM_BINARY)
    return read_str_error (error);
  if (error < -1)
    {
      std::string str = "HTTP: ";
      str += strerror (-error);
      return str;
    }
  else if (error == -1)
    return "HTTP: Invalid Request";

  switch (error)
    {
    case 404:
      return "HTTP: Not Found";
    case 500:
      return "HTTP: Internal Server Error";
    case 401:
    case 403:
      return "HTTP: Forbidden";
    case 301:
    case 302:
      return "HTTP: Content moved to another location";
    default:
      return string_printf ("HTTP: Error code %d", error);
    }
}
