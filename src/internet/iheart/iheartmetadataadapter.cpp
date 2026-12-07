/* This file is part of Clementine.
   Copyright 2026, Triala Boomdeay <bradfordspencer03@gmail.com>

   Clementine is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.
*/

#include "iheartmetadataadapter.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <limits>

#include "core/network.h"
#include "core/logging.h"

namespace {
constexpr int kPollIntervalMs = 15000;
constexpr int kRequestTimeoutMs = 10000;
constexpr qint64 kFutureToleranceSecs = 30;
constexpr qint64 kNanosecondsPerSecond = 1000000000LL;

const char* kTrackHistoryUrl =
    "https://api.iheart.com/api/v3/live-meta/stream/%1/trackHistory";

}  // namespace

IHeartMetadataAdapter::IHeartMetadataAdapter(QObject* parent)
    : QObject(parent),
      network_(new NetworkAccessManager(kRequestTimeoutMs, this)),
      poll_timer_(new QTimer(this)),
      current_reply_(nullptr),
      last_track_id_(0),
      last_track_start_time_(0) {
  poll_timer_->setInterval(kPollIntervalMs);
  connect(poll_timer_, &QTimer::timeout, this,
          &IHeartMetadataAdapter::Poll);
}

IHeartMetadataAdapter::~IHeartMetadataAdapter() { Stop(); }

bool IHeartMetadataAdapter::Start(const QUrl& stream_url,
                                  const QUrl& original_url) {
  if (IsActive() &&
      stream_url_ == stream_url &&
      original_url_ == original_url) {
    return true;
  }

  Stop();

  const int station_id = ExtractStationId(stream_url);
  if (station_id <= 0) return false;

  qLog(Info) << "iHeart adapter Start:"
             << "stream:" << stream_url
             << "original:" << original_url
             << "station ID:" << station_id;

  stream_url_ = stream_url;
  original_url_ = original_url;
  track_history_url_ =
      QUrl(QString::fromLatin1(kTrackHistoryUrl).arg(station_id));

  last_track_id_ = 0;
  last_track_start_time_ = 0;

  poll_timer_->start();
  Poll();

  return true;
}

void IHeartMetadataAdapter::Stop() {
  poll_timer_->stop();

  stream_url_.clear();
  original_url_.clear();
  track_history_url_.clear();

  last_track_id_ = 0;
  last_track_start_time_ = 0;

  if (current_reply_) {
    QNetworkReply* reply = current_reply_;
    current_reply_ = nullptr;

    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
  }
}

bool IHeartMetadataAdapter::IsActive() const {
  return poll_timer_->isActive();
}

int IHeartMetadataAdapter::ExtractStationId(const QUrl& stream_url) {
  if (!stream_url.isValid()) return 0;

  const QString scheme = stream_url.scheme().toLower();
  if (scheme != QLatin1String("https") &&
      scheme != QLatin1String("http")) {
    return 0;
  }

  const QString host = stream_url.host().toLower();
  if (host != QLatin1String("revma.ihrhls.com") &&
      !host.endsWith(QLatin1String(".revma.ihrhls.com"))) {
    return 0;
  }

  static const QRegularExpression station_re(
      QStringLiteral("^/zc([0-9]+)(?:/|$)"));

  const QRegularExpressionMatch match =
      station_re.match(stream_url.path());

  if (!match.hasMatch()) return 0;

  bool ok = false;
  const int station_id = match.captured(1).toInt(&ok);

  return ok ? station_id : 0;
}

void IHeartMetadataAdapter::Poll() {
  if (stream_url_.isEmpty() || track_history_url_.isEmpty() ||
      current_reply_) {
    return;
  }

  QNetworkRequest request(track_history_url_);
  request.setRawHeader("Cache-Control", "no-cache");
  request.setRawHeader("Pragma", "no-cache");
  request.setRawHeader("Accept", "application/json");

  // Bypass Qt's local cache and request revalidation from HTTP caches.
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                       QNetworkRequest::AlwaysNetwork);
  request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  request.setTransferTimeout(kRequestTimeoutMs);

  qLog(Debug) << "iHeart requesting:" << track_history_url_;

  QNetworkReply* reply = network_->get(request);
  current_reply_ = reply;

  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    // Ignore replies that no longer belong to the active request.
    if (current_reply_ != reply) {
      reply->deleteLater();
      return;
    }

    current_reply_ = nullptr;

    const QNetworkReply::NetworkError error = reply->error();
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray payload = reply->readAll();

    qLog(Debug) << "iHeart final response URL:" << reply->url();

    reply->deleteLater();

    if (error != QNetworkReply::NoError || status != 200) {
      qLog(Warning) << "iHeart track history request failed:"
                    << "HTTP" << status
                    << "error" << error
                    << "bytes" << payload.size();
      return;
    }

    ParseTrackHistory(payload);
  });
}

