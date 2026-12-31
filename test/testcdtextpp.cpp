/*
  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include <cdio++/cdio.hpp>
#include <cstdio>
#include <cstring>

static bool
check_title(CdioCDText *text)
{
  const char *title = text ? text->getConst(CDTEXT_FIELD_TITLE, 0) : NULL;
  if (!title || std::strcmp(title, "Join us now we have the software")) {
    std::fprintf(stderr, "Missing or incorrect CD-Text title\n");
    return false;
  }
  return true;
}

int
main()
{
  CdioDevice device;
  if (!device.open(DATA_DIR "/p1.cue", DRIVER_BINCUE)) {
    std::fprintf(stderr, "Could not open the CD-Text fixture\n");
    return 1;
  }

  /* Direct pointer construction must also leave device metadata alive. */
  {
    CdioCDText borrowed(cdio_get_cdtext(device.getCdIo()));
    if (!check_title(&borrowed))
      return 1;
  }

  CdioCDText *text = device.getCdtext();
  bool ok = check_title(text);
  delete text;
  if (!ok)
    return 1;

  /* Deleting the first wrapper must not invalidate the cached metadata. */
  text = device.getCdtext();
  ok = check_title(text);
  delete text;
  device.close();
  return ok ? 0 : 1;
}
