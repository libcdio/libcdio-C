# Building `libcdio` from git source

Here is software you'll need to build a development version libcdio

- git
- GNU make (or even better "remake")
- autoconf version 2.67 or better
   (which contains programs autoconf and autoreconf)
- automake version 1.11.1 or better
- libtool (for building shared libraries)
- m4 (used by autoconf)
- texinfo (for building documentation)
- help2man (turns help for libcdio standalone programs into manual pages)

This is in addition to the software needed to build starting from a the
source tar. See README-libcdio.md for that additional software.

Older versions of autoconf and automake might work, I've just not
tested that.

The source code lives the [github](https://github.com/libcdio/libcdio.git).
The older GNU Savannah main page is [here](https://savannah.gnu.org/projects/libcdio/).

If you check out the source code, you'll need `git` installed.

Once you have git:

    git clone https://github.com/libcdio/libcdio.git

Change into the libcdio directory that just created and run the "autogen.sh"
shell script:

    cd libcdio
    sh ./autogen.sh

Please see [README-libcdio.md](README-libcdio.md) and follow those instructions starting at step 3.

## Building with Meson

There is also a Meson build, which runs alongside the autotools one and
needs neither autogen.sh nor the autotools: in a git checkout, follow the
Meson steps in [README-libcdio.md](README-libcdio.md#building-with-meson)
as you would in a release. `meson compile -C build doxygen` builds the API
reference when Doxygen is installed.

## Exported symbols

Each library exports exactly the declarations its public headers mark
with `CDIO_PUBLIC`, `ISO9660_PUBLIC` or `UDF_PUBLIC` (see
`include/cdio/export.h`); everything else stays inside the library.
When you add a function or variable to the API, put the right macro in
front of its declaration. Functions only one library uses can be marked
`CDIO_PRIVATE` in its private header. Programs built with MSVC that
link the static libraries must define `CDIO_STATIC`; MinGW needs nothing.

When you add a source file, test or configure check, add it to the
`meson.build` files as well as to the Makefile.am files and configure.ac.