void IHeartMetadataAdapter::ParseTrackHistory(
    const QByteArray& payload) {
  QJsonParseError parse_error;
  const QJsonDocument document =
      QJsonDocument::fromJson(payload, &parse_error);

  if (parse_error.error != QJsonParseError::NoError ||
      !document.isObject()) {
    qLog(Warning) << "iHeart invalid track history JSON:"
                  << parse_error.errorString();
    return;
  }

  if (original_url_.isEmpty() || !original_url_.isValid()) {
    qLog(Warning) << "iHeart metadata ignored: invalid original URL";
    return;
  }

  const QJsonValue data =
      document.object().value(QStringLiteral("data"));
  if (!data.isArray()) return;

  const QJsonArray tracks = data.toArray();
  if (tracks.isEmpty()) return;

  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const qint64 latest_allowed_start =
      now + (kFutureToleranceSecs * 1000);

  QJsonObject newest_track;
  qint64 newest_start_time = 0;

  // History is not guaranteed to be chronologically ordered.
  for (const QJsonValue& value : tracks) {
    if (!value.isObject()) continue;

    const QJsonObject track = value.toObject();

    const QJsonValue start_value =
        track.value(QStringLiteral("startTime"));

    if (!start_value.isDouble() && !start_value.isString()) continue;

    bool start_ok = false;
    qint64 start_time =
        start_value.toVariant().toLongLong(&start_ok);

    if (!start_ok || start_time <= 0) continue;

    // Normalize Unix timestamps from seconds to milliseconds.
    if (start_time < 100000000000LL) {
      start_time *= 1000;
    }

    if (start_time > latest_allowed_start) continue;

    const QString title =
        track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist =
        track.value(QStringLiteral("artist")).toString().trimmed();

    if (title.isEmpty() && artist.isEmpty()) continue;

    if (start_time > newest_start_time) {
      newest_start_time = start_time;
      newest_track = track;
    }
  }

  if (newest_track.isEmpty()) return;

  const QString title =
      newest_track.value(QStringLiteral("title")).toString().trimmed();
  const QString artist =
      newest_track.value(QStringLiteral("artist")).toString().trimmed();
  const QString album =
      newest_track.value(QStringLiteral("album")).toString().trimmed();

  bool track_id_ok = false;
  qint64 track_id = 0;

  const QJsonValue track_id_value =
      newest_track.value(QStringLiteral("trackId"));

  if (track_id_value.isDouble() || track_id_value.isString()) {
    track_id = track_id_value.toVariant().toLongLong(&track_id_ok);
  }

  track_id_ok = track_id_ok && track_id > 0;

  // Read the track duration reported by iHeart.
  const QJsonValue duration_value =
      newest_track.value(QStringLiteral("trackDuration"));

  bool duration_ok = false;
  qint64 duration = 0;

  if (duration_value.isDouble() || duration_value.isString()) {
    duration = duration_value.toVariant().toLongLong(&duration_ok);
  }

  qLog(Debug) << "iHeart candidate:"
              << artist << "-" << title
              << "track ID:" << (track_id_ok ? track_id : 0)
              << "track age:" << (now - newest_start_time) / 1000
              << "seconds"
              << "duration:" << duration;

  // Ignore stale results.
  if (newest_start_time < last_track_start_time_) return;

  // Ignore duplicate track history entries.
  if (newest_start_time == last_track_start_time_ &&
      (!track_id_ok || track_id == last_track_id_)) {
    return;
  }

  qLog(Info) << "iHeart selected:"
             << artist << "-" << title
             << "track ID:" << (track_id_ok ? track_id : 0);

  Song song;
  song.set_valid(true);
  song.set_filetype(Song::Type_Stream);

  // Preserve playlist identity, not the resolved playback URL.
  song.set_url(original_url_);

  song.set_title(title);
  song.set_artist(artist);
  song.set_album(album);

  // iHeart trackDuration is expressed in seconds.
  if (duration_ok &&
      duration > 0 &&
      duration <= std::numeric_limits<qint64>::max() /
                      kNanosecondsPerSecond) {
    song.set_length_nanosec(duration * kNanosecondsPerSecond);
  }

  const QString artwork_path =
      newest_track.value(QStringLiteral("imagePath")).toString().trimmed();

  if (!artwork_path.isEmpty()) {
    QUrl artwork_url(artwork_path);

    const QString scheme = artwork_url.scheme().toLower();
    const QString host = artwork_url.host().toLower();

    const bool supported_scheme =
        scheme == QLatin1String("http") ||
        scheme == QLatin1String("https");

    if (artwork_url.isValid() && supported_scheme && !host.isEmpty()) {
      // Prefer HTTPS for iHeart artwork where supported.
      const bool iheart_host =
          host == QLatin1String("iheart.com") ||
          host.endsWith(QLatin1String(".iheart.com"));

      if (scheme == QLatin1String("http") && iheart_host) {
        artwork_url.setScheme(QStringLiteral("https"));
      }

      song.set_art_automatic(
          artwork_url.toString(QUrl::FullyEncoded));
    }
  }

  // Remember this track.
  last_track_id_ = track_id_ok ? track_id : 0;
  last_track_start_time_ = newest_start_time;

  emit StreamMetadataFound(original_url_, song);
}
