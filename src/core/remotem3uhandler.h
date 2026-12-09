/* This file is part of Clementine.
   Copyright 2026, Triala Boomdeay <bradfordspencer03@gmail.com>

   Clementine is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Clementine is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Clementine.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef CORE_REMOTEM3UHANDLER_H_
#define CORE_REMOTEM3UHANDLER_H_

#include <QIODevice>
#include <QUrl>

#include "core/song.h"

class LibraryBackendInterface;

// Resolves relative entries in a remote M3U playlist against the playlist URL.
class RemoteM3UHandler {
 public:
  explicit RemoteM3UHandler(LibraryBackendInterface* library);

  static bool CanHandle(const QUrl& playlist_url, const QString& content_type);
  SongList Load(QIODevice* device, const QUrl& playlist_url) const;

 private:
  LibraryBackendInterface* library_;
};

#endif  // CORE_REMOTEM3UHANDLER_H_
