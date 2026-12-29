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

#ifndef __GST123_IO_STREAM__
#define __GST123_IO_STREAM__

#include <string>
#include <cstdio>
#include <map>

namespace Gst123
{

enum
{
  IO_STREAM_EOF = -1,
  IO_STREAM_ERROR = -2,
  IO_STREAM_BINARY = -3
};

/*
 * I/O Stream classes
 *
 * These are primarily input stream classes that
 * provide a unified way to read from various types of
 * sources. This can be extended to do full I/O once
 * the need for it arises. For now, they're good the
 * way they are.
 *
 * To add a new network I/O source (ftp for example),
 * simply derive a class from GstNetworkStream and define
 * an openStream () that does this:
 *
 * 1) calls the openStream () of the parent class to establish a
 *    connection
 * 2) Do whatever request/responses required for the
 *    higher level protocol and make the stream ready for
 *    input
 */

// Base class for I/O Streams
class IOStream
{
public:
  IOStream();
  virtual ~IOStream();

  int readline (const std::string& separator = "\n");
  bool content_begins_with (const std::string& magic, bool ignore_case = false);
  virtual std::string get_content_type();
  std::string& get_current_line();

  int get_status();
  virtual std::string str_error (int error = 0);
  std::string read_str_error (int error = 0);

protected:
  int fd;
  int status;
  bool bof;
  virtual void open_stream() = 0;

private:
  std::string curline;
  std::string strbuf;
  bool eof;
};

// File I/O
class FileStream : public IOStream
{
public:
  FileStream (const std::string& path);
  ~FileStream();

  std::string str_error (int error = 0);

protected:
  void open_stream();

private:
  std::string path;
};

// Raw Network I/O
class NetworkStream : public IOStream
{
public:
  NetworkStream (const std::string& host, int port);
  ~NetworkStream();

  std::string str_error (int error = 0);

protected:
  std::string host;
  int port;
  bool lookup_error;

  void open_stream();
  std::string net_error (int error);

private:
};

// HTTP I/O stream
class HTTPStream : public NetworkStream
{
public:
  HTTPStream (const std::string& host, int port, const std::string& path);

  std::string get_header_value (const std::string& name);
  std::string get_content_type();

  static std::string get_response (int error);

  std::string str_error (int error = 0);

private:
  std::string path;
  std::map<std::string, std::string> headers;

  bool http_error;

  void setup_http();
  void http_read_headers();
};

// Console I/O
class ConsoleStream : public IOStream
{
public:
  ConsoleStream (FILE *f);

protected:
  void open_stream();
};

}

#endif /* __GST123_IO_STREAM__ */
