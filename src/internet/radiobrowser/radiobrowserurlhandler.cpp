/* This file is part of Clementine.
   Copyright 2021, Fabio Bas <ctrlaltca@gmail.com>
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

#include "radiobrowserurlhandler.h"

#include <QBuffer>
#include <QNetworkRequest>
#include <QNetworkAccessManager>
#include <QNetworkReply>

#include "core/logging.h"
#include "core/remotem3uhandler.h"
#include "library/librarybackend.h"
#include "core/application.h"
#include "core/taskmanager.h"
#include "radiobrowserservice.h"

RadioBrowserUrlHandler::RadioBrowserUrlHandler(Application* app,
                                               RadioBrowserService* service,
                                               QObject* parent)
    : UrlHandler(parent), app_(app), service_(service) {
  connect(service_, &RadioBrowserService::StationUrlResolveFailed, this,
          &RadioBrowserUrlHandler::LoadStationFailed);
  connect(service_, &RadioBrowserService::StreamMetadataFound, this,
          &RadioBrowserUrlHandler::LoadStationFinished);
}

QString RadioBrowserUrlHandler::scheme() const {
  return RadioBrowserService::kSchemeName;
}

QIcon RadioBrowserUrlHandler::icon() const { return service_->icon(); }

UrlHandler::LoadResult RadioBrowserUrlHandler::StartLoading(const QUrl& url) {
  service_->ResolveStationUrl(url);
  return LoadResult(url, LoadResult::WillLoadAsynchronously);
}

void RadioBrowserUrlHandler::ResolveUrl(
    const QUrl& url, ResolveCallback callback) const {
  service_->ResolveStationUrl(
      url, [url, callback](const QUrl& media_url) {
        if (!callback) return;

        if (media_url.isEmpty()) {
          callback(LoadResult(url, LoadResult::Error));
          return;
        }

        callback(LoadResult(url, LoadResult::TrackAvailable, media_url));
      });
}

void RadioBrowserUrlHandler::LoadStationFailed(const QUrl& original_url) {
  qLog(Error) << "Error loading" << original_url;
  emit AsyncLoadComplete(LoadResult(original_url, LoadResult::Error));
}

void RadioBrowserUrlHandler::LoadStationFinished(
    const QUrl& original_url, const Song& song) {
  const QUrl playlist_url = song.url();

  // Only fetch URLs that look like remote M3U playlists.
  if (!RemoteM3UHandler::CanHandle(playlist_url, QString())) {
    emit AsyncLoadComplete(
        LoadResult(original_url, LoadResult::TrackAvailable, playlist_url));
    return;
  }

  qLog(Debug) << "Fetching RadioBrowser M3U playlist:" << playlist_url;

  QNetworkReply* reply =
      service_->network()->get(QNetworkRequest(playlist_url));

  connect(reply, &QNetworkReply::finished, this,
          [this, original_url, playlist_url, reply]() {
            if (reply->error() != QNetworkReply::NoError) {
              qLog(Error) << "Failed to fetch remote M3U:"
                          << reply->errorString();
              reply->deleteLater();
              emit AsyncLoadComplete(
                  LoadResult(original_url, LoadResult::Error));
              return;
            }

            const QUrl response_url = reply->url();
            QByteArray playlist_data = reply->readAll();
            reply->deleteLater();

            // Leave HLS manifests for GStreamer.
            if (playlist_data.contains("#EXT-X-")) {
              emit AsyncLoadComplete(
                  LoadResult(original_url, LoadResult::TrackAvailable,
                             response_url));
              return;
            }

            QBuffer buffer(&playlist_data);
            if (!buffer.open(QIODevice::ReadOnly)) {
              emit AsyncLoadComplete(
                  LoadResult(original_url, LoadResult::Error));
              return;
            }

            RemoteM3UHandler handler(app_->library_backend());
            const SongList songs = handler.Load(&buffer, response_url);

            if (songs.isEmpty() || songs.first().url().isEmpty()) {
              qLog(Error) << "Remote M3U contained no playable entries:"
                          << playlist_url;
              emit AsyncLoadComplete(
                  LoadResult(original_url, LoadResult::Error));
              return;
            }

            const QUrl stream_url = songs.first().url();

            qLog(Info) << "Remote M3U resolved:"
                       << playlist_url << "->" << stream_url;

            emit AsyncLoadComplete(
                LoadResult(original_url, LoadResult::TrackAvailable,
                           stream_url));
          });
}
