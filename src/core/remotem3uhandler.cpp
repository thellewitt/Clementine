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

#include "core/remotem3uhandler.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>
#include <QTextStream>

#include "playlistparsers/m3uparser.h"

RemoteM3UHandler::RemoteM3UHandler(LibraryBackendInterface* library)
    : library_(library) {}

bool RemoteM3UHandler::CanHandle(const QUrl& playlist_url,
                                 const QString& content_type) {
  const QString mime_type =
      content_type.section(QLatin1Char(';'), 0, 0).trimmed().toLower();
  if (mime_type == "text/uri-list" || mime_type == "audio/mpegurl" ||
      mime_type == "audio/x-mpegurl" ||
      mime_type == "application/x-mpegurl" ||
      mime_type == "application/mpegurl" ||
      mime_type == "application/vnd.apple.mpegurl" ||
      mime_type == "audio/vnd.apple.mpegurl") {
    return true;
  }

  const QString suffix = QFileInfo(playlist_url.path()).suffix().toLower();
  return suffix == "m3u" || suffix == "m3u8";
}

SongList RemoteM3UHandler::Load(QIODevice* device,
                                const QUrl& playlist_url) const {
  if (!device || !device->isReadable() || !playlist_url.isValid() ||
      playlist_url.scheme().isEmpty() || playlist_url.isLocalFile()) {
    return SongList();
  }

  // Use QTextStream for the same BOM-aware Unicode decoding as M3UParser.
  QTextStream playlist_stream(device);
  const QString playlist_data = playlist_stream.readAll();
  if (playlist_data.isEmpty() || playlist_data.contains("#EXT-X-")) {
    // HLS manifests must be handed to GStreamer, not expanded into tracks.
    return SongList();
  }

  QStringList lines =
      playlist_data.split(QRegularExpression("\\r\\n|\\n|\\r"));

  for (QString& line : lines) {
    const QString entry = line.trimmed();
    if (entry.isEmpty() || entry.startsWith(QLatin1Char('#'))) continue;

    // Don't mistake a Windows drive path for a relative URL.
    const bool windows_absolute_path =
        entry.size() >= 3 && entry.at(0).isLetter() &&
        entry.at(1) == QLatin1Char(':') &&
        (entry.at(2) == QLatin1Char('/') || entry.at(2) == QLatin1Char('\\'));
    if (windows_absolute_path) continue;

    const QUrl entry_url(entry, QUrl::TolerantMode);
    if (!entry_url.isValid() || !entry_url.isRelative()) continue;

    const QUrl resolved_url = playlist_url.resolved(entry_url);
    if (resolved_url.isValid() && !resolved_url.scheme().isEmpty()) {
      line = resolved_url.toString(QUrl::FullyEncoded);
    }
  }

  // M3UParser treats relative paths as local files. Resolve remote entries
  // first, then let the existing parser create the Song objects.
  QByteArray resolved_playlist = lines.join(QLatin1Char('\n')).toUtf8();
  QBuffer buffer(&resolved_playlist);
  if (!buffer.open(QIODevice::ReadOnly)) return SongList();

  M3UParser parser(library_);
  return parser.Load(&buffer, playlist_url.toString(), QDir());
}
