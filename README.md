[![Test Build][testing-badge]][testing-url]
[![Version][version-badge]][version-url]

gst123
======

gst123 is a command line media player for linux/unix, implemented in C++.
It is distributed under the [LGPL2 or later](https://github.com/swesterfeld/gst123/blob/master/COPYING) license.

# DESCRIPTION

The program gst123 is designed to be a more flexible command line player
in the spirit of ogg123 and mpg123, based on gstreamer. It plays all file
formats gstreamer supports, so if you have a music collection which
contains different file formats, like flac, ogg and mp3, you can use gst123
to play all your music files.

All video file formats gstreamer can play are also available.

* For a full description, visit the project page:
	http://space.twc.de/~stefan/gst123.php

* To submit bug reports and feature requests, visit:
	https://github.com/swesterfeld/gst123/issues


# REQUIREMENTS

You need a C++ compiler and development files for GStreamer 1.0, GTK 4
and ncurses to build gst123.

Video playback and visualizations on Wayland and X11 require the GStreamer
element `gtk4paintablesink`. Install `gstreamer1.0-gtk4` on Debian/Ubuntu
or `gst-plugin-gtk4` on Arch Linux. To check availability, run

    gst-inspect-1.0 gtk4paintablesink

**Packagers:** Declare the plugin as a runtime dependency. It is loaded
dynamically, so shared library dependency checks can miss it. Native builds
check for the element using `gst-inspect-1.0` during configuration. Cross
builds skip this check. Use `--disable-gtk4paintablesink-check` if the build
environment lacks the runtime plugin or inspection tool.

Without a display or the plugin, gst123 can still play audio. Use
`--novideo` to skip GTK initialization entirely.

# INSTALLATION

In short, gst123 needs to be built and installed with:

	./configure
	make
	make install

[testing-badge]: https://img.shields.io/github/actions/workflow/status/swesterfeld/gst123/testing.yml?style=for-the-badge
[testing-url]: https://github.com/swesterfeld/gst123/actions/workflows/testing.yml
[version-badge]: https://img.shields.io/github/v/release/swesterfeld/gst123?label=version&style=for-the-badge
[version-url]: https://github.com/swesterfeld/gst123/releases
